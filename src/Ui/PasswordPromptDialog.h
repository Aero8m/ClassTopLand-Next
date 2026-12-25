#ifndef CLASSTOPLAND_NEXT_PASSWORDPROMPTDIALOG_H
#define CLASSTOPLAND_NEXT_PASSWORDPROMPTDIALOG_H

#include <ElaDialog.h>
#include <QRect>
#include <functional>

class ElaLineEdit;
class ElaPushButton;
class ElaText;
class QShowEvent;

class PasswordPromptDialog final : public ElaDialog
{
    Q_OBJECT
public:
    explicit PasswordPromptDialog(const QString& title,
                                  const QString& message,
                                  const QString& actionText = QStringLiteral("解锁"),
                                  QWidget* parent = nullptr);

    void setValidator(std::function<QString(const QString&)> validator);
    void positionNear(const QRect& anchorGeometry);
    QString password() const;

protected:
    void showEvent(QShowEvent* event) override;

private:
    void handleSubmit();
    void updateDialogSize();

    std::function<QString(const QString&)> validator_;
    ElaLineEdit* passwordEdit_ = nullptr;
    ElaText* errorLabel_ = nullptr;
    ElaPushButton* cancelButton_ = nullptr;
    ElaPushButton* confirmButton_ = nullptr;
};

#endif // CLASSTOPLAND_NEXT_PASSWORDPROMPTDIALOG_H
