#include "HomeSettingsTab.h"

#include "../../Core/CloudSync/CloudSyncService.h"
#include "../../Core/CloudSync/CloudTypes.h"
#include "../../Core/ConfigManager/ConfigManager.h"
#include "../../Core/Model/AppearanceConfig.h"
#include "../../Core/Model/Config.h"
#include "../../Core/Model/Profile.h"
#include "../../Core/Model/Schedule.h"
#include "../../Core/ProfileManager/ProfileManager.h"
#include "../../Core/ScheduledProfiles/ScheduledProfileCoordinator.h"
#include "../../Core/ScheduledProfiles/ScheduledProfileTypes.h"
#include "../../Core/ThemeManager/ThemeManager.h"
#include "../../Core/Update/UpdateService.h"
#include "../../Core/WindowInterception/WindowInterceptionService.h"
#include "../../Ui/Plugins/PluginIconCard.h"
#include "../../Ui/SettingsLayout.h"
#include "../../Ui/UiWidgets.h"

#include <ElaImageCard.h>
#include <ElaLineEdit.h>
#include <ElaProgressBar.h>
#include <ElaPushButton.h>
#include <ElaScrollPageArea.h>
#include <ElaSuggestBox.h>
#include <ElaText.h>
#include <ElaTheme.h>
#include <ElaWidgetToolsDef.h>

#include <QEvent>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QImage>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QResizeEvent>
#include <QShowEvent>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <utility>

namespace {
constexpr int GridSpacing = 12;
constexpr int ThreeColumnThreshold = 860;
constexpr int CardIconBoxSize = 36;
constexpr int CardIconGlyphSize = 18;
constexpr int StepIconBoxSize = 32;
constexpr int StepIconGlyphSize = 16;

QString themeModeLabel(AppearanceThemeMode mode)
{
    switch (mode) {
    case AppearanceThemeMode::System: return HomeSettingsTab::tr("跟随系统");
    case AppearanceThemeMode::Light: return HomeSettingsTab::tr("浅色");
    case AppearanceThemeMode::Dark: return HomeSettingsTab::tr("深色");
    }
    return HomeSettingsTab::tr("跟随系统");
}

QString windowEffectLabel(AppearanceWindowEffect effect)
{
    switch (effect) {
    case AppearanceWindowEffect::Normal: return QStringLiteral("Normal");
    case AppearanceWindowEffect::ElaMica: return QStringLiteral("ElaMica");
    case AppearanceWindowEffect::Mica: return QStringLiteral("Mica");
    case AppearanceWindowEffect::MicaAlt: return QStringLiteral("Mica-Alt");
    case AppearanceWindowEffect::Acrylic: return QStringLiteral("Acrylic");
    case AppearanceWindowEffect::DwmBlur: return QStringLiteral("Dwm-Blur");
    }
    return QStringLiteral("Normal");
}

QString cloudStatusLabel(Cloud::Status status)
{
    switch (status) {
    case Cloud::Status::Unbound: return HomeSettingsTab::tr("未配对");
    case Cloud::Status::Pairing: return HomeSettingsTab::tr("配对中…");
    case Cloud::Status::Connected: return HomeSettingsTab::tr("已连接");
    case Cloud::Status::Paused: return HomeSettingsTab::tr("已暂停自动同步");
    case Cloud::Status::Syncing: return HomeSettingsTab::tr("同步中…");
    case Cloud::Status::Revoked: return HomeSettingsTab::tr("凭证已撤销，需重新配对");
    case Cloud::Status::Corrupt: return HomeSettingsTab::tr("状态文件损坏，需重置");
    case Cloud::Status::Locked: return HomeSettingsTab::tr("另一实例正在同步");
    case Cloud::Status::Error: return HomeSettingsTab::tr("同步异常");
    }
    return HomeSettingsTab::tr("未知状态");
}

QString versionLabel()
{
    const int build = UpdateService::currentBuild();
    return build > 0 ? HomeSettingsTab::tr("构建 #%1").arg(build) : HomeSettingsTab::tr("本地构建");
}

bool hasAnyScheduledClass(const Profile& profile, int& weekCount, int& classCount)
{
    weekCount = static_cast<int>(profile.schedules.size());
    classCount = 0;
    for (const auto& week : profile.schedules) {
        for (const auto& day : week.daySchedules)
            classCount += static_cast<int>(day.classes.size());
    }
    return weekCount > 0 && classCount > 0;
}
} // namespace

namespace HomeSettingsDetail {
class IconBadge final : public ElaImageCard
{
public:
    enum class Tone { Accent, Success, Neutral };

    IconBadge(ElaIconType::IconName icon, int boxSize, int glyphSize, QWidget* parent = nullptr)
        : ElaImageCard(parent), icon_(icon), boxSize_(qMax(16, boxSize)), glyphSize_(qMax(10, glyphSize))
    {
        setFixedSize(boxSize_, boxSize_);
        setBorderRadius(AppUi::Metrics::CardRadius);
        setIsPreserveAspectCrop(false);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        connect(eTheme, &ElaTheme::themeModeChanged, this, [this] { refreshImage(); });
        connect(&ThemeManager::instance(), &ThemeManager::themeColorChanged, this, [this] { refreshImage(); });
        refreshImage();
    }

    void setIcon(ElaIconType::IconName icon)
    {
        if (icon_ == icon) return;
        icon_ = icon;
        refreshImage();
    }

    void setTone(Tone tone)
    {
        if (tone_ == tone) return;
        tone_ = tone;
        refreshImage();
    }

protected:
    void paintEvent(QPaintEvent* event) override
    {
        const auto mode = eTheme->getThemeMode();
        QColor fill = ElaThemeColor(mode, BasicBase);
        QColor border = ElaThemeColor(mode, BasicBaseLine);
        if (tone_ == Tone::Success) {
            fill = ElaThemeColor(mode, StatusSuccessBackground);
            border = ElaThemeColor(mode, StatusSuccess);
            border.setAlphaF(0.45);
        }
        {
            QPainter painter(this);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(QPen(border, 1.0));
            painter.setBrush(fill);
            painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5),
                                    getBorderRadius(), getBorderRadius());
        }
        ElaImageCard::paintEvent(event);
    }

    bool event(QEvent* event) override
    {
        const bool handled = ElaImageCard::event(event);
        if (event->type() == QEvent::DevicePixelRatioChange)
            refreshImage();
        return handled;
    }

