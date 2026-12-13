#include "BackupArchive.h"
#include "BuildInfo.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QtEndian>
#include <zlib.h>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <bcrypt.h>
#endif

namespace Migration {
using namespace Qt::StringLiterals;
namespace {
constexpr qsizetype limit = 256 * 1024 * 1024;
constexpr qsizetype manifestLimit = 8 * 1024 * 1024;
const QByteArray magic("CTXBACK1");

QByteArray digest(const QByteArray& data)
{
    return QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex();
}

QByteArray crypt(QByteArray data, const QString& password, bool encrypt)
{
    require(!password.isEmpty(), u"请输入备份密码"_s);
#ifdef Q_OS_WIN
    struct Handles {
        BCRYPT_ALG_HANDLE hash = nullptr, aes = nullptr;
        BCRYPT_KEY_HANDLE key = nullptr;
        QByteArray raw = QByteArray(32, 0), secret;
        ~Handles() {
            if (key) BCryptDestroyKey(key);
            if (aes) BCryptCloseAlgorithmProvider(aes, 0);
            if (hash) BCryptCloseAlgorithmProvider(hash, 0);
            SecureZeroMemory(raw.data(), raw.size());
            SecureZeroMemory(secret.data(), secret.size());
        }
    } h;
    h.secret = password.toUtf8();
    const auto ptr = [](QByteArray& b) { return reinterpret_cast<PUCHAR>(b.data()); };
    const auto check = [](NTSTATUS status) { require(status >= 0, u"Windows 加密服务失败"_s); };
    QByteArray salt(16, 0), nonce(12, 0), tag(16, 0);
    if (encrypt) {
        check(BCryptGenRandom(nullptr, ptr(salt), 16, BCRYPT_USE_SYSTEM_PREFERRED_RNG));
        check(BCryptGenRandom(nullptr, ptr(nonce), 12, BCRYPT_USE_SYSTEM_PREFERRED_RNG));
    } else {
        require(data.size() > 52 && data.startsWith(magic), u"备份损坏或格式版本不受支持"_s);
        salt = data.mid(8, 16);
        nonce = data.mid(24, 12);
        tag = data.mid(36, 16);
        data.remove(0, 52);
    }
    check(BCryptOpenAlgorithmProvider(&h.hash, BCRYPT_SHA256_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG));
    check(BCryptDeriveKeyPBKDF2(h.hash, ptr(h.secret), ULONG(h.secret.size()), ptr(salt), 16, 600000, ptr(h.raw), 32, 0));
    check(BCryptOpenAlgorithmProvider(&h.aes, BCRYPT_AES_ALGORITHM, nullptr, 0));
    check(BCryptSetProperty(h.aes, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_GCM, sizeof(BCRYPT_CHAIN_MODE_GCM), 0));
    check(BCryptGenerateSymmetricKey(h.aes, &h.key, nullptr, 0, ptr(h.raw), 32, 0));
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
    BCRYPT_INIT_AUTH_MODE_INFO(info);
    info.pbNonce = ptr(nonce);
    info.cbNonce = 12;
    info.pbTag = ptr(tag);
    info.cbTag = 16;
    ULONG length = 0;
    auto operation = encrypt ? BCryptEncrypt : BCryptDecrypt;
    require(operation(h.key, ptr(data), ULONG(data.size()), &info, nullptr, 0, ptr(data), ULONG(data.size()), &length, 0) >= 0 &&
            length == data.size(), encrypt ? u"加密失败"_s : u"密码错误或备份已损坏"_s);
    return encrypt ? magic + salt + nonce + tag + data : data;
#else
    throw u"完整备份仅支持 Windows"_s;
#endif
}

void validatePath(const QString& path)
{
    static const QRegularExpression invalid(uR"re([\\:*?"<>|\x00-\x1f]|^(?:con|prn|aux|nul|com[0-9]|lpt[0-9])(?:\.|$)|[. ]$)re"_s,
                                             QRegularExpression::CaseInsensitiveOption);
    require(path.size() <= 1024 && !path.isEmpty(), u"备份路径长度无效"_s);
    for (const auto& part : path.split('/'))
        require(!part.isEmpty() && !invalid.match(part).hasMatch() && !part.contains('~'), u"备份路径不安全：%1"_s.arg(path));
}
}

