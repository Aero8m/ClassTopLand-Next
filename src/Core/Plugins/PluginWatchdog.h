#pragma once

#include <chrono>
#include <functional>
#include <memory>

class QObject;
class QJSEngine;

class PluginWatchdog final
{
  public:
    PluginWatchdog();
    ~PluginWatchdog();

    // One registration per running plugin. The worker owns the engine and the registration.
    class Registration final
    {
      public:
        enum class Result { Completed, TimedOut, Stopped };

        Registration(PluginWatchdog &watchdog, QObject *worker, std::function<void()> eventLoopTimedOut);
        ~Registration();
        bool attach(QJSEngine *engine);
        void detach();
        void awake();
        void aboutToBlock();
        bool beginScript(bool deactivating = false);
        Result finishScript();
        void interrupt();

      private:
        friend class PluginWatchdog;
        struct State;
        std::unique_ptr<State> state_;
        void check(std::chrono::steady_clock::time_point now);
    };

  private:
    struct State;
    std::unique_ptr<State> state_;
};
