#ifndef CLASSTOPLAND_NEXT_PASSWORDPROTECTIONSETTINGSTAB_H
#define CLASSTOPLAND_NEXT_PASSWORDPROTECTIONSETTINGSTAB_H

#include <ElaScrollPage.h>

class ElaPushButton;
class ElaText;
class ElaToggleSwitch;

class PasswordProtectionSettingsTab final : public ElaScrollPage
{
    Q_OBJECT
public:
    explicit PasswordProtectionSettingsTab(QWidget* parent = nullptr);

private:
    void refreshState();
    void handleToggle(bool enabled);
    void enableProtection();
    void disableProtection();
    void changePassword();

    ElaToggleSwitch* enableSwitch_ = nullptr;
    ElaText* statusDescription_ = nullptr;
    ElaPushButton* changePasswordButton_ = nullptr;
};

#endif // CLASSTOPLAND_NEXT_PASSWORDPROTECTIONSETTINGSTAB_H
