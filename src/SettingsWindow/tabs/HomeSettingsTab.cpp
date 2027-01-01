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
constexpr int MaxRecommendedCount = 4;
constexpr int CardGridSpacing = 16;
constexpr int TwoColumnThreshold = 820;
constexpr int RowIconBoxSize = 34;
constexpr int RowIconGlyphSize = 17;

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

void setTranslucentLabelColor(ElaText* label, const QColor& color)
{
    if (!label) return;
    label->setStyleSheet(QStringLiteral("QLabel { background-color: transparent; color: %1; }")
                             .arg(color.name(QColor::HexArgb)));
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

class HomeListRow final : public ElaScrollPageArea
{
    Q_OBJECT
public:
    explicit HomeListRow(ElaIconType::IconName icon, const QString& title, bool interactive, QWidget* parent = nullptr)
        : ElaScrollPageArea(parent), interactive_(interactive)
    {
        setBorderRadius(AppUi::Metrics::ControlRadius);
        setMinimumHeight(56);
        setMaximumHeight(QWIDGETSIZE_MAX);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        if (interactive_) {
            setCursor(Qt::PointingHandCursor);
            setFocusPolicy(Qt::StrongFocus);
        }
        setAccessibleName(title);

        auto* row = new QHBoxLayout(this);
        row->setContentsMargins(10, 9, 10, 9);
        row->setSpacing(12);

        badge_ = new IconBadge(icon, RowIconBoxSize, RowIconGlyphSize, this);
        row->addWidget(badge_, 0, Qt::AlignVCenter);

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
        subtitle_->setWordWrap(true);
        subtitle_->setAttribute(Qt::WA_TransparentForMouseEvents);
        labels->addWidget(title_);
        labels->addWidget(subtitle_);
        row->addLayout(labels, 1);

        if (interactive_) {
            chevron_ = new ElaText(this);
            chevron_->setElaIcon(ElaIconType::ChevronRight);
            chevron_->setTextPixelSize(12);
            chevron_->setFixedSize(16, 16);
            chevron_->setAlignment(Qt::AlignCenter);
            chevron_->setAttribute(Qt::WA_TransparentForMouseEvents);
            row->addWidget(chevron_, 0, Qt::AlignVCenter);
            applyChevronColor();
        } else {
            trailingLayout_ = new QHBoxLayout;
            trailingLayout_->setContentsMargins(0, 0, 0, 0);
            trailingLayout_->setSpacing(AppUi::Metrics::ActionSpacing);
            row->addLayout(trailingLayout_, 0);
        }

        connect(eTheme, &ElaTheme::themeModeChanged, this, [this] {
            applyChevronColor();
            update();
        });
        connect(&ThemeManager::instance(), &ThemeManager::themeColorChanged, this, [this] {
            update();
        });
    }

    void setTrailingWidget(QWidget* widget)
    {
        if (!trailingLayout_ || !widget) return;
        trailingLayout_->addWidget(widget, 0, Qt::AlignVCenter);
    }

    void setEntry(ElaIconType::IconName icon, const QString& title, const QString& subtitle,
                  IconBadge::Tone tone = IconBadge::Tone::Accent)
    {
        badge_->setIcon(icon);
        badge_->setTone(tone);
        if (title_->text() != title) {
            title_->setText(title);
            setAccessibleName(title);
        }
        if (subtitle_->text() != subtitle) {
            subtitle_->setText(subtitle);
            subtitle_->setVisible(!subtitle.isEmpty());
        }
        setToolTip(subtitle.isEmpty() ? title : QStringLiteral("%1\n%2").arg(title, subtitle));
        updateGeometry();
    }

    void setSubtitle(const QString& subtitle)
    {
        if (subtitle_->text() == subtitle) return;
        subtitle_->setText(subtitle);
        subtitle_->setVisible(!subtitle.isEmpty());
        setToolTip(subtitle.isEmpty() ? title_->text() : QStringLiteral("%1\n%2").arg(title_->text(), subtitle));
        updateGeometry();
    }

    void setStatusVisual(ElaIconType::IconName icon, IconBadge::Tone tone)
    {
        badge_->setIcon(icon);
        badge_->setTone(tone);
    }

signals:
    void clicked();

protected:
    void enterEvent(QEnterEvent* event) override
    {
        if (interactive_) {
            hovered_ = true;
            update();
        }
        ElaScrollPageArea::enterEvent(event);
    }

    void leaveEvent(QEvent* event) override
    {
        if (interactive_) {
            hovered_ = false;
            pressed_ = false;
            update();
        }
        ElaScrollPageArea::leaveEvent(event);
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (interactive_ && event->button() == Qt::LeftButton) {
            pressed_ = true;
            update();
            event->accept();
            return;
        }
        ElaScrollPageArea::mousePressEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (interactive_ && event->button() == Qt::LeftButton && pressed_) {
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
        if (interactive_ &&
            (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter || event->key() == Qt::Key_Space) &&
            isEnabled()) {
            emit clicked();
            event->accept();
            return;
        }
        ElaScrollPageArea::keyPressEvent(event);
    }

    void focusInEvent(QFocusEvent* event) override
    {
        if (interactive_) update();
        ElaScrollPageArea::focusInEvent(event);
    }

    void focusOutEvent(QFocusEvent* event) override
    {
        if (interactive_) update();
        ElaScrollPageArea::focusOutEvent(event);
    }

    void paintEvent(QPaintEvent*) override
    {
        if (!interactive_ || (!hovered_ && !pressed_ && !hasFocus()))
            return;
        const auto mode = eTheme->getThemeMode();
        const QRectF surface = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        if (hovered_ || pressed_) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(pressed_ ? ElaThemeColor(mode, BasicPressAlpha)
                                      : ElaThemeColor(mode, BasicHoverAlpha));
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
        if (!chevron_) return;
        const QColor color = eTheme->getThemeColor(eTheme->getThemeMode(), ElaThemeType::BasicDetailsText);
        setTranslucentLabelColor(chevron_, color);
    }

    bool interactive_ = true;
    IconBadge* badge_ = nullptr;
    ElaText* title_ = nullptr;
    ElaText* subtitle_ = nullptr;
    ElaText* chevron_ = nullptr;
    QHBoxLayout* trailingLayout_ = nullptr;
    bool hovered_ = false;
    bool pressed_ = false;
};
} // namespace HomeSettingsDetail

using HomeSettingsDetail::HomeListRow;
using HomeSettingsDetail::IconBadge;

HomeSettingsTab::HomeSettingsTab(const Dependencies& deps, QWidget* parent)
    : ElaScrollPage(parent), deps_(deps)
{
    setObjectName(QStringLiteral("homeSettingsTab"));
    auto* body = AppUi::page(this, {});
    body->setSpacing(AppUi::Metrics::PageSpacing);

    buildCatalog();
    buildOverview(body);

    cardsGrid_ = new QGridLayout;
    cardsGrid_->setContentsMargins(0, 0, 0, 0);
    cardsGrid_->setHorizontalSpacing(CardGridSpacing);
    cardsGrid_->setVerticalSpacing(CardGridSpacing);
    buildRecommendedCard();
    buildStartCard();
    body->addLayout(cardsGrid_);
    body->addStretch(1);

    bindSignals();
    refresh();
}

void HomeSettingsTab::buildCatalog()
{
    catalog_.clear();
    catalog_.append({QStringLiteral("courseBar"), tr("课程条"), ElaIconType::List,
                     {tr("显示与隐藏"), tr("高度与间距"), tr("组件与布局"), tr("增强置顶"), tr("外观预设"), tr("通知外观")},
                     [] {
        const auto& bar = ConfigManager::instance().config().courseBarConfig;
        if (!bar.enable) return HomeSettingsTab::tr("已关闭");
        QString summary = HomeSettingsTab::tr("已开启 · 高度 %1px").arg(bar.height);
        if (bar.uiAccessEnabled) summary += HomeSettingsTab::tr(" · 增强置顶");
        return summary;
    }});
    catalog_.append({QStringLiteral("reminders"), tr("提醒"), ElaIconType::Bell,
                     {tr("上课 / 下课提醒"), tr("课前提醒"), tr("提示音"), tr("语音朗读"), tr("语音缓存")},
                     [] {
        const auto& r = ConfigManager::instance().config().reminderConfig;
        if (!r.enable) return HomeSettingsTab::tr("已关闭");
        return HomeSettingsTab::tr("已开启 · 课前 %1 分钟").arg(r.advanceMinutes);
    }});
    catalog_.append({QStringLiteral("profiles"), tr("档案管理"), ElaIconType::FileLines,
                     {tr("新建与切换档案"), tr("导入课表"), tr("导出课表")},
                     [] {
        const QString name = ProfileManager::instance().profile().name.trimmed();
        return HomeSettingsTab::tr("当前：%1").arg(name.isEmpty() ? HomeSettingsTab::tr("未命名档案") : name);
    }});
    catalog_.append({QStringLiteral("appearance"), tr("外观"), ElaIconType::Palette,
                     {tr("主题色"), tr("深浅模式"), tr("浅色 / 深色"), tr("窗口效果")},
                     [] {
        const auto& theme = ThemeManager::instance();
        return QStringLiteral("%1 · %2").arg(themeModeLabel(theme.themeMode()),
                                             windowEffectLabel(theme.windowEffect()));
    }});
    if (deps_.hasScheduledProfiles) {
        catalog_.append({QStringLiteral("scheduledProfiles"), tr("定时档案"), ElaIconType::CalendarClock,
                         {tr("临时课表切换")},
                         [this] {
            if (deps_.scheduledCoordinator) {
                if (const auto info = deps_.scheduledCoordinator->activeInfo()) {
                    const QString src = info->source == ScheduledProfiles::Source::Cloud
                        ? HomeSettingsTab::tr("云端")
                        : HomeSettingsTab::tr("本地");
                    return HomeSettingsTab::tr("生效中（%1）：%2").arg(src, info->title);
                }
            }
            return HomeSettingsTab::tr("暂无生效中的临时档案");
        }});
    }
    catalog_.append({QStringLiteral("countdown"), tr("桌面倒计时"), ElaIconType::Clock,
                     {tr("考试目标日期"), tr("位置与缩放"), tr("显示屏")},
                     [] {
        const auto& c = ConfigManager::instance().config().desktopCountdownConfig;
        if (!c.enable) return HomeSettingsTab::tr("已关闭");
        const QString tag = c.labelTag.trimmed();
        return tag.isEmpty() ? HomeSettingsTab::tr("已开启")
                             : HomeSettingsTab::tr("已开启（%1）").arg(tag);
    }});
    catalog_.append({QStringLiteral("automation"), tr("自动化"), ElaIconType::Bolt,
                     {tr("自动化规则"), tr("条件与动作")},
                     [] {
        const auto& rules = ProfileManager::instance().profile().reminderRules;
        if (rules.isEmpty()) return HomeSettingsTab::tr("暂无规则");
        const auto enabled = std::count_if(rules.cbegin(), rules.cend(),
                                           [](const ReminderRule& rule) { return rule.enabled; });
        return HomeSettingsTab::tr("%1 条规则（%2 条启用）").arg(rules.size()).arg(enabled);
    }});
    if (deps_.interception) {
        catalog_.append({QStringLiteral("interception"), tr("窗口拦截"), ElaIconType::Shield,
                         {tr("自动隐藏规则")},
                         [this] {
            const auto& rules = deps_.interception->rules();
            if (rules.isEmpty()) return HomeSettingsTab::tr("暂无规则");
            const auto enabled = std::count_if(rules.cbegin(), rules.cend(),
                                               [](const WindowInterceptionRule& rule) { return rule.enabled; });
            return HomeSettingsTab::tr("%1 条规则（%2 条启用）").arg(rules.size()).arg(enabled);
        }});
    }
    catalog_.append({QStringLiteral("passwordProtection"), tr("密码保护"), ElaIconType::Lock,
                     {tr("锁定与解锁")},
                     [] {
        return ConfigManager::instance().config().passwordProtectionConfig.enabled
            ? HomeSettingsTab::tr("已开启")
            : HomeSettingsTab::tr("未开启");
    }});
    if (deps_.cloud) {
        catalog_.append({QStringLiteral("cloud"), tr("集控"), ElaIconType::Cloud,
                         {tr("配对码"), tr("服务器与同步"), tr("静默安装插件")},
                         [this] {
            return cloudStatusLabel(deps_.cloud->snapshot().status);
        }});
    }
    if (deps_.hasAgent) {
        catalog_.append({QStringLiteral("agent"), tr("AI Agent"), ElaIconType::Robot,
                         {tr("模型供应商"), tr("API Key")},
                         [] {
            return HomeSettingsTab::tr("管理模型供应商与工具权限");
        }});
    }
    catalog_.append({QStringLiteral("migration"), tr("数据迁移"), ElaIconType::ArrowRightArrowLeft,
                     {tr("导出加密备份"), tr("恢复备份")},
                     [] {
        return HomeSettingsTab::tr("导出加密备份或恢复全部数据");
    }});
    if (deps_.update) {
        catalog_.append({QStringLiteral("update"), tr("更新"), ElaIconType::ArrowRotateRight,
                         {tr("检查更新"), tr("自动更新")},
                         [this] {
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
        }});
    }
#ifdef Q_OS_LINUX
    catalog_.append({QStringLiteral("linux"), tr("Linux 集成"), ElaIconType::Terminal,
                     {tr("Desktop Entry"), tr("应用菜单"), tr("桌面快捷方式"), tr("开机自启动"),
                      tr("启动项"), tr("ctxpkg"), tr("Wayland"), tr("X11")},
                     [] {
        return HomeSettingsTab::tr("管理应用菜单项、开机自启动与桌面集成");
    }});
#endif
    catalog_.append({QStringLiteral("debug"), tr("调试"), ElaIconType::Bug,
                     {tr("运行日志"), tr("查看日志"), tr("导出日志"), tr("排查问题")},
                     [] {
        return HomeSettingsTab::tr("查看并导出本次运行日志");
    }});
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
    auto* heading = AppUi::text(tr("主页"), area, 22);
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

    for (const auto& entry : catalog_) {
        searchBox_->addSuggestion(entry.icon, entry.title, {{QStringLiteral("pageId"), entry.pageId}});
        for (const QString& item : entry.searchItems) {
            const QString display = item.contains(entry.title, Qt::CaseInsensitive)
                ? item
                : tr("%1（%2）").arg(item, entry.title);
            searchBox_->addSuggestion(entry.icon, display, {{QStringLiteral("pageId"), entry.pageId}});
        }
    }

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

void HomeSettingsTab::buildRecommendedCard()
{
    auto* area = new ElaScrollPageArea(this);
    area->setObjectName(QStringLiteral("homeRecommendedCard"));
    AppUi::configureCard(area);
    area->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);

    auto* layout = new QVBoxLayout(area);
    layout->setContentsMargins(AppUi::Metrics::CardHorizontalPadding, AppUi::Metrics::CardVerticalPadding,
                               AppUi::Metrics::CardHorizontalPadding, 10);
    layout->setSpacing(6);

    auto* header = new QVBoxLayout;
    header->setContentsMargins(4, 0, 4, 6);
    header->setSpacing(3);
    auto* title = AppUi::text(tr("推荐设置"), area, AppUi::Metrics::SectionTitleSize);
    auto titleFont = title->font();
    titleFont.setWeight(QFont::Medium);
    title->setFont(titleFont);
    header->addWidget(title);
    header->addWidget(AppUi::caption(tr("最近使用和常用设置"), area));
    layout->addLayout(header);

    recommendedSlots_.clear();
    for (int i = 0; i < MaxRecommendedCount; ++i) {
        layout->addWidget(AppUi::divider(Qt::Horizontal, area));
        auto* row = new HomeListRow(ElaIconType::List, {}, true, area);
        row->setObjectName(QStringLiteral("homeRecommendedRow_%1").arg(i));
        connect(row, &HomeListRow::clicked, this, [this, i] {
            if (i < 0 || i >= recommendedSlots_.size()) return;
            const QString pageId = recommendedSlots_.at(i).pageId;
            if (!pageId.isEmpty())
                emit navigateRequested(pageId);
        });
        layout->addWidget(row);
        recommendedSlots_.append(RecommendedSlot{{}, row});
    }
    layout->addStretch(1);
    recommendedCard_ = area;
}

void HomeSettingsTab::buildStartCard()
{
    auto* area = new ElaScrollPageArea(this);
    area->setObjectName(QStringLiteral("homeStartCard"));
    AppUi::configureCard(area);
    area->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);

    auto* layout = new QVBoxLayout(area);
    layout->setContentsMargins(AppUi::Metrics::CardHorizontalPadding, AppUi::Metrics::CardVerticalPadding,
                               AppUi::Metrics::CardHorizontalPadding, 10);
    layout->setSpacing(6);

    auto* header = new QVBoxLayout;
    header->setContentsMargins(4, 0, 4, 6);
    header->setSpacing(3);

    auto* titleRow = new QHBoxLayout;
    titleRow->setContentsMargins(0, 0, 0, 0);
    titleRow->setSpacing(10);
    auto* title = AppUi::text(tr("开始使用"), area, AppUi::Metrics::SectionTitleSize);
    title->setWordWrap(false);
    auto titleFont = title->font();
    titleFont.setWeight(QFont::Medium);
    title->setFont(titleFont);
    titleRow->addWidget(title, 0, Qt::AlignVCenter);
    titleRow->addStretch(1);

    startProgress_ = new ElaProgressBar(area);
    startProgress_->setObjectName(QStringLiteral("homeStartProgress"));
    startProgress_->setMinimum(0);
    startProgress_->setMaximum(2);
    startProgress_->setTextVisible(false);
    startProgress_->setFixedSize(96, 22);
    titleRow->addWidget(startProgress_, 0, Qt::AlignVCenter);
    header->addLayout(titleRow);

    startSubtitle_ = AppUi::caption({}, area);
    startSubtitle_->setObjectName(QStringLiteral("homeStartSubtitle"));
    header->addWidget(startSubtitle_);
    layout->addLayout(header);

    // Row 1: open profile editor
    layout->addWidget(AppUi::divider(Qt::Horizontal, area));
    editProfileRow_ = new HomeListRow(ElaIconType::CalendarDays, tr("打开档案编辑器"), false, area);
    editProfileRow_->setObjectName(QStringLiteral("homeStartEditProfile"));
    editProfileButton_ = AppUi::compactButton(tr("打开编辑器"), editProfileRow_, false);
    editProfileButton_->setObjectName(QStringLiteral("homeStartEditProfileButton"));
    connect(editProfileButton_, &ElaPushButton::clicked, this, &HomeSettingsTab::profileEditorRequested);
    editProfileRow_->setTrailingWidget(editProfileButton_);
    layout->addWidget(editProfileRow_);

    // Row 2: import schedule
    layout->addWidget(AppUi::divider(Qt::Horizontal, area));
    importScheduleRow_ = new HomeListRow(ElaIconType::FileImport, tr("导入已有课表"), true, area);
    importScheduleRow_->setObjectName(QStringLiteral("homeStartImport"));
    connect(importScheduleRow_, &HomeListRow::clicked, this, [this] {
        emit navigateRequested(QStringLiteral("profiles"));
    });
    layout->addWidget(importScheduleRow_);

    // Row 3: configure reminders
    layout->addWidget(AppUi::divider(Qt::Horizontal, area));
    reminderRow_ = new HomeListRow(ElaIconType::Bell, tr("配置提醒与声音"), true, area);
    reminderRow_->setObjectName(QStringLiteral("homeStartReminders"));
    connect(reminderRow_, &HomeListRow::clicked, this, [this] {
        emit navigateRequested(QStringLiteral("reminders"));
    });
    layout->addWidget(reminderRow_);

    // Row 4: interactive onboarding
    layout->addWidget(AppUi::divider(Qt::Horizontal, area));
    onboardingRow_ = new HomeListRow(ElaIconType::Compass, tr("体验新手引导"), true, area);
    onboardingRow_->setObjectName(QStringLiteral("homeStartOnboarding"));
    onboardingRow_->setSubtitle(tr("跟着界面逐步熟悉核心功能"));
    onboardingRow_->setStatusVisual(ElaIconType::Compass, IconBadge::Tone::Neutral);
    connect(onboardingRow_, &HomeListRow::clicked, this, &HomeSettingsTab::onboardingRequested);
    layout->addWidget(onboardingRow_);

    layout->addStretch(1);
    startCard_ = area;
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

void HomeSettingsTab::setRecentPages(const QStringList& pageIds)
{
    QStringList cleaned;
    for (const QString& raw : pageIds) {
        const QString id = raw.trimmed();
        if (id.isEmpty() || id == QStringLiteral("home") || cleaned.contains(id) || !findEntry(id))
            continue;
        cleaned.append(id);
    }
    if (recentPages_ == cleaned) return;
    recentPages_ = std::move(cleaned);
    refreshRecommended();
}

const HomeSettingsTab::PageCatalogEntry* HomeSettingsTab::findEntry(const QString& pageId) const
{
    for (const auto& entry : catalog_) {
        if (entry.pageId == pageId)
            return &entry;
    }
    return nullptr;
}

QStringList HomeSettingsTab::resolveRecommendedPageIds() const
{
    static const QStringList defaults = {
        QStringLiteral("courseBar"),
        QStringLiteral("reminders"),
        QStringLiteral("profiles"),
        QStringLiteral("appearance"),
        QStringLiteral("countdown"),
        QStringLiteral("automation")
    };
    QStringList result;
    for (const QString& id : recentPages_) {
        if (findEntry(id) && !result.contains(id))
            result.append(id);
        if (result.size() >= MaxRecommendedCount) return result;
    }
    for (const QString& id : defaults) {
        if (findEntry(id) && !result.contains(id))
            result.append(id);
        if (result.size() >= MaxRecommendedCount) return result;
    }
    for (const auto& entry : catalog_) {
        if (!result.contains(entry.pageId))
            result.append(entry.pageId);
        if (result.size() >= MaxRecommendedCount) break;
    }
    return result;
}

void HomeSettingsTab::refresh()
{
    refreshOverview();
    refreshRecommended();
    refreshStartCard();
    relayoutCards(width() - 2 * AppUi::Metrics::PageHorizontalMargin);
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

void HomeSettingsTab::refreshRecommended()
{
    const QStringList ids = resolveRecommendedPageIds();
    for (int i = 0; i < recommendedSlots_.size(); ++i) {
        auto& slot = recommendedSlots_[i];
        if (!slot.row) continue;
        if (i >= ids.size()) {
            slot.pageId.clear();
            slot.row->hide();
            continue;
        }
        const PageCatalogEntry* entry = findEntry(ids.at(i));
        if (!entry) {
            slot.pageId.clear();
            slot.row->hide();
            continue;
        }
        slot.pageId = entry->pageId;
        const QString status = entry->statusText ? entry->statusText() : QString();
        slot.row->setEntry(entry->icon, entry->title, status, IconBadge::Tone::Accent);
        slot.row->show();
    }
}

void HomeSettingsTab::refreshStartCard()
{
    if (!startCard_) return;
    const Profile& baseline = ProfileManager::instance().baselineProfile();
    const Config& config = ConfigManager::instance().config();

    const int subjectCount = static_cast<int>(baseline.subjects.size());
    const bool hasSubjects = subjectCount > 0;
    int weekCount = 0;
    int classCount = 0;
    const bool hasClasses = hasAnyScheduledClass(baseline, weekCount, classCount);
    const bool scheduleReady = hasSubjects && hasClasses;
    const int completedRequired = (hasSubjects ? 1 : 0) + (hasClasses ? 1 : 0);

    startProgress_->setValue(completedRequired);
    startProgress_->setVisible(!scheduleReady);
    startSubtitle_->setText(scheduleReady
        ? tr("基础课表已就绪：%1 个科目 · %2 张周课表（%3 节排课）").arg(subjectCount).arg(weekCount).arg(classCount)
        : tr("完成以下步骤，开始使用（课表准备 %1 / 2）").arg(completedRequired));

    if (editProfileButton_ && editProfileButton_->property("appUiPrimary").toBool() != !scheduleReady) {
        AppUi::configureActionButton(editProfileButton_, !scheduleReady);
        AppUi::sizeCompactButton(editProfileButton_);
    }

    editProfileRow_->setStatusVisual(hasClasses ? ElaIconType::CircleCheck : ElaIconType::CalendarDays,
                                     hasClasses ? IconBadge::Tone::Success : IconBadge::Tone::Accent);
    if (hasClasses) {
        QString desc = tr("已配置 %1 张周课表，共 %2 节课程").arg(weekCount).arg(classCount);
        if (!baseline.semesterStartDate.isValid())
            desc += tr(" · 单双周需填写学期第一天");
        editProfileRow_->setSubtitle(desc);
    } else if (weekCount == 0) {
        editProfileRow_->setSubtitle(tr("尚未新建周课表，添加科目后排好每日课程"));
    } else {
        editProfileRow_->setSubtitle(tr("已有 %1 张周课表，请补充每日课程").arg(weekCount));
    }

    importScheduleRow_->setStatusVisual(hasSubjects ? ElaIconType::CircleCheck : ElaIconType::FileImport,
                                        hasSubjects ? IconBadge::Tone::Success : IconBadge::Tone::Accent);
    importScheduleRow_->setSubtitle(hasSubjects
        ? tr("已添加 %1 个科目，也可继续导入其他课表").arg(subjectCount)
        : tr("支持旧版 ClassTopLand、ClassIsland、Class Widgets 与 CSES"));

    const auto& reminders = config.reminderConfig;
    bool anySound = false;
    bool anyTts = false;
    for (const auto& entry : reminders.audio.types) {
        anySound = anySound || entry.soundEnabled;
        anyTts = anyTts || entry.ttsEnabled;
    }
    if (!reminders.enable) {
        reminderRow_->setSubtitle(tr("提醒已关闭，可前往开启上课、下课或课前提示"));
    } else {
        const QString audioNote = (anySound || anyTts)
            ? tr("已启用%1%2%3")
                  .arg(anySound ? tr("提示音") : QString(),
                       (anySound && anyTts) ? tr("与") : QString(),
                       anyTts ? tr("语音朗读") : QString())
            : tr("提示音与语音朗读未开启");
        reminderRow_->setSubtitle(tr("课前 %1 分钟 · %2").arg(reminders.advanceMinutes).arg(audioNote));
    }
    reminderRow_->setStatusVisual(ElaIconType::Bell,
                                  reminders.enable ? IconBadge::Tone::Accent : IconBadge::Tone::Neutral);

    if (startFirst_ != !scheduleReady) {
        startFirst_ = !scheduleReady;
        relayoutCards(width() - 2 * AppUi::Metrics::PageHorizontalMargin, true);
    }
}

void HomeSettingsTab::relayoutCards(int availableWidth, bool force)
{
    if (!cardsGrid_ || !recommendedCard_ || !startCard_) return;
    const bool twoCol = availableWidth >= TwoColumnThreshold;
    if (layoutInitialized_ && !force && twoColumn_ == twoCol) return;
    layoutInitialized_ = true;
    twoColumn_ = twoCol;

    while (QLayoutItem* item = cardsGrid_->takeAt(0))
        delete item;

    QWidget* first = startFirst_ ? startCard_ : recommendedCard_;
    QWidget* second = startFirst_ ? recommendedCard_ : startCard_;
    if (twoCol) {
        cardsGrid_->setColumnStretch(0, 1);
        cardsGrid_->setColumnStretch(1, 1);
        cardsGrid_->addWidget(first, 0, 0);
        cardsGrid_->addWidget(second, 0, 1);
    } else {
        cardsGrid_->setColumnStretch(0, 1);
        cardsGrid_->setColumnStretch(1, 0);
        cardsGrid_->addWidget(first, 0, 0);
        cardsGrid_->addWidget(second, 1, 0);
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
    relayoutCards(event->size().width() - 2 * AppUi::Metrics::PageHorizontalMargin);
}

#include "HomeSettingsTab.moc"