private:
    void refreshImage()
    {
        const auto mode = eTheme->getThemeMode();
        QColor color = ElaThemeColor(mode, PrimaryNormal);
        if (tone_ == Tone::Success)
            color = ElaThemeColor(mode, StatusSuccess);
        else if (tone_ == Tone::Neutral)
            color = ElaThemeColor(mode, BasicDetailsText);
        const qreal dpr = qMax<qreal>(1.0, devicePixelRatioF());
        setCardImage(PluginIconCard::renderGlyphImage(icon_, boxSize_, glyphSize_, dpr, color));
        update();
    }

    ElaIconType::IconName icon_;
    Tone tone_ = Tone::Accent;
    int boxSize_;
    int glyphSize_;
};

class QuickEntryCard final : public ElaScrollPageArea
{
    Q_OBJECT
public:
    QuickEntryCard(ElaIconType::IconName icon, const QString& title, QWidget* parent = nullptr)
        : ElaScrollPageArea(parent)
    {
        AppUi::configureCard(this);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::StrongFocus);
        setAccessibleName(title);

        auto* row = new QHBoxLayout(this);
        row->setContentsMargins(14, 12, 14, 12);
        row->setSpacing(12);

        auto* badge = new IconBadge(icon, CardIconBoxSize, CardIconGlyphSize, this);
        row->addWidget(badge, 0, Qt::AlignVCenter);

        auto* labels = new QVBoxLayout;
        labels->setContentsMargins(0, 0, 0, 0);
        labels->setSpacing(2);
        title_ = AppUi::text(title, this, AppUi::Metrics::BodyTextSize);
        title_->setWordWrap(false);
        auto font = title_->font();
        font.setWeight(QFont::Medium);
        title_->setFont(font);
        title_->setAttribute(Qt::WA_TransparentForMouseEvents);
        subtitle_ = AppUi::caption({}, this);
        subtitle_->setAttribute(Qt::WA_TransparentForMouseEvents);
        labels->addWidget(title_);
        labels->addWidget(subtitle_);
        row->addLayout(labels, 1);

        chevron_ = new ElaText(this);
        chevron_->setElaIcon(ElaIconType::ChevronRight);
        chevron_->setTextPixelSize(12);
        chevron_->setFixedSize(16, 16);
        chevron_->setAlignment(Qt::AlignCenter);
        chevron_->setAttribute(Qt::WA_TransparentForMouseEvents);
        row->addWidget(chevron_, 0, Qt::AlignVCenter);

        applyChevronColor();
        connect(eTheme, &ElaTheme::themeModeChanged, this, [this] {
            applyChevronColor();
            update();
        });
        connect(&ThemeManager::instance(), &ThemeManager::themeColorChanged, this, [this] {
            update();
        });
    }

    void setSubtitle(const QString& value)
    {
        if (subtitle_->text() == value) return;
        subtitle_->setText(value);
        setToolTip(value.isEmpty() ? title_->text() : QStringLiteral("%1\n%2").arg(title_->text(), value));
        updateGeometry();
    }

signals:
    void clicked();

protected:
    void enterEvent(QEnterEvent* event) override
    {
        hovered_ = true;
        update();
        ElaScrollPageArea::enterEvent(event);
    }

    void leaveEvent(QEvent* event) override
    {
        hovered_ = false;
        pressed_ = false;
        update();
        ElaScrollPageArea::leaveEvent(event);
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton) {
            pressed_ = true;
            update();
            event->accept();
            return;
        }
        ElaScrollPageArea::mousePressEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton && pressed_) {
            pressed_ = false;
            update();
            if (rect().contains(event->position().toPoint()) && isEnabled())
                emit clicked();
            event->accept();
            return;
        }
        ElaScrollPageArea::mouseReleaseEvent(event);
    }

    void keyPressEvent(QKeyEvent* event) override
    {
        if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter || event->key() == Qt::Key_Space) &&
            isEnabled()) {
            emit clicked();
            event->accept();
            return;
        }
        ElaScrollPageArea::keyPressEvent(event);
    }

    void focusInEvent(QFocusEvent* event) override
    {
        update();
        ElaScrollPageArea::focusInEvent(event);
    }

    void focusOutEvent(QFocusEvent* event) override
    {
        update();
        ElaScrollPageArea::focusOutEvent(event);
    }

    void paintEvent(QPaintEvent* event) override
    {
        ElaScrollPageArea::paintEvent(event);
        const auto mode = eTheme->getThemeMode();
        const QRectF surface = QRectF(rect()).adjusted(1.0, 1.0, -1.0, -1.0);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        if (pressed_ || hovered_) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(pressed_ ? ElaThemeColor(mode, BasicPressAlpha) : ElaThemeColor(mode, BasicHoverAlpha));
            painter.drawRoundedRect(surface, getBorderRadius(), getBorderRadius());
        }
        if (hasFocus()) {
            QColor focusColor = ElaThemeColor(mode, PrimaryNormal);
            focusColor.setAlphaF(0.75);
            painter.setPen(QPen(focusColor, 1.5));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(surface, getBorderRadius(), getBorderRadius());
        }
    }

private:
    void applyChevronColor()
    {
        const QColor color = eTheme->getThemeColor(eTheme->getThemeMode(), ElaThemeType::BasicDetailsText);
        chevron_->setStyleSheet(QStringLiteral("QLabel { background-color: transparent; color: %1; }")
                                    .arg(color.name(QColor::HexArgb)));
    }

    ElaText* title_ = nullptr;
    ElaText* subtitle_ = nullptr;
    ElaText* chevron_ = nullptr;
    bool hovered_ = false;
    bool pressed_ = false;
};

