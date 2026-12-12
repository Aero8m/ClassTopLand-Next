#pragma once
#include <ElaWidget.h>
#include <QJsonObject>

class PluginWindow final : public ElaWidget
{
    Q_OBJECT
  public:
    PluginWindow(const QString &package, bool preview);
    QString apply(QJsonObject patch);
    QJsonObject snapshot() const;
    void present(bool visible, bool activate = false);
    void suppress(bool value);
    void place();
    bool anchored() const { return options_.contains("anchor"); }
    bool hideOnClose() const { return options_.value("hideOnClose").toBool(); }
  signals:
    void windowEvent(const QString &name, const QJsonValue &value);
    void closeRequested();

  protected:
    void paintEvent(QPaintEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    bool event(QEvent *event) override;

  private:
    QString package_;
    QJsonObject options_;
    bool suppressed_ = false, wanted_ = false, preview_ = false;
    bool configuring_ = false;
};
