#ifndef CLASSTOPLAND_NEXT_PASSWORDPROTECTIONCONFIG_H
#define CLASSTOPLAND_NEXT_PASSWORDPROTECTIONCONFIG_H

#include <QString>

struct PasswordProtectionConfig
{
    bool enabled = false;
    QString algorithm;
    int iterations = 0;
    QString passwordSalt;
    QString passwordHash;

    bool operator==(const PasswordProtectionConfig& other) const
    {
        return enabled == other.enabled
            && algorithm == other.algorithm
            && iterations == other.iterations
            && passwordSalt == other.passwordSalt
            && passwordHash == other.passwordHash;
    }

    bool operator!=(const PasswordProtectionConfig& other) const
    {
        return !(*this == other);
    }
};

class QJsonObject;

namespace PasswordProtection {
PasswordProtectionConfig create(const QString& password);
bool verify(const PasswordProtectionConfig& config, const QString& input);
bool validate(const PasswordProtectionConfig& config, QString* error = nullptr);
bool decodeJson(const QJsonObject& object, PasswordProtectionConfig& config, QString* error = nullptr);
} // namespace PasswordProtection

#endif // CLASSTOPLAND_NEXT_PASSWORDPROTECTIONCONFIG_H