class ResponsiveActionRow final : public QWidget
{
public:
    ResponsiveActionRow(QWidget* leading, QWidget* content, QWidget* actions, int stackThreshold, QWidget* parent = nullptr)
        : QWidget(parent), leading_(leading), content_(content), actions_(actions), stackThreshold_(stackThreshold)
    {
        outer_ = new QHBoxLayout(this);
        outer_->setContentsMargins(0, 4, 0, 4);
        outer_->setSpacing(12);
        if (leading_) outer_->addWidget(leading_, 0, Qt::AlignVCenter);

        body_ = new QBoxLayout(QBoxLayout::LeftToRight);
        body_->setContentsMargins(0, 0, 0, 0);
        body_->setSpacing(12);
        body_->addWidget(content_, 1, Qt::AlignVCenter);
        if (actions_) {
            actions_->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
            body_->addWidget(actions_, 0, Qt::AlignVCenter | Qt::AlignRight);
        }
        outer_->addLayout(body_, 1);
    }

protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QWidget::resizeEvent(event);
        updateDirection(event->size().width());
    }

private:
    void updateDirection(int currentWidth)
    {
        if (!actions_) return;
        const bool narrow = currentWidth > 0 && currentWidth < stackThreshold_;
        const auto desired = narrow ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight;
        if (body_->direction() == desired) return;
        body_->setDirection(desired);
        body_->setAlignment(actions_, narrow ? Qt::AlignLeft | Qt::AlignVCenter
                                             : Qt::AlignRight | Qt::AlignVCenter);
        if (leading_) outer_->setAlignment(leading_, narrow ? Qt::AlignTop : Qt::AlignVCenter);
        body_->invalidate();
        body_->activate();
        updateGeometry();
    }

    QWidget* leading_ = nullptr;
    QWidget* content_ = nullptr;
    QWidget* actions_ = nullptr;
    QHBoxLayout* outer_ = nullptr;
    QBoxLayout* body_ = nullptr;
    int stackThreshold_ = 620;
};
} // namespace HomeSettingsDetail

using HomeSettingsDetail::IconBadge;
using HomeSettingsDetail::QuickEntryCard;
using HomeSettingsDetail::ResponsiveActionRow;

HomeSettingsTab::HomeSettingsTab(const Dependencies& deps, QWidget* parent)
    : ElaScrollPage(parent), deps_(deps)
{
    setObjectName(QStringLiteral("homeSettingsTab"));
    pageLayout_ = AppUi::page(this, {});
    pageLayout_->setSpacing(AppUi::Metrics::PageSpacing);

    buildOverview(pageLayout_);
    guideTopIndex_ = pageLayout_->count();
    buildGuide(pageLayout_);
    buildEntries(pageLayout_);
    pageLayout_->addStretch();

    bindSignals();
    refresh();
}

void HomeSettingsTab::buildOverview(QVBoxLayout* layout)
{
    auto* area = new ElaScrollPageArea(this);
    area->setObjectName(QStringLiteral("homeOverviewCard"));
    AppUi::configureCard(area);
    auto* outer = new QVBoxLayout(area);
    AppUi::configureCardLayout(outer);

    auto* topRow = new QHBoxLayout;
    topRow->setSpacing(14);

    auto* icon = new ElaImageCard(area);
    icon->setFixedSize(48, 48);
    icon->setBorderRadius(AppUi::Metrics::CardRadius);
    icon->setIsPreserveAspectCrop(false);
    icon->setCardImage(QImage(QStringLiteral(":/res/images/icon.png")));
    topRow->addWidget(icon, 0, Qt::AlignVCenter);

    auto* textCol = new QVBoxLayout;
    textCol->setContentsMargins(0, 0, 0, 0);
    textCol->setSpacing(4);
    auto* heading = AppUi::text(tr("设置主页"), area, 22);
    auto headingFont = heading->font();
    headingFont.setWeight(QFont::Medium);
    heading->setFont(headingFont);
    overviewSummary_ = AppUi::caption({}, area);
    overviewSummary_->setObjectName(QStringLiteral("homeOverviewSummary"));
    textCol->addWidget(heading);
    textCol->addWidget(overviewSummary_);
    topRow->addLayout(textCol, 1);

    auto* guideBtn = AppUi::button(tr("新手引导"), area);
    guideBtn->setObjectName(QStringLiteral("homeOnboardingButton"));
    connect(guideBtn, &ElaPushButton::clicked, this, &HomeSettingsTab::onboardingRequested);
    topRow->addWidget(guideBtn, 0, Qt::AlignVCenter);
    outer->addLayout(topRow);

    searchBox_ = new ElaSuggestBox(area);
    searchBox_->setObjectName(QStringLiteral("homeSearchBox"));
    searchBox_->setAccessibleName(tr("搜索设置项"));
    searchBox_->setPlaceholderText(tr("搜索设置项或功能，例如：主题色、配对、备份、语音"));
    searchBox_->setMinimumWidth(220);
    searchBox_->setMaximumWidth(QWIDGETSIZE_MAX);
    searchBox_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    connect(searchBox_, &ElaSuggestBox::suggestionClicked, this, [this](const ElaSuggestBox::SuggestData& data) {
        const QString pageId = data.getSuggestData().value(QStringLiteral("pageId")).toString();
        if (!pageId.isEmpty())
            emit navigateRequested(pageId);
        if (!searchBox_) return;
        QPointer<ElaSuggestBox> box(searchBox_);
        QTimer::singleShot(0, searchBox_, [box] {
            if (!box) return;
            if (auto* edit = box->findChild<ElaLineEdit*>())
                edit->clear();
        });
    });
    outer->addWidget(searchBox_);
    layout->addWidget(area);
}

