#pragma once

#include "../Core/Model/DesktopCountdownConfig.h"
#include <QElapsedTimer>
#include <QWidget>
#include <QStringList>
#include <functional>

class QLabel;
class QTimer;
class QScreen;

class DesktopCountdown final : public QWidget
{
    Q_OBJECT
public:
    using Clock = std::function<QDateTime()>;
    explicit DesktopCountdown(QWidget* parent = nullptr);
    explicit DesktopCountdown(Clock clock, QWidget* parent = nullptr);

public slots:
    void reloadConfig();
    void refresh();

protected:
    bool event(QEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    void watchScreen(QScreen* screen);
    void updateGeometryAndFonts(bool stabilizeNumberWidth);
    QScreen* targetScreen() const;
    DesktopCountdownConfig config_;
    Clock clock_;
    QTimer* timer_;
    QLabel* title_;
    QLabel* prefix_;
    QLabel* number_;
    QLabel* unit_;
    QLabel* tail_;
    QLabel* english_;
    QWidget* accent_;
    QStringList layoutKey_;
    QStringList maskLayoutKey_;
    QSize maskSize_;
    QElapsedTimer maskTimer_;
    QString displayedEnglish_;
    QRect contentBounds_;
    bool maskActive_ = false;
    bool expired_ = false;
};
