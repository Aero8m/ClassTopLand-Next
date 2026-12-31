#include "FullscreenReminderOverlay.h"
#include "UiWidgets.h"
#include "../Core/ThemeManager/ThemeManager.h"
#include "../Utils/LinuxWindow/LinuxWindowHelper.h"

#include <ElaPushButton.h>
#include <ElaScrollArea.h>
#include <ElaText.h>
#include <ElaTheme.h>
#include <QCloseEvent>
#include <QEasingCurve>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPropertyAnimation>
#include <QScreen>
#include <QShortcut>
#include <QTime>
#include <QVBoxLayout>
#include <QWidget>
#include <utility>

namespace {
constexpr int kShadowWidth = 32;

QPixmap tintedBell(int logicalSize, qreal dpr, const QColor& color)
{
    const QPixmap source(QStringLiteral(":/res/images/ring.png"));
    if (source.isNull()) return {};
    const int pixels = qMax(1, qRound(logicalSize * dpr));
    QPixmap scaled = source.scaled(pixels, pixels, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    QPainter p(&scaled);
    p.setCompositionMode(QPainter::CompositionMode_SourceIn);
    p.fillRect(scaled.rect(), color);
    p.end();
    scaled.setDevicePixelRatio(dpr);
    return scaled;
}

// Neutral dim backdrop matching ElaContentDialog's mask overlay.
class ScrimWindow final : public QWidget
{
public:
    explicit ScrimWindow(std::function<void()> onCloseRequested, QWidget* parent = nullptr)
        : QWidget(parent, Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool),
          onCloseRequested_(std::move(onCloseRequested))
    {
        setAttribute(Qt::WA_DeleteOnClose, false);
        setAttribute(Qt::WA_TranslucentBackground, true);
        setObjectName(QStringLiteral("fullscreenReminderOverlay"));
        connect(eTheme, &ElaTheme::themeModeChanged, this, [this] { update(); });
    }

protected:
    void closeEvent(QCloseEvent* event) override
    {
        event->ignore();
        if (onCloseRequested_) onCloseRequested_();
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        const bool dark = eTheme->getThemeMode() == ElaThemeType::Dark;
        p.fillRect(rect(), QColor(0, 0, 0, dark ? 150 : 108));
    }

private:
    std::function<void()> onCloseRequested_;
};

// Flat Fluent dialog card mirroring ElaContentDialog: PopupBase body,
// WindowBase footer area, 1px BasicBaseLine divider, CardRadius corners,
// and ElaTheme's native drop shadow.
class ReminderCard final : public QWidget
{
public:
    ReminderCard(const QMargins& shadowMargins, QWidget* footer, QWidget* parent = nullptr)
        : QWidget(parent), shadowMargins_(shadowMargins), footer_(footer)
    {
        setAttribute(Qt::WA_TranslucentBackground, true);
        connect(eTheme, &ElaTheme::themeModeChanged, this, [this] { update(); });
        connect(&ThemeManager::instance(), &ThemeManager::themeColorChanged, this, [this] { update(); });
    }

    void setFooter(QWidget* footer) { footer_ = footer; }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const auto mode = eTheme->getThemeMode();
        const int radius = AppUi::Metrics::CardRadius;
        const QRect cardRect = rect().marginsRemoved(shadowMargins_);
        if (cardRect.isEmpty()) return;

        eTheme->drawEffectShadow(&p, rect(), shadowMargins_, radius);

        QPainterPath clip;
        clip.addRoundedRect(cardRect, radius, radius);
        p.save();
        p.setClipPath(clip);
        p.fillRect(cardRect, ElaThemeColor(mode, PopupBase));
        if (footer_) {
            const QRect footerRect(cardRect.left(), footer_->y(), cardRect.width(),
                                   cardRect.bottom() - footer_->y() + 1);
            p.fillRect(footerRect, ElaThemeColor(mode, WindowBase));
        }
        p.restore();

        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(ElaThemeColor(mode, BasicBorder), 1.0));
        p.drawRoundedRect(QRectF(cardRect).adjusted(0.5, 0.5, -0.5, -0.5), radius - 0.5, radius - 0.5);
    }

private:
    QMargins shadowMargins_;
    QPointer<QWidget> footer_;
};