void HomeSettingsTab::buildGuide(QVBoxLayout* layout)
{
    guideCard_ = new ElaScrollPageArea(this);
    guideCard_->setObjectName(QStringLiteral("homeGuideCard"));
    AppUi::configureCard(static_cast<ElaScrollPageArea*>(guideCard_));
    auto* outer = new QVBoxLayout(guideCard_);
    AppUi::configureCardLayout(outer);

    // Compact banner shown when core schedule setup is done (or manually collapsed).
    guideCompactBody_ = new QWidget(guideCard_);
    auto* compactRow = new QHBoxLayout(guideCompactBody_);
    compactRow->setContentsMargins(0, 0, 0, 0);
    compactRow->setSpacing(12);
    compactRow->addWidget(new IconBadge(ElaIconType::CircleCheck, StepIconBoxSize, StepIconGlyphSize, guideCompactBody_),
                          0, Qt::AlignVCenter);
    static_cast<IconBadge*>(compactRow->itemAt(0)->widget())->setTone(IconBadge::Tone::Success);

    guideCompactSummary_ = AppUi::text({}, guideCompactBody_, AppUi::Metrics::BodyTextSize);
    guideCompactSummary_->setObjectName(QStringLiteral("homeGuideCompactSummary"));
    compactRow->addWidget(guideCompactSummary_, 1, Qt::AlignVCenter);

    auto* compactActions = new QHBoxLayout;
    compactActions->setSpacing(AppUi::Metrics::ActionSpacing);
    auto* expandBtn = AppUi::compactButton(tr("展开指南"), guideCompactBody_);
    expandBtn->setObjectName(QStringLiteral("homeGuideExpand"));
    connect(expandBtn, &ElaPushButton::clicked, this, [this] {
        manualGuideExpanded_ = true;
        refreshGuide();
    });
    compactActions->addWidget(expandBtn);
    compactRow->addLayout(compactActions);
    outer->addWidget(guideCompactBody_);

    // Expanded checklist for new users (or when manually expanded).
    guideExpandedBody_ = new QWidget(guideCard_);
    auto* body = new QVBoxLayout(guideExpandedBody_);
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(AppUi::Metrics::CardSpacing);

    auto* headerRow = new QHBoxLayout;
    headerRow->setSpacing(12);
    auto* title = AppUi::text(tr("快速上手"), guideExpandedBody_, AppUi::Metrics::SectionTitleSize);
    title->setWordWrap(false);
    title->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    auto titleFont = title->font();
    titleFont.setWeight(QFont::Medium);
    title->setFont(titleFont);
    headerRow->addWidget(title, 0, Qt::AlignVCenter);

    guideProgressLabel_ = AppUi::caption({}, guideExpandedBody_);
    guideProgressLabel_->setObjectName(QStringLiteral("homeGuideProgressLabel"));
    guideProgressLabel_->setWordWrap(false);
    guideProgressLabel_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    headerRow->addWidget(guideProgressLabel_, 0, Qt::AlignVCenter);

    // ElaProgressBarStyle paints the track across the middle 25% of the widget height,
    // so give it a compact width and native height (22px -> ~6px rounded bar) in the header.
    guideProgressBar_ = new ElaProgressBar(guideExpandedBody_);
    guideProgressBar_->setObjectName(QStringLiteral("homeGuideProgress"));
    guideProgressBar_->setMinimum(0);
    guideProgressBar_->setMaximum(2);
    guideProgressBar_->setTextVisible(false);
    guideProgressBar_->setFixedSize(120, 22);
    headerRow->addWidget(guideProgressBar_, 0, Qt::AlignVCenter);
    headerRow->addStretch();

    auto* collapseBtn = AppUi::compactButton(tr("收起"), guideExpandedBody_);
    collapseBtn->setObjectName(QStringLiteral("homeGuideCollapse"));
    connect(collapseBtn, &ElaPushButton::clicked, this, [this] {
        manualGuideExpanded_ = false;
        refreshGuide();
    });
    headerRow->addWidget(collapseBtn, 0, Qt::AlignVCenter);
    body->addLayout(headerRow);
    body->addWidget(AppUi::divider(Qt::Horizontal, guideExpandedBody_));

    auto addStep = [this, body](StepWidgets& target, ElaIconType::IconName icon, const QString& stepTitle,
                                bool required, const QList<ElaPushButton*>& actions) {
        target.defaultIcon = icon;
        target.badge = new IconBadge(icon, StepIconBoxSize, StepIconGlyphSize, guideExpandedBody_);
        target.badge->setTone(required ? IconBadge::Tone::Accent : IconBadge::Tone::Neutral);

        auto* contentWidget = new QWidget(guideExpandedBody_);
        auto* contentCol = new QVBoxLayout(contentWidget);
        contentCol->setContentsMargins(0, 0, 0, 0);
        contentCol->setSpacing(4);

        auto* titleLine = new QHBoxLayout;
        titleLine->setContentsMargins(0, 0, 0, 0);
        titleLine->setSpacing(8);
        auto* stepTitleLabel = AppUi::text(stepTitle, contentWidget, AppUi::Metrics::BodyTextSize);
        stepTitleLabel->setWordWrap(false);
        stepTitleLabel->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        auto stepFont = stepTitleLabel->font();
        stepFont.setWeight(QFont::Medium);
        stepTitleLabel->setFont(stepFont);
        titleLine->addWidget(stepTitleLabel, 0, Qt::AlignVCenter);

        auto* tag = AppUi::caption(required ? tr("必做") : tr("推荐"), contentWidget);
        tag->setWordWrap(false);
        tag->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        titleLine->addWidget(tag, 0, Qt::AlignVCenter);
        titleLine->addStretch();
        contentCol->addLayout(titleLine);

        target.status = AppUi::caption({}, contentWidget);
        contentCol->addWidget(target.status);

        QWidget* actionsWidget = nullptr;
        if (!actions.isEmpty()) {
            actionsWidget = new QWidget(guideExpandedBody_);
            auto* actionsLayout = new QHBoxLayout(actionsWidget);
            actionsLayout->setContentsMargins(0, 0, 0, 0);
            actionsLayout->setSpacing(AppUi::Metrics::ActionSpacing);
            for (auto* action : actions)
                actionsLayout->addWidget(action, 0, Qt::AlignVCenter);
        }

        body->addWidget(new ResponsiveActionRow(target.badge, contentWidget, actionsWidget, 480, guideExpandedBody_));
    };

    auto* editSubjects = AppUi::compactButton(tr("编辑当前档案"), guideExpandedBody_, true);
    connect(editSubjects, &ElaPushButton::clicked, this, &HomeSettingsTab::profileEditorRequested);
    importScheduleButton_ = AppUi::compactButton(tr("导入课表"), guideExpandedBody_);
    connect(importScheduleButton_, &ElaPushButton::clicked, this, [this] {
        emit navigateRequested(QStringLiteral("profiles"));
    });
    subjectStep_.primaryAction = editSubjects;
    addStep(subjectStep_, ElaIconType::BookOpen, tr("1. 添加科目或导入课表"), true,
            {editSubjects, importScheduleButton_});

    body->addWidget(AppUi::divider(Qt::Horizontal, guideExpandedBody_));

    auto* editSchedules = AppUi::compactButton(tr("编辑当前档案"), guideExpandedBody_);
    connect(editSchedules, &ElaPushButton::clicked, this, &HomeSettingsTab::profileEditorRequested);
    scheduleStep_.primaryAction = editSchedules;
    addStep(scheduleStep_, ElaIconType::CalendarDays, tr("2. 创建并排好周课表"), true, {editSchedules});

    body->addWidget(AppUi::divider(Qt::Horizontal, guideExpandedBody_));

    auto* goBar = AppUi::compactButton(tr("课程条"), guideExpandedBody_);
    connect(goBar, &ElaPushButton::clicked, this, [this] { emit navigateRequested(QStringLiteral("courseBar")); });
    auto* goAppearance = AppUi::compactButton(tr("外观"), guideExpandedBody_);
    connect(goAppearance, &ElaPushButton::clicked, this, [this] { emit navigateRequested(QStringLiteral("appearance")); });
    addStep(displayStep_, ElaIconType::Desktop, tr("3. 检查课程条与外观"), false, {goBar, goAppearance});

    body->addWidget(AppUi::divider(Qt::Horizontal, guideExpandedBody_));

    auto* goReminders = AppUi::compactButton(tr("提醒"), guideExpandedBody_);
    connect(goReminders, &ElaPushButton::clicked, this, [this] { emit navigateRequested(QStringLiteral("reminders")); });
    addStep(reminderStep_, ElaIconType::Bell, tr("4. 按需配置提醒与声音"), false, {goReminders});

    body->addWidget(AppUi::divider(Qt::Horizontal, guideExpandedBody_));

    auto* bulb = new ElaText(guideExpandedBody_);
    bulb->setElaIcon(ElaIconType::Lightbulb);
    bulb->setTextPixelSize(15);
    bulb->setFixedSize(StepIconBoxSize, StepIconBoxSize);
    bulb->setAlignment(Qt::AlignCenter);
    const QColor tipColor = eTheme->getThemeColor(eTheme->getThemeMode(), ElaThemeType::PrimaryNormal);
    bulb->setStyleSheet(QStringLiteral("QLabel { background-color: transparent; color: %1; }")
                            .arg(tipColor.name(QColor::HexArgb)));
    connect(eTheme, &ElaTheme::themeModeChanged, bulb, [bulb] {
        const QColor c = eTheme->getThemeColor(eTheme->getThemeMode(), ElaThemeType::PrimaryNormal);
        bulb->setStyleSheet(QStringLiteral("QLabel { background-color: transparent; color: %1; }")
                                .arg(c.name(QColor::HexArgb)));
    });
    connect(&ThemeManager::instance(), &ThemeManager::themeColorChanged, bulb, [bulb] {
        const QColor c = eTheme->getThemeColor(eTheme->getThemeMode(), ElaThemeType::PrimaryNormal);
        bulb->setStyleSheet(QStringLiteral("QLabel { background-color: transparent; color: %1; }")
                                .arg(c.name(QColor::HexArgb)));
    });

    QString tipText = tr("关闭设置窗口后程序仍在系统托盘常驻。想跟着界面一步步熟悉功能，可随时重播交互式引导。");
    if (deps_.cloud)
        tipText += tr("\n学校统一管理用户可直接前往「集控」输入配对码，接收下发的课表与展示配置。");
    auto* tipLabel = AppUi::caption(tipText, guideExpandedBody_);

    auto* tipActionsWidget = new QWidget(guideExpandedBody_);
    auto* tipActions = new QHBoxLayout(tipActionsWidget);
    tipActions->setContentsMargins(0, 0, 0, 0);
    tipActions->setSpacing(AppUi::Metrics::ActionSpacing);
    auto* replayGuide = AppUi::compactButton(tr("开始新手引导"), tipActionsWidget);
    connect(replayGuide, &ElaPushButton::clicked, this, &HomeSettingsTab::onboardingRequested);
    tipActions->addWidget(replayGuide, 0, Qt::AlignVCenter);
    if (deps_.cloud) {
        auto* goCloud = AppUi::compactButton(tr("前往集控"), tipActionsWidget);
        connect(goCloud, &ElaPushButton::clicked, this, [this] { emit navigateRequested(QStringLiteral("cloud")); });
        tipActions->addWidget(goCloud, 0, Qt::AlignVCenter);
    }
    body->addWidget(new ResponsiveActionRow(bulb, tipLabel, tipActionsWidget, 520, guideExpandedBody_));

    outer->addWidget(guideExpandedBody_);
    layout->addWidget(guideCard_);
}

