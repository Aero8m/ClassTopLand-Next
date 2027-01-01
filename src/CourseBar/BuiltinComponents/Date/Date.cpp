#include "Date.h"
#include "../../CourseBarLabel.h"
#include <QDateTime>
Date::Date(QWidget* parent) : ICourseBarComponent(parent)
{
    // init ui
    dateLabel = new CourseBarLabel(this);
    dateLabel->setObjectName(QStringLiteral("dateText"));
    dateLabel->setAlignment(Qt::AlignCenter);
    dateLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);

    layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSizeConstraint(QLayout::SetNoConstraint);
    layout->addWidget(dateLabel);
    updateMetrics();

    // init timer
    timer = new QTimer(this);
    timer->setSingleShot(true);
    timer->setTimerType(Qt::CoarseTimer);
    connect(timer, &QTimer::timeout, this, &Date::refreshDate);

    refreshDate();
}

Date::~Date()
{
    delete timer;
}

void Date::refreshDate()
{
    static QString weekdays = QStringLiteral("一二三四五六日");
    const QDateTime now = QDateTime::currentDateTime();
    const QDate date = now.date();
    QString text = QStringLiteral("周%1 %2")
        .arg(weekdays.at(date.dayOfWeek() - 1))
        .arg(date.toString("MM/dd"));
    if (dateLabel->text() != text) {
        dateLabel->setText(text);
        notifyPreferredSizeChanged();
    }
    // Wake at the next local midnight, capped at 60s to pick up clock/time zone changes promptly.
    const QDateTime nextMidnight = date.addDays(1).startOfDay();
    const qint64 delayMs = qBound(qint64(50), now.msecsTo(nextMidnight) + 50, qint64(60000));
    timer->start(static_cast<int>(delayMs));
}

QSize Date::sizeHint() const
{
    return QSize(metrics().textWidth(dateLabel->text(), dateLabel->font()), metrics().height);
}

void Date::updateMetrics()
{
    static_cast<CourseBarLabel*>(dateLabel)->setTextColor(metrics().appearance.text.color);
    dateLabel->setFont(metrics().font());
    dateLabel->setContentsMargins(metrics().textGuard(), 0, metrics().textGuard(), 0);
}
