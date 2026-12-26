#include "PluginWatchdog.h"

#include <QJSEngine>
#include <QObject>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#elif defined(Q_OS_UNIX)
#include <pthread.h>
#include <time.h>
#endif
#include <algorithm>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

namespace
{
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
constexpr auto budget = 2s;
constexpr auto sampleInterval = 250ms;
constexpr auto noDeadline = Clock::time_point::max();
}

struct PluginWatchdog::State
{
    void run();
    std::mutex mutex;
    std::condition_variable wake;
    std::vector<Registration *> workers;
    Clock::time_point nextWake = noDeadline;
    bool stopping = false;
    std::thread thread;
};

struct PluginWatchdog::Registration::State
{
    enum class Phase { Idle, EventLoop, Probe, Script };

    State(PluginWatchdog::State &watchdog, QObject *worker, std::function<void()> eventLoopTimedOut)
        : watchdog(watchdog), worker(worker), eventLoopTimedOut(std::move(eventLoopTimedOut)) {}

    PluginWatchdog::State &watchdog;
    QObject *worker;
    std::function<void()> eventLoopTimedOut;
    QJSEngine *engine = nullptr;
    Phase phase = Phase::Idle;
    Clock::time_point nextCheck = noDeadline;
    Clock::time_point startWall = noDeadline;
    std::optional<std::chrono::nanoseconds> startCpu;
    bool probeQueued = false;
    bool timedOut = false;
    bool stopRequested = false;
    bool deactivating = false;
#ifdef Q_OS_WIN
    HANDLE threadHandle = nullptr;
#elif defined(Q_OS_UNIX)
    pthread_t threadId{};
    bool hasThreadId = false;
#endif

    std::optional<std::chrono::nanoseconds> cpuTime() const
    {
#ifdef Q_OS_WIN
        FILETIME creation, exit, kernel, user;
        if (threadHandle && GetThreadTimes(threadHandle, &creation, &exit, &kernel, &user))
        {
            const auto ticks = [](FILETIME time) {
                return (static_cast<quint64>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
            };
            using CpuTicks = std::chrono::duration<qint64, std::ratio<1, 10000000>>;
            return CpuTicks(ticks(kernel) + ticks(user));
        }
#elif defined(Q_OS_UNIX)
        if (hasThreadId)
        {
            clockid_t clockId{};
            if (pthread_getcpuclockid(threadId, &clockId) == 0)
            {
                timespec ts{};
                if (clock_gettime(clockId, &ts) == 0)
                    return std::chrono::seconds(ts.tv_sec) + std::chrono::nanoseconds(ts.tv_nsec);
            }
        }
#endif
        return std::nullopt;
    }

    void arm(Phase newPhase, Clock::time_point deadline = noDeadline)
    {
        phase = newPhase;
        nextCheck = deadline;
        if (deadline < watchdog.nextWake)
            watchdog.wake.notify_one();
    }

    bool budgetSpent() const
    {
        if (startCpu)
        {
            if (const auto currentCpu = cpuTime())
                return *currentCpu - *startCpu >= budget;
        }
        return startWall == noDeadline || Clock::now() - startWall >= budget;
    }

    void expire()
    {
        timedOut = true;
        arm(Phase::Idle);
        engine->setInterrupted(true);
    }
};

PluginWatchdog::PluginWatchdog() : state_(std::make_unique<State>()) {}

PluginWatchdog::~PluginWatchdog()
{
    {
        std::lock_guard lock(state_->mutex);
        Q_ASSERT(state_->workers.empty());
        state_->stopping = true;
    }
    state_->wake.notify_one();
    if (state_->thread.joinable())
        state_->thread.join();
}

void PluginWatchdog::State::run()
{
    std::unique_lock lock(mutex);
    while (!stopping)
    {
        const auto now = Clock::now();
        nextWake = noDeadline;
        for (auto *worker : workers)
        {
            if (worker->state_->nextCheck <= now)
                worker->check(now);
            nextWake = std::min(nextWake, worker->state_->nextCheck);
        }
        if (nextWake == noDeadline)
            wake.wait(lock);
        else
            wake.wait_until(lock, nextWake);
    }
}

PluginWatchdog::Registration::Registration(PluginWatchdog &watchdog, QObject *worker,
                                           std::function<void()> eventLoopTimedOut)
    : state_(std::make_unique<State>(*watchdog.state_, worker, std::move(eventLoopTimedOut)))
{
}

PluginWatchdog::Registration::~Registration()
{
    detach();
}

bool PluginWatchdog::Registration::attach(QJSEngine *engine)
{
    auto &state = *state_;
    std::lock_guard lock(state.watchdog.mutex);
    Q_ASSERT(!state.engine);
    if (state.stopRequested)
        return false;
#ifdef Q_OS_WIN
    state.threadHandle = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, GetCurrentThreadId());
#elif defined(Q_OS_UNIX)
    state.threadId = pthread_self();
    state.hasThreadId = true;
#endif
    state.engine = engine;
    state.watchdog.workers.push_back(this);
    if (!state.watchdog.thread.joinable())
        state.watchdog.thread = std::thread(&PluginWatchdog::State::run, &state.watchdog);
    return true;
}