void HomeSettingsTab::buildEntries(QVBoxLayout* layout)
{
    auto createGroup = [this, layout](const QString& title) -> EntryGroup& {
        EntryGroup group;
        group.container = new QWidget(this);
        auto* outer = new QVBoxLayout(group.container);
        outer->setContentsMargins(0, 0, 0, 0);
        outer->setSpacing(8);
        auto* heading = AppUi::text(title, group.container, AppUi::Metrics::SectionTitleSize);
        auto font = heading->font();
        font.setWeight(QFont::Medium);
        heading->setFont(font);
        outer->addWidget(heading);

        group.grid = new QGridLayout;
        group.grid->setContentsMargins(0, 0, 0, 0);
        group.grid->setHorizontalSpacing(GridSpacing);
        group.grid->setVerticalSpacing(GridSpacing);
        outer->addLayout(group.grid);
        layout->addWidget(group.container);
        groups_.append(group);
        return groups_.last();
    };

    auto& common = createGroup(tr("常用设置"));
    addEntry(common, QStringLiteral("profiles"), tr("档案管理"), ElaIconType::FileLines,
             {tr("新建与切换档案"), tr("导入课表"), tr("导出课表")}, [] {
        const QString name = ProfileManager::instance().profile().name.trimmed();
        return HomeSettingsTab::tr("当前：%1").arg(name.isEmpty() ? HomeSettingsTab::tr("未命名档案") : name);
    });
    if (deps_.hasScheduledProfiles) {
        addEntry(common, QStringLiteral("scheduledProfiles"), tr("定时档案"), ElaIconType::CalendarClock,
                 {tr("临时课表切换")}, [this] {
            if (deps_.scheduledCoordinator) {
                if (const auto info = deps_.scheduledCoordinator->activeInfo()) {
                    const QString src = info->source == ScheduledProfiles::Source::Cloud
                        ? HomeSettingsTab::tr("云端")
                        : HomeSettingsTab::tr("本地");
                    return HomeSettingsTab::tr("生效中（%1）：%2").arg(src, info->title);
                }
            }
            return HomeSettingsTab::tr("暂无生效中的临时档案");
        });
    }
    addEntry(common, QStringLiteral("courseBar"), tr("课程条"), ElaIconType::List,
             {tr("显示与隐藏"), tr("高度与间距"), tr("组件与布局"), tr("增强置顶"), tr("外观预设"), tr("通知外观")}, [] {
        const auto& bar = ConfigManager::instance().config().courseBarConfig;
        if (!bar.enable) return HomeSettingsTab::tr("已关闭");
        QString summary = HomeSettingsTab::tr("已开启 · 高度 %1px").arg(bar.height);
        if (bar.uiAccessEnabled) summary += HomeSettingsTab::tr(" · 增强置顶");
        return summary;
    });
    addEntry(common, QStringLiteral("appearance"), tr("外观"), ElaIconType::Palette,
             {tr("主题色"), tr("深浅模式"), tr("浅色 / 深色"), tr("窗口效果")}, [] {
        const auto& theme = ThemeManager::instance();
        return QStringLiteral("%1 · %2").arg(themeModeLabel(theme.themeMode()),
                                             windowEffectLabel(theme.windowEffect()));
    });
    addEntry(common, QStringLiteral("reminders"), tr("提醒"), ElaIconType::Bell,
             {tr("上课 / 下课提醒"), tr("课前提醒"), tr("提示音"), tr("语音朗读"), tr("语音缓存")}, [] {
        const auto& r = ConfigManager::instance().config().reminderConfig;
        if (!r.enable) return HomeSettingsTab::tr("已关闭");
        return HomeSettingsTab::tr("已开启 · 课前 %1 分钟").arg(r.advanceMinutes);
    });
    addEntry(common, QStringLiteral("countdown"), tr("桌面倒计时"), ElaIconType::Clock,
             {tr("考试目标日期"), tr("位置与缩放"), tr("显示屏")}, [] {
        const auto& c = ConfigManager::instance().config().desktopCountdownConfig;
        if (!c.enable) return HomeSettingsTab::tr("已关闭");
        const QString tag = c.labelTag.trimmed();
        return tag.isEmpty() ? HomeSettingsTab::tr("已开启")
                             : HomeSettingsTab::tr("已开启（%1）").arg(tag);
    });

    auto& more = createGroup(tr("更多功能与系统"));
    addEntry(more, QStringLiteral("automation"), tr("自动化"), ElaIconType::Bolt,
             {tr("自动化规则"), tr("条件与动作")}, [] {
        const auto& rules = ProfileManager::instance().profile().reminderRules;
        if (rules.isEmpty()) return HomeSettingsTab::tr("暂无规则");
        const auto enabled = std::count_if(rules.cbegin(), rules.cend(),
                                           [](const ReminderRule& rule) { return rule.enabled; });
        return HomeSettingsTab::tr("%1 条规则（%2 条启用）").arg(rules.size()).arg(enabled);
    });
    if (deps_.interception) {
        addEntry(more, QStringLiteral("interception"), tr("窗口拦截"), ElaIconType::Shield,
                 {tr("自动隐藏规则")}, [this] {
            const auto& rules = deps_.interception->rules();
            if (rules.isEmpty()) return HomeSettingsTab::tr("暂无规则");
            const auto enabled = std::count_if(rules.cbegin(), rules.cend(),
                                               [](const WindowInterceptionRule& rule) { return rule.enabled; });
            return HomeSettingsTab::tr("%1 条规则（%2 条启用）").arg(rules.size()).arg(enabled);
        });
    }
    addEntry(more, QStringLiteral("passwordProtection"), tr("密码保护"), ElaIconType::Lock,
             {tr("锁定与解锁")}, [] {
        return ConfigManager::instance().config().passwordProtectionConfig.enabled
            ? HomeSettingsTab::tr("已开启")
            : HomeSettingsTab::tr("未开启");
    });
    if (deps_.cloud) {
        addEntry(more, QStringLiteral("cloud"), tr("集控"), ElaIconType::Cloud,
                 {tr("配对码"), tr("服务器与同步"), tr("静默安装插件")}, [this] {
            return cloudStatusLabel(deps_.cloud->snapshot().status);
        });
    }
    if (deps_.hasAgent) {
        addEntry(more, QStringLiteral("agent"), tr("AI Agent"), ElaIconType::Robot,
                 {tr("模型供应商"), tr("API Key")}, [] {
            return HomeSettingsTab::tr("管理模型供应商与工具权限");
        });
    }
    addEntry(more, QStringLiteral("migration"), tr("数据迁移"), ElaIconType::ArrowRightArrowLeft,
             {tr("导出加密备份"), tr("恢复备份")}, [] {
        return HomeSettingsTab::tr("导出加密备份或恢复全部数据");
    });
    if (deps_.update) {
        addEntry(more, QStringLiteral("update"), tr("更新"), ElaIconType::ArrowRotateRight,
                 {tr("检查更新"), tr("自动更新")}, [this] {
            using State = UpdateService::State;
            switch (deps_.update->state()) {
            case State::Checking: return HomeSettingsTab::tr("正在检查更新…");
            case State::Available: return HomeSettingsTab::tr("发现新版本 #%1").arg(deps_.update->availableBuild());
            case State::Downloading: return HomeSettingsTab::tr("正在下载 %1%").arg(deps_.update->percent());
            case State::Ready: return HomeSettingsTab::tr("新版本已就绪，待安装");
            case State::Preparing: return HomeSettingsTab::tr("正在准备安装…");
            case State::Current: return HomeSettingsTab::tr("已是最新版本");
            case State::Failed: return HomeSettingsTab::tr("检查或下载失败");
            case State::Idle: break;
            }
            return versionLabel();
        });
    }
}

