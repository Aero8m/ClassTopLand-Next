#ifndef CLASSTOPLAND_NEXT_PASSWORDPROTECTIONCONFIG_H
#define CLASSTOPLAND_NEXT_PASSWORDPROTECTIONCONFIG_H

#include <QString>

struct PasswordProtectionConfig
{
    bool enabled = false;
    QString passwordSalt;
    QString passwordHash;

    bool operator==(const PasswordProtectionConfig& other) const
    {
        return enabled == other.enabled
            && passwordSalt == other.passwordSalt
            && passwordHash == other.passwordHash;
    }

    bool operator!=(const PasswordProtectionConfig& other) const
    {
        return !(*this == other);
    }
};

namespace PasswordProtection {
PasswordProtectionConfig create(const QString& password);
bool verify(const PasswordProtectionConfig& config, const QString& input);
bool validate(const PasswordProtectionConfig& config, QString* error = nullptr);
} // namespace PasswordProtection

#endif // CLASSTOPLAND_NEXT_PASSWORDPROTECTIONCONFIG_H
