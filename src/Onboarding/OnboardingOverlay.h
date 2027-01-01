#pragma once

#include <ElaScrollPageArea.h>
#include <QPointer>
#include <QPropertyAnimation>
#include <QRect>

class OnboardingCard;

class OnboardingOverlay final : public ElaScrollPageArea
{
    Q_OBJECT
    Q_PROPERTY(QRectF spotlight READ spotlight WRITE setSpotlight)
public:
    static constexpr int StepCount = 14;
    OnboardingOverlay();
    void present(int step, const QString& title, const QString& body, QWidget* target, QScreen* fallback,
                 const QString& section = {});
    void reposition(QWidget* target, QScreen* fallback);
    void fadeOut();
    void dismiss();

signals:
    void next();
    void back();
    void skip();
    void skipPage();
    void faded();

protected:
    void paintEvent(QPaintEvent*) override;
    void closeEvent(QCloseEvent* event) override;

private:
    QRectF spotlight() const { return spotlight_; }
    void setSpotlight(const QRectF& rect);
    OnboardingCard* card_;
    QPointer<QScreen> requestedScreen_;
    QRect requestedBounds_;
    QRectF spotlight_;
    QRectF destination_;
    QPropertyAnimation focus_;
    QPropertyAnimation fade_;
    QPropertyAnimation floatIn_;
    QPropertyAnimation reveal_;
};