void HomeSettingsTab::addEntry(EntryGroup& group, const QString& pageId, const QString& title,
                               ElaIconType::IconName icon, const QStringList& searchItems,
                               std::function<QString()> statusText)
{
    auto* card = new QuickEntryCard(icon, title, group.container);
    card->setObjectName(QStringLiteral("homeEntry_") + pageId);
    connectCardNavigation(card, pageId);
    group.items.append({pageId, card, std::move(statusText)});

    if (searchBox_) {
        searchBox_->addSuggestion(icon, title, {{QStringLiteral("pageId"), pageId}});
        for (const QString& item : searchItems) {
            const QString display = item.contains(title, Qt::CaseInsensitive)
                ? item
                : tr("%1（%2）").arg(item, title);
            searchBox_->addSuggestion(icon, display, {{QStringLiteral("pageId"), pageId}});
        }
    }
}

void HomeSettingsTab::connectCardNavigation(QuickEntryCard* card, const QString& pageId)
{
    connect(card, &QuickEntryCard::clicked, this, [this, pageId] {
        emit navigateRequested(pageId);
    });
}

void HomeSettingsTab::bindSignals()
{
    connect(&ConfigManager::instance(), &ConfigManager::committed, this, [this] { refresh(); });
    connect(&ProfileManager::instance(), &ProfileManager::committed, this, [this] { refresh(); });
    connect(&ProfileManager::instance(), &ProfileManager::baselineCommitted, this, [this] { refresh(); });
    connect(&ThemeManager::instance(), &ThemeManager::themeModeChanged, this, [this] { refresh(); });
    connect(&ThemeManager::instance(), &ThemeManager::themeColorChanged, this, [this] { refresh(); });
    connect(&ThemeManager::instance(), &ThemeManager::windowEffectChanged, this, [this] { refresh(); });
    if (deps_.interception)
        connect(deps_.interception, &WindowInterceptionService::rulesChanged, this, [this] { refresh(); });
    if (deps_.cloud)
        connect(deps_.cloud, &CloudSyncService::stateChanged, this, [this] { refresh(); });
    if (deps_.update)
        connect(deps_.update, &UpdateService::changed, this, [this] { refresh(); });
    if (deps_.scheduledCoordinator)
        connect(deps_.scheduledCoordinator, &ScheduledProfileCoordinator::changed, this, [this] { refresh(); });
}

