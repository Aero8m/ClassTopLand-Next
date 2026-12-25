#include "PasswordProtectionConfig.h"

#include <QByteArray>
#include <QCryptographicHash>
#include <QRandomGenerator>
#include <QRegularExpression>

namespace {
constexpr int kMinSaltBytes = 16;
constexpr int kHashBytes = 32;

bool fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return false;
}

bool isValidHex(const QString& value, int minBytes, int exactBytes = -1)
{
    static const QRegularExpression hexPattern(QStringLiteral("\\A[0-9a-fA-F]+\\z"));
    if (value.isEmpty() || (value.size() % 2) != 0 || !hexPattern.match(value).hasMatch())
        return false;
    const int byteCount = static_cast<int>(value.size() / 2);
    if (exactBytes >= 0) return byteCount == exactBytes;
    return byteCount >= minBytes;
}

QByteArray computeHash(const QByteArray& saltBytes, const QString& password)
{
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(saltBytes);
    hash.addData(password.toUtf8());
    return hash.result();
}

bool constantTimeEqual(const QByteArray& left, const QByteArray& right)
{
    if (left.size() != right.size()) return false;
    unsigned char diff = 0;
    for (qsizetype i = 0; i < left.size(); ++i)
        diff |= static_cast<unsigned char>(left.at(i) ^ right.at(i));
    return diff == 0;
}
} // namespace

namespace PasswordProtection {
PasswordProtectionConfig create(const QString& password)
{
    QByteArray salt(kMinSaltBytes, Qt::Uninitialized);
    auto* generator = QRandomGenerator::system();
    for (qsizetype i = 0; i < salt.size(); i += 4) {
        const quint32 word = generator->generate();
        for (int byte = 0; byte < 4 && (i + byte) < salt.size(); ++byte)
            salt[i + byte] = static_cast<char>((word >> (byte * 8)) & 0xFFu);
    }
    PasswordProtectionConfig config;
    config.enabled = true;
    config.passwordSalt = QString::fromLatin1(salt.toHex());
    config.passwordHash = QString::fromLatin1(computeHash(salt, password).toHex());
    return config;
}

bool verify(const PasswordProtectionConfig& config, const QString& input)
{
    if (!config.enabled) return true;
    if (!validate(config)) return false;
    const QByteArray salt = QByteArray::fromHex(config.passwordSalt.toLatin1());
    const QByteArray expected = QByteArray::fromHex(config.passwordHash.toLatin1());
    return constantTimeEqual(computeHash(salt, input), expected);
}

bool validate(const PasswordProtectionConfig& config, QString* error)
{
    if (!config.enabled) {
        if (!config.passwordSalt.isEmpty() && !isValidHex(config.passwordSalt, kMinSaltBytes))
            return fail(error, QStringLiteral("config.passwordProtectionConfig.passwordSalt must be valid hex"));
        if (!config.passwordHash.isEmpty() && !isValidHex(config.passwordHash, kHashBytes, kHashBytes))
            return fail(error, QStringLiteral("config.passwordProtectionConfig.passwordHash must be a 64-character hex string"));
        return true;
    }
    if (!isValidHex(config.passwordSalt, kMinSaltBytes))
        return fail(error, QStringLiteral("config.passwordProtectionConfig.passwordSalt must be valid hex with at least 16 bytes"));
    if (!isValidHex(config.passwordHash, kHashBytes, kHashBytes))
        return fail(error, QStringLiteral("config.passwordProtectionConfig.passwordHash must be a 64-character hex string"));
    return true;
}
} // namespace PasswordProtection
