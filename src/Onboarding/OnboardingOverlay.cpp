#include "OnboardingOverlay.h"
#include "../Core/ThemeManager/ThemeManager.h"
#include "../Ui/UiWidgets.h"
#include "../Utils/LinuxWindow/LinuxWindowHelper.h"

#include <ElaPushButton.h>
#include <ElaText.h>
#include <ElaTheme.h>
#include <QApplication>
#include <QCloseEvent>
#include <QEvent>
#include <QGraphicsOpacityEffect>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QShortcut>
#include <QVBoxLayout>

namespace {
constexpr int Margin = 16;

QPoint cardPosition(const QRect& area, const QSize& size, const QRect& target)
{
    const QPoint center = area.center() - QPoint(size.width() / 2, size.height() / 2);
    if (target.isEmpty()) return center;
    const int x = qBound(area.left(), target.center().x() - size.width() / 2,
                         qMax(area.left(), area.right() - size.width() + 1));
    const int y = qBound(area.top(), target.center().y() - size.height() / 2,
                         qMax(area.top(), area.bottom() - size.height() + 1));
    const QPoint candidates[] = {
        {x, target.bottom() + Margin}, {x, target.top() - size.height() - Margin},
        {target.left() - size.width() - Margin, y}, {target.right() + Margin, y}
    };
    for (const auto& pos : candidates)
        if (area.contains(QRect(pos, size))) return pos;
    return center;
}
}

class OnboardingCard final : public ElaScrollPageArea
{
public:
    explicit OnboardingCard(OnboardingOverlay* parent) : ElaScrollPageArea(parent)
    {
        setObjectName(QStringLiteral("OnboardingCard"));
        setMinimumHeight(0);
        setMaximumHeight(QWIDGETSIZE_MAX);
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(24, 22, 24, 22);
        layout->setSpacing(12);
        auto* header = new QHBoxLayout;
        auto* icon = AppUi::text({}, this);
        icon->setPixmap(QApplication::windowIcon().pixmap(36, 36));
        header->addWidget(icon);
        section_ = AppUi::text({}, this, 14);
        section_->setIsBold(true);
        header->addWidget(section_);
        header->addStretch();
        progress_ = AppUi::caption({}, this);
        header->addWidget(progress_);
        skipPage_ = AppUi::compactButton(tr("跳过本页"), this);
        header->addWidget(skipPage_);
        layout->addLayout(header);
        title_ = AppUi::text({}, this, AppUi::Metrics::DialogTitleSize);
        title_->setIsBold(true);
        layout->addWidget(title_);
        body_ = AppUi::text({}, this, AppUi::Metrics::BodyTextSize);
        layout->addWidget(body_);
        layout->addSpacing(6);
        auto* actions = new QHBoxLayout;
        actions->setSpacing(AppUi::Metrics::ActionSpacing);
        skip_ = AppUi::compactButton(tr("跳过引导"), this);
        back_ = AppUi::compactButton(tr("上一步"), this);
        next_ = AppUi::compactButton(tr("打开档案编辑"), this, true);
        for (auto* button : {skip_, back_, next_})
            button->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        actions->addWidget(skip_);
        actions->addStretch();
        actions->addWidget(back_);
        actions->addWidget(next_);
        layout->addLayout(actions);
        connect(skip_, &ElaPushButton::clicked, parent, &OnboardingOverlay::skip);
        connect(skipPage_, &ElaPushButton::clicked, parent, &OnboardingOverlay::skipPage);
        connect(back_, &ElaPushButton::clicked, parent, &OnboardingOverlay::back);
        connect(next_, &ElaPushButton::clicked, parent, &OnboardingOverlay::next);
        connect(eTheme, &ElaTheme::themeModeChanged, this, [this] { update(); });
        connect(&ThemeManager::instance(), &ThemeManager::themeColorChanged, this, [this] { update(); });
    }

    void setContent(int step, const QString& title, const QString& body, const QString& section)
    {
        step_ = step;
        section_->setText(section);
        section_->setVisible(!section.isEmpty());
        skipPage_->setVisible(!section.isEmpty());
        progress_->setVisible(section.isEmpty());
        progress_->setText(QStringLiteral("%1  /  %2").arg(step, 2, 10, QLatin1Char('0')).arg(OnboardingOverlay::StepCount));
        title_->setText(title);
        body_->setText(body);
        const bool last = step == OnboardingOverlay::StepCount;
        skip_->setText(last ? tr("完成") : tr("跳过引导"));
        back_->setVisible(step > 1);
        next_->setText(step == 1 ? tr("开始体验") : last ? tr("打开档案编辑") : tr("下一步"));
        for (auto* button : {skip_, back_, next_})
            AppUi::sizeCompactButton(button);
        AppUi::primary(next_);
        sizeDirty_ = true;
        update();
    }