void HomeSettingsTab::refresh()
{
    refreshOverview();
    refreshGuide();
    refreshEntries();
    relayoutGrids(width() - 2 * AppUi::Metrics::PageHorizontalMargin);
}

void HomeSettingsTab::refreshOverview()
{
    if (!overviewSummary_) return;
    const auto& profiles = ProfileManager::instance();
    const QString activeName = profiles.profile().name.trimmed();
    QStringList parts;
    parts << tr("当前档案：%1").arg(activeName.isEmpty() ? tr("未命名档案") : activeName);
    if (const auto temp = profiles.temporaryProfile()) {
        const QString src = temp->source == ProfileManager::TemporarySource::Cloud ? tr("云端临时") : tr("本地临时");
        parts << (temp->title.isEmpty() ? src : QStringLiteral("%1：%2").arg(src, temp->title));
    }
    parts << versionLabel();
    overviewSummary_->setText(parts.join(QStringLiteral(" · ")));
}

void HomeSettingsTab::refreshGuide()
{
    if (!guideCard_) return;
    const Profile& baseline = ProfileManager::instance().baselineProfile();
    const Config& config = ConfigManager::instance().config();

    const int subjectCount = static_cast<int>(baseline.subjects.size());
    const bool hasSubjects = subjectCount > 0;
    int weekCount = 0;
    int classCount = 0;
    const bool hasClasses = hasAnyScheduledClass(baseline, weekCount, classCount);
    const bool scheduleReady = hasSubjects && hasClasses;
    const int completedRequired = (hasSubjects ? 1 : 0) + (hasClasses ? 1 : 0);

    const bool expanded = manualGuideExpanded_.value_or(!scheduleReady);
    updateGuidePlacement(scheduleReady, expanded);

    guideCompactSummary_->setText(scheduleReady
        ? tr("基础课表已就绪：%1 个科目 · %2 张周课表（%3 节排课）").arg(subjectCount).arg(weekCount).arg(classCount)
        : tr("课表尚未完成准备（%1 / 2），点击展开上手指南").arg(completedRequired));
    guideProgressLabel_->setText(tr("课表准备 %1 / 2").arg(completedRequired));
    guideProgressBar_->setValue(completedRequired);

    const auto setStepPrimary = [](ElaPushButton* btn, bool isPrimary) {
        if (!btn || btn->property("appUiPrimary").toBool() == isPrimary) return;
        AppUi::configureActionButton(btn, isPrimary);
        AppUi::sizeCompactButton(btn);
    };

    // Step 1: subjects
    subjectStep_.badge->setIcon(hasSubjects ? ElaIconType::CircleCheck : subjectStep_.defaultIcon);
    subjectStep_.badge->setTone(hasSubjects ? IconBadge::Tone::Success : IconBadge::Tone::Accent);
    subjectStep_.status->setText(hasSubjects
        ? tr("已添加 %1 个科目。").arg(subjectCount)
        : tr("尚未添加科目。可在档案编辑中新增，或从旧版 ClassTopLand、ClassIsland、Class Widgets、CSES YAML 导入。"));
    setStepPrimary(subjectStep_.primaryAction, !hasSubjects);
    if (importScheduleButton_) importScheduleButton_->setVisible(!hasSubjects);

    // Step 2: weekly schedules and classes
    scheduleStep_.badge->setIcon(hasClasses ? ElaIconType::CircleCheck : scheduleStep_.defaultIcon);
    scheduleStep_.badge->setTone(hasClasses ? IconBadge::Tone::Success : IconBadge::Tone::Accent);
    if (hasClasses) {
        QString text = tr("已配置 %1 张周课表，共 %2 节课程。").arg(weekCount).arg(classCount);
        if (!baseline.semesterStartDate.isValid())
            text += tr("如需单双周课表，可在「档案编辑 → 基本信息 → 学期设置」填写学期第一天。");
        scheduleStep_.status->setText(text);
    } else if (weekCount == 0) {
        scheduleStep_.status->setText(
            tr("尚未新建周课表。请在「档案编辑 → 课表管理」新建周课表并填入课程；单双周课表需先填写学期第一天。"));
    } else {
        scheduleStep_.status->setText(
            tr("已有 %1 张周课表，但尚未填入任何课程。请在「档案编辑 → 课表管理」补充每日课程。").arg(weekCount));
    }
    setStepPrimary(scheduleStep_.primaryAction, hasSubjects && !hasClasses);

    // Step 3: course bar and appearance
    const auto& bar = config.courseBarConfig;
    const QString barState = bar.enable
        ? tr("课程条已开启（高度 %1px）").arg(bar.height)
        : tr("课程条已关闭（文字提醒也会暂停显示）");
    displayStep_.status->setText(
        tr("%1 · 当前外观：%2 · %3。需要时可在「课程条」调整布局或开启增强置顶。")
            .arg(barState, themeModeLabel(ThemeManager::instance().themeMode()),
                 windowEffectLabel(ThemeManager::instance().windowEffect())));

    // Step 4: reminders and audio
    const auto& reminders = config.reminderConfig;
    bool anySound = false;
    bool anyTts = false;
    for (const auto& entry : reminders.audio.types) {
        anySound = anySound || entry.soundEnabled;
        anyTts = anyTts || entry.ttsEnabled;
    }
    if (!reminders.enable) {
        reminderStep_.status->setText(tr("提醒总开关已关闭。如需上课、下课或课前提示，可前往开启。"));
    } else {
        const QString audioNote = (anySound || anyTts)
            ? tr("已启用%1%2%3")
                  .arg(anySound ? tr("提示音") : QString(),
                       (anySound && anyTts) ? tr("与") : QString(),
                       anyTts ? tr("语音朗读") : QString())
            : tr("提示音与语音朗读默认关闭，可按需开启");
        reminderStep_.status->setText(tr("已开启 · 课前提前 %1 分钟 · %2。").arg(reminders.advanceMinutes).arg(audioNote));
    }
}

