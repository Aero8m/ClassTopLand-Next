#include "PasswordPromptDialog.h"
#include "UiWidgets.h"
#include "../Utils/LinuxWindow/LinuxWindowHelper.h"

#include <ElaLineEdit.h>
#include <ElaPushButton.h>
#include <ElaText.h>
#include <QCursor>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QScreen>
#include <QShowEvent>
#include <QTimer>
#include <QVBoxLayout>
#include <utility>

namespace {
constexpr int kDialogWidth = 400;
}

PasswordPromptDialog::PasswordPromptDialog(const QString& title,
                                           const QString& message,
                                           const QString& actionText,
                                           QWidget* parent)
    : ElaDialog(parent)
{
    setObjectName(QStringLiteral("PasswordPromptDialog"));
    setWindowTitle(title);
    setWindowIcon(QIcon(QStringLiteral(":/res/images/icon.png")));
    setIsStayTop(true);
    setIsFixedSize(true);
    setIsDefaultClosed(false);
    setAppBarHeight(36);
    setWindowButtonFlags(ElaAppBarType::CloseButtonHint);
    setAttribute(Qt::WA_QuitOnClose, false);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(24, 16, 24, 20);
    layout->setSpacing(12);

    auto* heading = AppUi::text(title, this, AppUi::Metrics::DialogTitleSize);
    layout->addWidget(heading);

    if (!message.isEmpty()) {
        auto* description = AppUi::caption(message, this);
        description->setWordWrap(true);
        layout->addWidget(description);
    }

    passwordEdit_ = new ElaLineEdit(this);
    passwordEdit_->setObjectName(QStringLiteral("passwordPromptEdit"));
    passwordEdit_->setAccessibleName(tr("密码"));
    passwordEdit_->setEchoMode(QLineEdit::Password);
    passwordEdit_->setPlaceholderText(tr("请输入密码"));
    passwordEdit_->setFixedHeight(ElaWidgetToolsSize::DefaultControlHeight);
    layout->addWidget(passwordEdit_);

    errorLabel_ = AppUi::errorText({}, this);
    errorLabel_->setObjectName(QStringLiteral("passwordPromptError"));
    errorLabel_->hide();
    layout->addWidget(errorLabel_);

    auto* actions = new QHBoxLayout;
    actions->setContentsMargins(0, 4, 0, 0);
    actions->setSpacing(AppUi::Metrics::ActionSpacing);
    actions->addStretch();
    cancelButton_ = AppUi::compactButton(tr("取消"), this);
    cancelButton_->setObjectName(QStringLiteral("passwordPromptCancel"));
    confirmButton_ = AppUi::compactButton(actionText, this, true);
    confirmButton_->setObjectName(QStringLiteral("passwordPromptConfirm"));
    confirmButton_->setDefault(true);
    actions->addWidget(cancelButton_);
    actions->addWidget(confirmButton_);
    layout->addLayout(actions);

    connect(this, &ElaDialog::closeButtonClicked, this, &QDialog::reject);
    connect(cancelButton_, &ElaPushButton::clicked, this, &QDialog::reject);
    connect(confirmButton_, &ElaPushButton::clicked, this, &PasswordPromptDialog::handleSubmit);
    connect(passwordEdit_, &QLineEdit::returnPressed, this, &PasswordPromptDialog::handleSubmit);
    connect(passwordEdit_, &QLineEdit::textEdited, this, [this] {
        if (errorLabel_->isVisible()) {
            errorLabel_->clear();
            errorLabel_->hide();
            updateDialogSize();
        }
    });

    updateDialogSize();
}

void PasswordPromptDialog::setValidator(std::function<QString(const QString&)> validator)
{
    validator_ = std::move(validator);
}

QString PasswordPromptDialog::password() const
{
    return passwordEdit_->text();
}

void PasswordPromptDialog::positionNear(const QRect& anchorGeometry)
{
    QScreen* screen = nullptr;
    if (anchorGeometry.isValid()) {
        screen = QGuiApplication::screenAt(anchorGeometry.center());
    } else if (LinuxWindowHelper::isCursorPositionReliable()) {
        screen = QGuiApplication::screenAt(QCursor::pos());
    }
    if (!screen) screen = QGuiApplication::primaryScreen();
    if (!screen) return;
    const QRect available = screen->availableGeometry();
    QPoint position = available.center() - QPoint(width() / 2, height() / 2);
    position.setX(qBound(available.left(), position.x(), qMax(available.left(), available.right() - width() + 1)));
    position.setY(qBound(available.top(), position.y(), qMax(available.top(), available.bottom() - height() + 1)));
    move(position);
}

void PasswordPromptDialog::showEvent(QShowEvent* event)
{
    ElaDialog::showEvent(event);
    AppUi::syncWindowBackdropOnShow(this);
    QTimer::singleShot(0, passwordEdit_, [edit = passwordEdit_] {
        edit->setFocus(Qt::ActiveWindowFocusReason);
        edit->selectAll();
    });
}

void PasswordPromptDialog::handleSubmit()
{
    const QString input = passwordEdit_->text();
    const QString error = validator_ ? validator_(input) : tr("密码验证器未就绪");
    if (!error.isEmpty()) {
        errorLabel_->setText(error);
        errorLabel_->show();
        updateDialogSize();
        passwordEdit_->setFocus();
        passwordEdit_->selectAll();
        return;
    }
    accept();
}

void PasswordPromptDialog::updateDialogSize()
{
    if (auto* l = layout()) {
        l->invalidate();
        l->activate();
        const int h = l->hasHeightForWidth() ? l->totalHeightForWidth(kDialogWidth) : l->totalSizeHint().height();
        setFixedSize(kDialogWidth, qMax(180, h));
    } else {
        setFixedSize(kDialogWidth, 200);
    }
}