    void fitToWidth(int width, bool force = false)
    {
        const bool widthChanged = this->width() != width || minimumWidth() != width || maximumWidth() != width;
        if (!force && !sizeDirty_ && !widthChanged) return;
        sizeDirty_ = false;
        ensurePolished();
        if (minimumWidth() != width || maximumWidth() != width) setFixedWidth(width);
        auto* cardLayout = layout();
        cardLayout->invalidate();
        const int heightForWidth = cardLayout->totalHeightForWidth(width);
        const int minHeight = cardLayout->totalMinimumSize().height();
        const int height = qMax(minHeight, heightForWidth < 0 ? cardLayout->totalSizeHint().height() : heightForWidth);
        if (this->width() != width || this->height() != height) resize(width, height);
        cardLayout->setGeometry(contentsRect());
        cardLayout->activate();
        update();
    }

protected:
    void changeEvent(QEvent* event) override
    {
        ElaScrollPageArea::changeEvent(event);
        switch (event->type()) {
        case QEvent::FontChange:
        case QEvent::StyleChange:
        case QEvent::LocaleChange:
            sizeDirty_ = true;
            break;
        default:
            break;
        }
    }

    void paintEvent(QPaintEvent*) override
    {
        const auto theme = eTheme->getThemeMode();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(ElaThemeColor(theme, PopupBorder));
        painter.setBrush(ElaThemeColor(theme, WindowBase));
        painter.drawRoundedRect(rect().adjusted(1, 1, -1, -1), 18, 18);
        painter.setPen(Qt::NoPen);
        const int span = section_->isHidden() ? 130 : qMin(130, skipPage_->x() - section_->geometry().right() - 24);
        if (span < OnboardingOverlay::StepCount * 4) return;
        const int center = section_->isHidden() ? width() / 2 : (skipPage_->x() + section_->geometry().right()) / 2;
        const int spacing = span / OnboardingOverlay::StepCount;
        for (int i = 0; i < OnboardingOverlay::StepCount; ++i) {
            painter.setBrush(i < step_ ? ElaThemeColor(theme, PrimaryNormal) : ElaThemeColor(theme, BasicBorder));
            painter.drawRoundedRect(center - spacing * OnboardingOverlay::StepCount / 2 + i * spacing,
                                    38, spacing - 2, 4, 2, 2);
        }
    }

private:
    int step_ = 1;
    bool sizeDirty_ = true;
    ElaText *section_, *progress_, *title_, *body_;
    ElaPushButton *skipPage_, *skip_, *back_, *next_;
};

OnboardingOverlay::OnboardingOverlay()
    : card_(new OnboardingCard(this)), focus_(this, "spotlight"), fade_(this, "windowOpacity"),
      floatIn_(card_, "pos"), reveal_(new QGraphicsOpacityEffect(card_), "opacity")
{
    setObjectName(QStringLiteral("OnboardingOverlay"));
    setWindowTitle(tr("新手引导"));
    setMinimumHeight(0);
    setMaximumHeight(QWIDGETSIZE_MAX);
    setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_QuitOnClose, false);
    LinuxWindowHelper::prepareWindow(this, LinuxWindowHelper::Role::OnboardingOverlay);
    card_->setGraphicsEffect(qobject_cast<QGraphicsOpacityEffect*>(reveal_.targetObject()));
    for (auto* animation : {&focus_, &fade_, &floatIn_, &reveal_}) {
        animation->setDuration(280);
        animation->setEasingCurve(QEasingCurve::OutCubic);
    }
    connect(&fade_, &QPropertyAnimation::finished, this, [this] {
        if (fade_.endValue().toReal() == 0) emit faded();
    });
    auto shortcut = [this](Qt::Key key, void (OnboardingOverlay::*action)()) {
        auto* binding = new QShortcut(QKeySequence(key), this);
        binding->setAutoRepeat(false);
        connect(binding, &QShortcut::activated, this, action);
    };
    shortcut(Qt::Key_Left, &OnboardingOverlay::back);
    shortcut(Qt::Key_Right, &OnboardingOverlay::next);
    shortcut(Qt::Key_Return, &OnboardingOverlay::next);
    shortcut(Qt::Key_Enter, &OnboardingOverlay::next);
    shortcut(Qt::Key_Escape, &OnboardingOverlay::skip);
    connect(eTheme, &ElaTheme::themeModeChanged, this, [this] { update(); });
    connect(&ThemeManager::instance(), &ThemeManager::themeColorChanged, this, [this] { update(); });
}

