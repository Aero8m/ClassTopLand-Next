#include "PasswordProtectionConfig.h"

#include <QByteArray>
#include <QCryptographicHash>
#include <QJsonObject>
#include <QMessageAuthenticationCode>
#include <QRandomGenerator>
#include <QRegularExpression>

namespace {
constexpr int kMinSaltBytes = 16;
constexpr int kHashBytes = 32;
constexpr int kDefaultIterations = 600000;
constexpr int kMinIterations = 10000;
constexpr int kMaxIterations = 10000000;
constexpr auto kPbkdf2Algorithm = "pbkdf2-sha256";
constexpr auto kLegacyAlgorithm = "sha256";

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

QByteArray pbkdf2HmacSha256(const QByteArray& passwordBytes, const QByteArray& saltBytes, int iterations)
{
    QByteArray saltBlock = saltBytes;
    saltBlock.append('\0');
    saltBlock.append('\0');
    saltBlock.append('\0');
    saltBlock.append('\x01');

    QMessageAuthenticationCode mac(QCryptographicHash::Sha256, passwordBytes);
    mac.addData(saltBlock);
    QByteArray u = mac.result();
    QByteArray derived = u;
    for (int round = 1; round < iterations; ++round) {
        mac.reset();
        mac.addData(u);
        u = mac.result();
        for (qsizetype i = 0; i < derived.size(); ++i)
            derived[i] = static_cast<char>(static_cast<unsigned char>(derived[i]) ^
                                           static_cast<unsigned char>(u[i]));
    }
    return derived;
}

QByteArray computeHash(const QByteArray& saltBytes, const QString& password,
                       const QString& algorithm, int iterations)
{
    if (algorithm == QLatin1String(kPbkdf2Algorithm))
        return pbkdf2HmacSha256(password.toUtf8(), saltBytes, iterations);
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
    config.algorithm = QString::fromLatin1(kPbkdf2Algorithm);
    config.iterations = kDefaultIterations;
    config.passwordSalt = QString::fromLatin1(salt.toHex());
    config.passwordHash = QString::fromLatin1(computeHash(salt, password, config.algorithm, config.iterations).toHex());
    return config;
}

bool verify(const PasswordProtectionConfig& config, const QString& input)
{
    if (!config.enabled) return true;
    if (!validate(config)) return false;
    const QByteArray salt = QByteArray::fromHex(config.passwordSalt.toLatin1());
    const QByteArray expected = QByteArray::fromHex(config.passwordHash.toLatin1());
    return constantTimeEqual(computeHash(salt, input, config.algorithm, config.iterations), expected);
}

bool validate(const PasswordProtectionConfig& config, QString* error)
{
    const auto validAlgo = [&] {
        if (config.algorithm.isEmpty() || config.algorithm == QLatin1String(kLegacyAlgorithm))
            return true;
        if (config.algorithm == QLatin1String(kPbkdf2Algorithm))
            return config.iterations >= kMinIterations && config.iterations <= kMaxIterations;
        return false;
    };
    if (!config.enabled) {
        if (!config.passwordSalt.isEmpty() && !isValidHex(config.passwordSalt, kMinSaltBytes))
            return fail(error, QStringLiteral("config.passwordProtectionConfig.passwordSalt must be valid hex"));
        if (!config.passwordHash.isEmpty() && !isValidHex(config.passwordHash, kHashBytes, kHashBytes))
            return fail(error, QStringLiteral("config.passwordProtectionConfig.passwordHash must be a 64-character hex string"));
        if (!config.algorithm.isEmpty() && !validAlgo())
            return fail(error, QStringLiteral("config.passwordProtectionConfig.algorithm or iterations is invalid"));
        return true;
    }
    if (!validAlgo())
        return fail(error, QStringLiteral("config.passwordProtectionConfig.algorithm or iterations is invalid"));
    if (!isValidHex(config.passwordSalt, kMinSaltBytes))
        return fail(error, QStringLiteral("config.passwordProtectionConfig.passwordSalt must be valid hex with at least 16 bytes"));
    if (!isValidHex(config.passwordHash, kHashBytes, kHashBytes))
        return fail(error, QStringLiteral("config.passwordProtectionConfig.passwordHash must be a 64-character hex string"));
    return true;
}

bool decodeJson(const QJsonObject& password, PasswordProtectionConfig& config, QString* error)
{
    const QString path = QStringLiteral("config.passwordProtectionConfig");
    const auto enabled = password.value(QStringLiteral("enabled"));
    const auto algorithm = password.value(QStringLiteral("algorithm"));
    const auto iterations = password.value(QStringLiteral("iterations"));
    const auto salt = password.value(QStringLiteral("passwordSalt"));
    const auto hash = password.value(QStringLiteral("passwordHash"));
    if (!enabled.isUndefined() && !enabled.isBool())
        return fail(error, path + QStringLiteral(".enabled must be a boolean"));
    if (!algorithm.isUndefined() && !algorithm.isString())
        return fail(error, path + QStringLiteral(".algorithm must be a string"));
    if (!iterations.isUndefined() && (!iterations.isDouble() || iterations.toDouble() != iterations.toInt()))
        return fail(error, path + QStringLiteral(".iterations must be an integer"));
    if (!salt.isUndefined() && !salt.isString())
        return fail(error, path + QStringLiteral(".passwordSalt must be a string"));
    if (!hash.isUndefined() && !hash.isString())
        return fail(error, path + QStringLiteral(".passwordHash must be a string"));
    config.enabled = enabled.toBool(false);
    config.algorithm = algorithm.toString().toLower();
    config.iterations = iterations.toInt(0);
    config.passwordSalt = salt.toString().toLower();
    config.passwordHash = hash.toString().toLower();
    return true;
}
} // namespace PasswordProtection
