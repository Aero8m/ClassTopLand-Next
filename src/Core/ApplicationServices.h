#pragma once

#include <QCoreApplication>
#include <QPointer>

// Construct after QApplication and before any windows. Services are released in
// reverse creation order while the GUI thread and its platform backend still exist.
class ApplicationServices final
{
public:
    ApplicationServices() { current_ = this; }
    ApplicationServices(const ApplicationServices&) = delete;
    ApplicationServices& operator=(const ApplicationServices&) = delete;
    ~ApplicationServices()
    {
        while (!services_.isEmpty()) delete services_.takeLast().data();
        current_ = nullptr;
    }

    static void own(QObject* service)
    {
        if (current_) current_->services_.append(QPointer<QObject>(service));
        else service->setParent(QCoreApplication::instance());
    }

private:
    inline static ApplicationServices* current_ = nullptr;
    QList<QPointer<QObject>> services_;
};