// Flat 3px progress strip riding the divider seam between body and footer.
class CountdownStrip final : public QWidget
{
public:
    explicit CountdownStrip(QWidget* parent = nullptr) : QWidget(parent)
    {
        setFixedHeight(3);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        connect(eTheme, &ElaTheme::themeModeChanged, this, [this] { update(); });
        connect(&ThemeManager::instance(), &ThemeManager::themeColorChanged, this, [this] { update(); });
    }

    void setProgress(double value)
    {
        const double clamped = qBound(0.0, value, 1.0);
        if (qAbs(clamped - progress_) < 0.001) return;
        progress_ = clamped;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        const auto mode = eTheme->getThemeMode();
        p.fillRect(rect(), ElaThemeColor(mode, BasicBaseLine));
        const int fillW = qRound(width() * progress_);
        if (fillW > 0) p.fillRect(0, 0, fillW, height(), ElaThemeColor(mode, PrimaryNormal));
    }

private:
    double progress_ = 1.0;
};

class BellGlyph final : public QLabel
{
public:
    BellGlyph(int logicalSize, qreal dpr, QWidget* parent = nullptr)
        : QLabel(parent), logicalSize_(logicalSize), dpr_(dpr)
    {
        setFixedSize(logicalSize, logicalSize);
        setAlignment(Qt::AlignCenter);
        refresh();
        connect(eTheme, &ElaTheme::themeModeChanged, this, [this] { refresh(); });
        connect(&ThemeManager::instance(), &ThemeManager::themeColorChanged, this, [this] { refresh(); });
    }

private:
    void refresh()
    {
        setPixmap(tintedBell(logicalSize_, dpr_, ElaThemeColor(eTheme->getThemeMode(), PrimaryNormal)));
    }

    int logicalSize_ = 16;
    qreal dpr_ = 1.0;
};

ElaText* styledText(const QString& value, int pixelSize, QWidget* parent, bool caption = false,
                    QFont::Weight weight = QFont::Normal)
{
    ElaText* label = caption ? AppUi::caption(value, parent) : AppUi::text(value, parent, pixelSize);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    QFont font = label->font();
    font.setPixelSize(pixelSize);
    font.setWeight(weight);
    label->setFont(font);
    return label;
}
} // namespace

FullscreenReminderOverlay::FullscreenReminderOverlay(QObject* parent) : QObject(parent)
{
    tickTimer_.setInterval(50);
    tickTimer_.setObjectName(QStringLiteral("fullscreenReminderTick"));
    connect(&tickTimer_, &QTimer::timeout, this, &FullscreenReminderOverlay::onTick);
}

FullscreenReminderOverlay::~FullscreenReminderOverlay()
{
    clearAll();
}

void FullscreenReminderOverlay::showReminder(const QString& deliveryId, const QString& title,
                                             const QString& message, int durationMs)
{
    if (message.trimmed().isEmpty()) return;
    queue_.enqueue(Item{deliveryId,
                        title.trimmed().isEmpty() ? tr("教室通知") : title.trimmed(),
                        message.trimmed(),
                        qBound(1000, durationMs, 300000)});
    if (!showing_) {
        showNext();
    } else {
        updateQueueBadges();
    }
}

void FullscreenReminderOverlay::clearAll()
{
    queue_.clear();
    tickTimer_.stop();
    showing_ = false;
    lastClockMinute_ = -1;
    destroyWindows();
}

void FullscreenReminderOverlay::destroyWindows()
{
    for (auto& ref : screens_) {
        if (ref.window) {
            ref.window->hide();
            ref.window->deleteLater();
        }
    }
    screens_.clear();
}