void PluginWatchdog::Registration::detach()
{
    auto &state = *state_;
    std::lock_guard lock(state.watchdog.mutex);
    if (!state.engine)
        return;
    const auto entry = std::find(state.watchdog.workers.begin(), state.watchdog.workers.end(), this);
    Q_ASSERT(entry != state.watchdog.workers.end());
    state.watchdog.workers.erase(entry);
    state.engine = nullptr;
    state.arm(State::Phase::Idle);
#ifdef Q_OS_WIN
    if (state.threadHandle)
    {
        CloseHandle(state.threadHandle);
        state.threadHandle = nullptr;
    }
#elif defined(Q_OS_UNIX)
    state.hasThreadId = false;
#endif
}

void PluginWatchdog::Registration::awake()
{
    auto &state = *state_;
    std::lock_guard lock(state.watchdog.mutex);
    if (state.engine && !state.stopRequested && !state.timedOut && state.phase == State::Phase::Idle)
        state.arm(State::Phase::EventLoop, Clock::now() + budget);
}

void PluginWatchdog::Registration::aboutToBlock()
{
    auto &state = *state_;
    std::lock_guard lock(state.watchdog.mutex);
    if (state.phase == State::Phase::EventLoop || state.phase == State::Phase::Probe)
        state.arm(State::Phase::Idle);
}

bool PluginWatchdog::Registration::beginScript(bool deactivating)
{
    auto &state = *state_;
    std::lock_guard lock(state.watchdog.mutex);
    if (!state.engine || state.timedOut || (state.stopRequested && !deactivating))
        return false;
    state.deactivating = deactivating;
    if (deactivating)
        state.engine->setInterrupted(false);
    state.startWall = Clock::now();
    state.startCpu = state.cpuTime();
    state.arm(State::Phase::Script, state.startWall + budget);
    return true;
}

PluginWatchdog::Registration::Result PluginWatchdog::Registration::finishScript()
{
    auto &state = *state_;
    std::lock_guard lock(state.watchdog.mutex);
    if (state.timedOut)
        return Result::TimedOut;
    if (state.stopRequested && !state.deactivating)
        return Result::Stopped;
    if (Clock::now() >= state.nextCheck && state.budgetSpent())
    {
        state.expire();
        return Result::TimedOut;
    }
    if (state.deactivating)
        state.arm(State::Phase::Idle);
    else
        state.arm(State::Phase::EventLoop, Clock::now() + budget);
    return Result::Completed;
}

void PluginWatchdog::Registration::interrupt()
{
    auto &state = *state_;
    std::lock_guard lock(state.watchdog.mutex);
    state.stopRequested = true;
    state.arm(State::Phase::Idle);
    if (state.engine)
        state.engine->setInterrupted(true);
}

void PluginWatchdog::Registration::check(Clock::time_point now)
{
    auto &state = *state_;
    if (state.phase == State::Phase::EventLoop)
    {
        // Promise callbacks run as engine events outside the host's explicit JS calls.
        if (!state.probeQueued)
        {
            state.probeQueued = true;
            QMetaObject::invokeMethod(state.worker, [this] {
                auto &state = *state_;
                std::lock_guard lock(state.watchdog.mutex);
                state.probeQueued = false;
                if (state.phase == State::Phase::Probe)
                    state.arm(State::Phase::EventLoop, Clock::now() + budget);
            }, Qt::QueuedConnection);
        }
        state.startWall = now;
        state.startCpu = state.cpuTime();
        state.arm(State::Phase::Probe, now + budget);
        return;
    }

    if (!state.budgetSpent())
    {
        state.nextCheck = now + sampleInterval;
        return;
    }

    const bool probing = state.phase == State::Phase::Probe;
    state.expire();
    if (probing)
        QMetaObject::invokeMethod(state.worker, state.eventLoopTimedOut, Qt::QueuedConnection);
}