QString checkedPath(const QDir& directory, const QString& relative)
{
    validatePath(relative);
    QString path = directory.absolutePath();
    for (const auto& part : relative.split('/')) {
        path += '/' + part;
        const QFileInfo info(path);
        require(!info.isSymLink() && !info.isJunction() && !info.isSymbolicLink(), u"不允许链接路径：%1"_s.arg(relative));
#ifdef Q_OS_WIN
        const auto attributes = GetFileAttributesW(reinterpret_cast<LPCWSTR>(path.utf16()));
        require(attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_REPARSE_POINT), u"不支持重解析路径"_s);
#endif
    }
    return path;
}

void atomicWrite(const QString& path, const QByteArray& data)
{
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly) || out.write(data) != data.size() || !out.commit())
        throw u"无法写入 %1：%2"_s.arg(path, out.errorString());
}

QByteArray seal(const Files& files, const QString& password, bool undo)
{
    Array list;
    QByteArray payload;
    qsizetype size = 0;
    QSet<QString> paths;
    for (auto it = files.begin(); it != files.end(); ++it) {
        validatePath(it.key());
        size += it.value().size();
        require(size <= limit && list.size() < 50000 && !paths.contains(it.key().toCaseFolded()), u"文件总量超过限制或路径重复"_s);
        paths.insert(it.key().toCaseFolded());
        const auto compressed = qCompress(it.value(), 5);
        list.append(Object{{"path", it.key()}, {"size", it.value().size()}, {"length", compressed.size()},
                           {"sha256", QString::fromLatin1(digest(it.value()))}});
        payload.append(compressed);
    }
    Object manifest{{"version", 1}, {"rollback", undo}, {"build", QStringLiteral(CTX_BUILD_COMMIT)},
                    {"created", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}, {"files", list}};
    const auto bytes = QJsonDocument(manifest).toJson(QJsonDocument::Compact);
    require(bytes.size() <= manifestLimit && payload.size() <= limit + manifestLimit, u"备份清单或数据过大"_s);
    QByteArray prefix(4, 0);
    qToBigEndian(quint32(bytes.size()), prefix.data());
    return crypt(prefix + bytes + payload, password, true);
}

Backup openArchive(const QString& path, const QString& password, bool undo)
{
    QFile file(path);
    require(file.open(QIODevice::ReadOnly) && file.size() <= limit + 3 * manifestLimit, u"无法打开备份或文件过大"_s);
    const auto bytes = crypt(file.read(limit + 3 * manifestLimit + 1), password, false);
    require(bytes.size() > 4, u"缺少备份清单"_s);
    const qsizetype length = qFromBigEndian<quint32>(bytes.data());
    require(length <= manifestLimit && length <= bytes.size() - 4, u"清单大小无效"_s);
    const auto manifest = QJsonDocument::fromJson(bytes.mid(4, length)).object();
    const auto list = manifest["files"].toArray();
    require(manifest["version"].toInt() == 1 && manifest["rollback"] == QJsonValue(undo) &&
            !list.isEmpty() && list.size() <= 50000, u"备份版本、类型或文件数无效"_s);
    Backup result;
    result.created = manifest["created"].toString();
    result.build = manifest["build"].toString();
    qsizetype offset = 4 + length, total = 0;
    QSet<QString> paths;
    for (const QJsonValue entry : list) {
        const auto name = entry["path"].toString();
        validatePath(name);
        const int size = entry["size"].toInt(-1), n = entry["length"].toInt(-1);
        require(!paths.contains(name.toCaseFolded()) && size >= 0 && (total += size) <= limit &&
                n >= 4 && n <= bytes.size() - offset && qFromBigEndian<quint32>(bytes.data() + offset) == quint32(size),
                u"备份路径重复或数据长度异常"_s);
        paths.insert(name.toCaseFolded());
        QByteArray data(size, Qt::Uninitialized);
        if (size) {
            uLongf actual = size;
            require(uncompress(reinterpret_cast<Bytef*>(data.data()), &actual,
                               reinterpret_cast<const Bytef*>(bytes.data() + offset + 4), n - 4) == Z_OK && actual == size,
                    u"备份解压失败"_s);
        } else require(n == 4, u"无效的空文件"_s);
        require(digest(data) == entry["sha256"].toString().toLatin1(), u"备份文件校验失败"_s);
        result.files.insert(name, data);
        offset += n;
    }
    require(offset == bytes.size(), u"备份尾部数据异常"_s);
    if (!undo) inspect(result);
    return result;
}
}