void HomeSettingsTab::updateGuidePlacement(bool scheduleReady, bool expanded)
{
    guideExpandedBody_->setVisible(expanded);
    guideCompactBody_->setVisible(!expanded);

    const bool wantTop = !scheduleReady;
    if (guideAtTop_ == wantTop) return;
    guideAtTop_ = wantTop;
    pageLayout_->removeWidget(guideCard_);
    if (wantTop) {
        pageLayout_->insertWidget(guideTopIndex_, guideCard_);
    } else {
        // Place just before the trailing stretch item.
        pageLayout_->insertWidget(qMax(0, pageLayout_->count() - 1), guideCard_);
    }
}

void HomeSettingsTab::refreshEntries()
{
    for (auto& group : groups_) {
        for (auto& item : group.items) {
            if (item.card && item.statusText)
                item.card->setSubtitle(item.statusText());
        }
    }
}

void HomeSettingsTab::relayoutGrids(int availableWidth)
{
    const int columns = availableWidth >= ThreeColumnThreshold ? 3 : 2;
    if (currentColumns_ == columns) return;
    currentColumns_ = columns;

    for (auto& group : groups_) {
        if (!group.grid) continue;
        while (QLayoutItem* item = group.grid->takeAt(0))
            delete item;
        for (int col = 0; col < 3; ++col)
            group.grid->setColumnStretch(col, col < columns ? 1 : 0);
        for (int i = 0; i < group.items.size(); ++i)
            group.grid->addWidget(group.items[i].card, i / columns, i % columns);
    }
}

void HomeSettingsTab::showEvent(QShowEvent* event)
{
    ElaScrollPage::showEvent(event);
    refresh();
}

void HomeSettingsTab::resizeEvent(QResizeEvent* event)
{
    ElaScrollPage::resizeEvent(event);
    relayoutGrids(event->size().width() - 2 * AppUi::Metrics::PageHorizontalMargin);
}

#include "HomeSettingsTab.moc"
