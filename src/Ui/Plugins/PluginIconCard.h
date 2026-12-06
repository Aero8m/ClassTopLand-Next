#pragma once

#include <ElaImageCard.h>
#include <ElaWidgetToolsDef.h>
#include <QImage>
#include <QString>

namespace Plugins
{
struct Manifest;
}

/**
 * @brief 插件管理与安装界面共用的圆角图标显示控件，自动适配主题配色与高 DPI 缩放。
 */
class PluginIconCard final : public ElaImageCard
{
    Q_OBJECT

  public:
    explicit PluginIconCard(int boxSize = 44, int glyphSize = 28, QWidget *parent = nullptr);

    void setPluginIcon(const Plugins::Manifest &manifest);
    void setPluginIcon(const QString &iconPath, ElaIconType::IconName iconName);
    void setPluginIcon(const QImage &image, ElaIconType::IconName iconName = ElaIconType::PuzzlePiece);

    static QImage renderGlyphImage(ElaIconType::IconName iconName, int boxSize, int glyphSize, qreal dpr,
                                   const QColor &color);
    static QImage renderCustomImage(const QImage &source, int boxSize, qreal dpr);

  protected:
    void paintEvent(QPaintEvent *event) override;
    bool event(QEvent *event) override;

  private:
    void refreshImage();

    int boxSize_ = 44;
    int glyphSize_ = 28;
    QString iconPath_;
    QImage iconImage_;
    ElaIconType::IconName iconName_ = ElaIconType::PuzzlePiece;
};