void FullscreenReminderOverlay::onTick()
{
    if (!showing_) return;
    const qint64 elapsedMs = elapsed_.elapsed();
    const qint64 durationMs = qMax(1000, current_.durationMs);
    if (elapsedMs >= durationMs) {
        closeCurrent(false);
        return;
    }

    const double remainingRatio = qBound(0.0, 1.0 - static_cast<double>(elapsedMs) / durationMs, 1.0);
    for (const auto& ref : std::as_const(screens_)) {
        if (ref.progressBar)
            static_cast<CountdownStrip*>(ref.progressBar.data())->setProgress(remainingRatio);
    }

    const int secondsLeft = qMax(1, static_cast<int>((durationMs - elapsedMs + 999) / 1000));
    if (secondsLeft != remainingSeconds_) {
        remainingSeconds_ = secondsLeft;
        updateCountdownLabels();
    }

    const int minute = QTime::currentTime().hour() * 60 + QTime::currentTime().minute();
    if (minute != lastClockMinute_) {
        lastClockMinute_ = minute;
        updateClockLabels();
    }
}

void FullscreenReminderOverlay::updateCountdownLabels()
{
    const QString text = tr("%1 秒后自动关闭 · 按 Esc 关闭").arg(remainingSeconds_);
    for (const auto& ref : std::as_const(screens_))
        if (ref.countdownLabel) ref.countdownLabel->setText(text);
}

void FullscreenReminderOverlay::updateClockLabels()
{
    const QString text = QTime::currentTime().toString(QStringLiteral("HH:mm"));
    for (const auto& ref : std::as_const(screens_))
        if (ref.clockLabel) ref.clockLabel->setText(text);
}

void FullscreenReminderOverlay::updateQueueBadges()
{
    const int pending = static_cast<int>(queue_.size());
    for (const auto& ref : std::as_const(screens_)) {
        if (!ref.queueLabel) continue;
        if (pending > 0) {
            ref.queueLabel->setText(tr("· 还有 %1 条").arg(pending));
            ref.queueLabel->show();
        } else {
            ref.queueLabel->hide();
        }
    }
}

void FullscreenReminderOverlay::closeCurrent(bool manual)
{
    if (!showing_) return;
    const QString id = current_.deliveryId;
    tickTimer_.stop();
    showing_ = false;
    lastClockMinute_ = -1;
    destroyWindows();
    emit dismissed(id, manual);
    QTimer::singleShot(0, this, &FullscreenReminderOverlay::showNext);
}