void OnboardingOverlay::present(int step, const QString& title, const QString& body,
                                QWidget* target, QScreen* fallback, const QString& section)
{
    floatIn_.stop();
    reveal_.stop();
    card_->setContent(step, title, body, section);
    reposition(target, fallback);
    const QPoint position = card_->pos();
    floatIn_.setStartValue(position + QPoint(0, 10));
    floatIn_.setEndValue(position);
    reveal_.setStartValue(0.0);
    reveal_.setEndValue(1.0);
    floatIn_.start();
    reveal_.start();
    if (!isVisible()) {
        if (LinuxWindowHelper::isWayland()) {
            show();
        } else {
            setWindowOpacity(0);
            show();
            fade_.setStartValue(0.0);
            fade_.setEndValue(1.0);
            fade_.start();
        }
    }
    raise();
    activateWindow();
}

void OnboardingOverlay::reposition(QWidget* target, QScreen* fallback)
{
    QRect global;
    if (target && target->isVisible() && !target->window()->isMinimized() &&
        (LinuxWindowHelper::canPositionGlobally() || target->window() == this)) {
        QRect visible = target->rect();
        for (auto* w = target; !w->isWindow(); w = w->parentWidget()) {
            visible.translate(w->pos());
            visible &= w->parentWidget()->rect();
        }
        global = QRect(target->window()->mapToGlobal(visible.topLeft()), visible.size());
    }
    auto* display = global.isEmpty() ? fallback : QGuiApplication::screenAt(global.center());
    if (!display) display = QGuiApplication::primaryScreen();
    if (!display) return;
    const auto bounds = display->geometry();
    bool screenChanged = false;
    if (LinuxWindowHelper::isLayerShellWindow(this)) {
        if (requestedScreen_ != display) {
            screenChanged = true;
            focus_.stop();
            setSpotlight({});
            destination_ = {};
            requestedScreen_ = display;
            requestedBounds_ = bounds;
        }
        LinuxWindowHelper::updateLayerPlacement(
            this, Qt::TopEdge | Qt::BottomEdge | Qt::LeftEdge | Qt::RightEdge, {}, display);
    } else if (requestedScreen_ != display || requestedBounds_ != bounds) {
        screenChanged = true;
        focus_.stop();
        setSpotlight({});
        destination_ = {};
        requestedScreen_ = display;
        requestedBounds_ = bounds;
        setScreen(display);
        setGeometry(bounds);
    }
    const auto toOverlay = [&](const QRect& globalRect) {
        return LinuxWindowHelper::canPositionGlobally()
                   ? QRect(mapFromGlobal(globalRect.topLeft()), globalRect.size())
                   : globalRect.translated(-bounds.topLeft());
    };
    const QRect localBounds = rect();
    const QRect area = (toOverlay(display->availableGeometry()) & localBounds).adjusted(12, 12, -12, -12);
    QRect hole;
    if (global.intersects(bounds)) {
        hole = toOverlay(global).adjusted(-6, -6, 6, 6) & localBounds.adjusted(2, 2, -2, -2);
    }
    int width = qMin(468, area.width());
    // Leave space alongside a tall panel on compact displays.
    if (!hole.isEmpty() && hole.height() > area.height() / 2) {
        const int side = qMax(hole.left() - area.left(), area.right() - hole.right()) - Margin;
        if (side >= 340) width = qMin(width, side);
    }
    card_->fitToWidth(width, screenChanged);
    const auto position = cardPosition(area, card_->size(), hole);
    if (floatIn_.state() != QAbstractAnimation::Running) card_->move(position);
    if (destination_ == QRectF(hole)) return;
    destination_ = hole;
    focus_.stop();
    if (hole.isEmpty()) {
        setSpotlight({});
    } else {
        focus_.setStartValue(spotlight_.isEmpty() ? QRectF(hole.center(), QSizeF(1, 1)) : spotlight_);
        focus_.setEndValue(destination_);
        focus_.start();
    }
}

void OnboardingOverlay::setSpotlight(const QRectF& rect)
{
    spotlight_ = rect;
    update();
}

void OnboardingOverlay::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.fillRect(rect(), QColor(5, 10, 20, 165));
    if (spotlight_.isEmpty()) return;
    QPainterPath path;
    path.addRoundedRect(spotlight_, 12, 12);
    // A fully transparent pixel on Windows would pass clicks to the real controls.
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.fillPath(path, QColor(0, 0, 0, 1));
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    painter.setPen(QPen(ElaThemeColor(eTheme->getThemeMode(), PrimaryNormal), 2.5));
    painter.drawPath(path);
}

void OnboardingOverlay::closeEvent(QCloseEvent* event)
{
    event->ignore();
    emit skip();
}

void OnboardingOverlay::fadeOut()
{
    fade_.stop();
    if (LinuxWindowHelper::isWayland()) {
        emit faded();
        return;
    }
    fade_.setStartValue(windowOpacity());
    fade_.setEndValue(0.0);
    fade_.start();
}

void OnboardingOverlay::dismiss()
{
    for (auto* animation : {&focus_, &fade_, &floatIn_, &reveal_}) animation->stop();
    hide();
    requestedScreen_.clear();
    requestedBounds_ = {};
    destination_ = {};
    setSpotlight({});
}