void FullscreenReminderOverlay::showNext()
{
    if (showing_ || queue_.isEmpty()) return;
    const auto screens = QGuiApplication::screens();
    if (screens.isEmpty()) {
        const auto dropped = queue_.dequeue();
        emit dismissed(dropped.deliveryId, false);
        QTimer::singleShot(0, this, &FullscreenReminderOverlay::showNext);
        return;
    }

    current_ = queue_.dequeue();
    showing_ = true;
    remainingSeconds_ = qMax(1, (current_.durationMs + 999) / 1000);
    lastClockMinute_ = QTime::currentTime().hour() * 60 + QTime::currentTime().minute();
    elapsed_.restart();

    const QMargins shadowMargins = eTheme->getShadowMargins(kShadowWidth);

    for (QScreen* screen : screens) {
        const QRect geom = screen->geometry();
        const double scale = qBound(0.82, geom.height() / 1080.0, 1.45);
        const qreal dpr = qMax<qreal>(1.0, screen->devicePixelRatio());

        auto* window = new ScrimWindow([this] { closeCurrent(true); });
        LinuxWindowHelper::prepareWindow(window, LinuxWindowHelper::Role::FullscreenOverlay, screen);
        ScreenRefs refs;
        refs.window = window;

        auto* outer = new QVBoxLayout(window);
        outer->setContentsMargins(qRound(32 * scale), qRound(32 * scale),
                                  qRound(32 * scale), qRound(32 * scale));
        outer->addStretch(1);

        const int maxCardW = qRound(880 * scale);
        const int cardContentW = qBound(440,
            qMin(geom.width() - qRound(64 * scale) - shadowMargins.left() - shadowMargins.right(),
                 qRound(geom.width() * 0.50)),
            maxCardW);

        auto* card = new ReminderCard(shadowMargins, nullptr, window);
        card->setFixedWidth(cardContentW + shadowMargins.left() + shadowMargins.right());
        auto* cardLayout = new QVBoxLayout(card);
        cardLayout->setContentsMargins(shadowMargins);
        cardLayout->setSpacing(0);

        // Main PopupBase body area.
        const int sidePad = qRound(32 * scale);
        auto* body = new QWidget(card);
        auto* bodyLayout = new QVBoxLayout(body);
        bodyLayout->setContentsMargins(sidePad, qRound(24 * scale), sidePad, qRound(24 * scale));
        bodyLayout->setSpacing(0);

        // Compact header meta row (icon + label + queue count + clock).
        auto* metaRow = new QHBoxLayout;
        metaRow->setContentsMargins(0, 0, 0, 0);
        metaRow->setSpacing(qRound(8 * scale));
        metaRow->addWidget(new BellGlyph(qMax(14, qRound(16 * scale)), dpr, body), 0, Qt::AlignVCenter);
        const int metaPx = qMax(12, qRound(14 * scale));
        auto* metaLabel = styledText(tr("远程提醒"), metaPx, body, true, QFont::Normal);
        metaLabel->setWordWrap(false);
        metaRow->addWidget(metaLabel, 0, Qt::AlignVCenter);

        auto* queueLabel = styledText({}, metaPx, body, true, QFont::Normal);
        queueLabel->setWordWrap(false);
        queueLabel->hide();
        refs.queueLabel = queueLabel;
        metaRow->addWidget(queueLabel, 0, Qt::AlignVCenter);
        metaRow->addStretch(1);

        auto* clockLabel = styledText(QTime::currentTime().toString(QStringLiteral("HH:mm")),
                                      metaPx, body, true, QFont::Normal);
        clockLabel->setWordWrap(false);
        refs.clockLabel = clockLabel;
        metaRow->addWidget(clockLabel, 0, Qt::AlignVCenter);
        bodyLayout->addLayout(metaRow);
        bodyLayout->addSpacing(qRound(16 * scale));

        // Dialog title (Medium weight matching AppUi section/page headings).
        const int titleBase = current_.title.length() > 18 ? 24 : 28;
        auto* titleLabel = styledText(current_.title, qMax(20, qRound(titleBase * scale)),
                                      body, false, QFont::Medium);
        titleLabel->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        bodyLayout->addWidget(titleLabel);
        bodyLayout->addSpacing(qRound(14 * scale));

        // Adaptive message body inside native transparent ElaScrollArea.
        const int msgLen = current_.message.length();
        const int newlines = current_.message.count(QLatin1Char('\n'));
        int msgBase = 22;
        if (msgLen > 180 || newlines >= 6) msgBase = 16;
        else if (msgLen > 90 || newlines >= 3) msgBase = 18;
        else if (msgLen > 40 || newlines >= 1) msgBase = 20;
        const int msgPx = qMax(14, qRound(msgBase * scale));

        auto* scroll = AppUi::transparentScrollArea(body, Qt::Vertical);
        auto* messageLabel = styledText(current_.message, msgPx, scroll, false, QFont::Normal);
        messageLabel->setAlignment(Qt::AlignLeft | Qt::AlignTop);
        scroll->setWidget(messageLabel);

        const int textWidth = qMax(200, cardContentW - sidePad * 2 - 12);
        const QFontMetrics fm(messageLabel->font());
        const QRect measured = fm.boundingRect(QRect(0, 0, textWidth, 10000),
                                               Qt::TextWordWrap | Qt::AlignLeft | Qt::AlignTop,
                                               current_.message);
        const int maxMsgHeight = qMax(qRound(160 * scale), qRound(geom.height() * 0.42));
        const int desiredMsgHeight = qMin(maxMsgHeight, qMax(qRound(56 * scale), measured.height() + 8));
        scroll->setFixedHeight(desiredMsgHeight);
        scroll->setVerticalScrollBarPolicy(measured.height() + 8 > maxMsgHeight
                                            ? Qt::ScrollBarAsNeeded
                                            : Qt::ScrollBarAlwaysOff);
        bodyLayout->addWidget(scroll);
        cardLayout->addWidget(body);

        // Flat 3px progress strip along the body/footer divider seam.
        auto* progressBar = new CountdownStrip(card);
        refs.progressBar = progressBar;
        cardLayout->addWidget(progressBar);

        // WindowBase action footer matching ElaContentDialog.
        auto* footer = new QWidget(card);
        card->setFooter(footer);
        auto* footerLayout = new QHBoxLayout(footer);
        footerLayout->setContentsMargins(sidePad, qRound(16 * scale), sidePad, qRound(16 * scale));
        footerLayout->setSpacing(AppUi::Metrics::CardSpacing);

        auto* countdown = styledText({}, qMax(12, qRound(13 * scale)), footer, true, QFont::Normal);
        countdown->setWordWrap(false);
        refs.countdownLabel = countdown;
        footerLayout->addWidget(countdown, 0, Qt::AlignVCenter);
        footerLayout->addStretch(1);

        auto* okButton = new ElaPushButton(tr("知道了"), footer);
        AppUi::configureActionButton(okButton, true);
        QFont btnFont = okButton->font();
        btnFont.setPixelSize(qMax(14, qRound(15 * scale)));
        okButton->setFont(btnFont);
        okButton->setMinimumWidth(qRound(128 * scale));
        okButton->setFixedHeight(qMax(okButton->height(), qRound(40 * scale)));
        okButton->setDefault(true);
        okButton->setAutoDefault(true);
        footerLayout->addWidget(okButton, 0, Qt::AlignVCenter);
        cardLayout->addWidget(footer);

        auto* cardRow = new QHBoxLayout;
        cardRow->addStretch(1);
        cardRow->addWidget(card);
        cardRow->addStretch(1);
        outer->addLayout(cardRow);
        outer->addStretch(1);

        connect(okButton, &QPushButton::clicked, this, [this] { closeCurrent(true); });
        auto* esc = new QShortcut(QKeySequence(Qt::Key_Escape), window);
        connect(esc, &QShortcut::activated, this, [this] { closeCurrent(true); });

        if (LinuxWindowHelper::isLayerShellWindow(window)) {
            LinuxWindowHelper::updateLayerPlacement(
                window, Qt::TopEdge | Qt::BottomEdge | Qt::LeftEdge | Qt::RightEdge, {}, screen);
        } else {
            window->setGeometry(geom);
        }
        const bool useWindowOpacity = !LinuxWindowHelper::isWayland();
        if (useWindowOpacity)
            window->setWindowOpacity(0.0);
        window->show();
        window->raise();
        if (screen == QGuiApplication::primaryScreen()) {
            window->activateWindow();
            okButton->setFocus();
        }

        if (useWindowOpacity) {
            auto* fadeIn = new QPropertyAnimation(window, "windowOpacity", window);
            fadeIn->setDuration(160);
            fadeIn->setStartValue(0.0);
            fadeIn->setEndValue(1.0);
            fadeIn->setEasingCurve(QEasingCurve::OutCubic);
            fadeIn->start(QAbstractAnimation::DeleteWhenStopped);
        }

        screens_.append(refs);
    }

    updateCountdownLabels();
    updateClockLabels();
    updateQueueBadges();
    tickTimer_.start();
}
