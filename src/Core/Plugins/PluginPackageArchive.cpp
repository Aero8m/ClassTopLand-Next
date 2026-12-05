#include "PluginPackageArchive.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QMap>
#include <QRegularExpression>
#include <QStringDecoder>
#include <QtEndian>
#include <zlib.h>
#include <algorithm>
#include <array>
#include <utility>

namespace Plugins::PackageArchive
{
namespace
{
constexpr qsizetype MaxArchive = 32 * 1024 * 1024;
constexpr qsizetype MaxContent = 16 * 1024 * 1024;
constexpr int MaxEntries = 512;
constexpr quint32 EndSignature = 0x06054b50;
constexpr quint32 CentralSignature = 0x02014b50;
constexpr quint32 LocalSignature = 0x04034b50;
constexpr quint32 DescriptorSignature = 0x08074b50;
constexpr quint16 Descriptor = 1 << 3;
constexpr quint16 Utf8Names = 1 << 11;
constexpr quint16 Store = 0, Deflate = 8;

struct Entry
{
    QString path;
    QByteArray name;
    quint32 offset = 0, crc = 0, size = 0, compressed = 0;
    quint16 flags = 0, method = Store;
    qsizetype data = 0, end = 0;
    bool directory = false;
};

bool fail(QString *error, const QString &message)
{
    if (error) *error = message;
    return false;
}

bool invalidZip(QString *error)
{
    return fail(error, QStringLiteral("插件包 ZIP 结构损坏，或使用了不支持的 ZIP 功能"));
}

template <typename Number> Number read(QByteArrayView bytes, qsizetype offset)
{
    return qFromLittleEndian<Number>(bytes.data() + offset);
}

template <typename Number> void append(QByteArray &bytes, Number value)
{
    char encoded[sizeof(Number)];
    qToLittleEndian(value, encoded);
    bytes.append(encoded, sizeof(encoded));
}

bool validExtras(QByteArrayView extra)
{
    while (!extra.empty()) {
        if (extra.size() < 4 || read<quint16>(extra, 0) == 1) return false;
        const qsizetype length = 4 + read<quint16>(extra, 2);
        if (length > extra.size()) return false;
        extra = extra.sliced(length);
    }
    return true;
}

bool validPath(const QString &path)
{
    static const QRegularExpression reserved(QStringLiteral(
        "\\A(?:CON|PRN|AUX|NUL|CONIN\\$|CONOUT\\$|COM[0-9¹²³]|LPT[0-9¹²³])\\z"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression forbidden(QStringLiteral("[<>:\"\\\\|?*\\x00-\\x1f]"));
    if (path.isEmpty() || path.size() > 4096 || forbidden.match(path).hasMatch()) return false;
    for (const auto &part : path.split(QLatin1Char('/'))) {
        if (part.isEmpty() || part.size() > 255 || part.endsWith(QLatin1Char('.')) ||
            part.endsWith(QLatin1Char(' ')) ||
            reserved.match(part.section(QLatin1Char('.'), 0, 0).trimmed()).hasMatch()) return false;
    }
    return true;
}

bool localEntry(QByteArrayView bytes, qsizetype central, Entry &entry)
{
    const qsizetype offset = entry.offset;
    if (offset > central - 30 || read<quint32>(bytes, offset) != LocalSignature ||
        read<quint16>(bytes, offset + 6) != entry.flags || read<quint16>(bytes, offset + 8) != entry.method)
        return false;
    const qsizetype nameSize = read<quint16>(bytes, offset + 26);
    const qsizetype extraSize = read<quint16>(bytes, offset + 28);
    entry.data = offset + 30 + nameSize + extraSize;
    if (entry.data > central || entry.compressed > central - entry.data ||
        bytes.sliced(offset + 30, nameSize) != QByteArrayView(entry.name) ||
        !validExtras(bytes.sliced(offset + 30 + nameSize, extraSize))) return false;
    entry.end = entry.data + entry.compressed;
    const auto crc = read<quint32>(bytes, offset + 14);
    const auto compressed = read<quint32>(bytes, offset + 18);
    const auto size = read<quint32>(bytes, offset + 22);
    if (!(entry.flags & Descriptor))
        return crc == entry.crc && compressed == entry.compressed && size == entry.size;
    if ((crc && crc != entry.crc) || (compressed && compressed != entry.compressed) ||
        (size && size != entry.size)) return false;
    const auto matches = [&](qsizetype position) {
        return position <= central - 12 && read<quint32>(bytes, position) == entry.crc &&
            read<quint32>(bytes, position + 4) == entry.compressed && read<quint32>(bytes, position + 8) == entry.size;
    };
    if (entry.end <= central - 16 && read<quint32>(bytes, entry.end) == DescriptorSignature && matches(entry.end + 4)) {
        entry.end += 16;
        return true;
    }
    if (!matches(entry.end)) return false;
    entry.end += 12;
    return true;
}

bool readEntries(QByteArrayView bytes, QList<Entry> &entries, QString *error)
{
    qsizetype end = bytes.size() - 22;
    const qsizetype searchStart = qMax<qsizetype>(0, end - 65535);
    while (end >= searchStart && (read<quint32>(bytes, end) != EndSignature ||
           end + 22 + read<quint16>(bytes, end + 20) != bytes.size())) --end;
    if (end < searchStart || read<quint16>(bytes, end + 4) || read<quint16>(bytes, end + 6))
        return invalidZip(error);
    const int count = read<quint16>(bytes, end + 10);
    const qsizetype central = read<quint32>(bytes, end + 16);
    if (count > MaxEntries) return fail(error, QStringLiteral("插件包超过 512 项"));
    if (!count || count != read<quint16>(bytes, end + 8) ||
        central > end || read<quint32>(bytes, end + 12) != end - central) return invalidZip(error);

    qsizetype total = 0, position = central;
    while (entries.size() < count) {
        if (position > end - 46 || read<quint32>(bytes, position) != CentralSignature) return invalidZip(error);
        const qsizetype nameSize = read<quint16>(bytes, position + 28);
        const qsizetype extraSize = read<quint16>(bytes, position + 30);
        const qsizetype next = position + 46 + nameSize + extraSize + read<quint16>(bytes, position + 32);
        if (next > end || read<quint16>(bytes, position + 34) ||
            !validExtras(bytes.sliced(position + 46 + nameSize, extraSize))) return invalidZip(error);
        Entry entry;
        entry.flags = read<quint16>(bytes, position + 8);
        entry.method = read<quint16>(bytes, position + 10);
        entry.crc = read<quint32>(bytes, position + 16);
        entry.compressed = read<quint32>(bytes, position + 20);
        entry.size = read<quint32>(bytes, position + 24);
        entry.offset = read<quint32>(bytes, position + 42);
        if ((entry.method != Store && entry.method != Deflate) ||
            (entry.flags & ~(Descriptor | Utf8Names | (entry.method == Deflate ? 6 : 0))) ||
            (entry.method == Store && entry.compressed != entry.size)) return invalidZip(error);

        entry.name = bytes.sliced(position + 46, nameSize).toByteArray();
        QStringDecoder decoder(QStringDecoder::Utf8, QStringConverter::Flag::Stateless | QStringConverter::Flag::ConvertInitialBom);
        entry.path = decoder.decode(entry.name);
        entry.directory = entry.path.endsWith(QLatin1Char('/'));
        if (entry.directory) entry.path.chop(1);
        const auto attributes = read<quint32>(bytes, position + 38);
        const auto type = (attributes >> 16) & 0170000;
        if (decoder.hasError() || !validPath(entry.path) || (attributes & 0x400) ||
            ((attributes & 0x10) && !entry.directory) ||
            (type && type != (entry.directory ? 0040000 : 0100000)) || (entry.directory && entry.size))
            return fail(error, QStringLiteral("插件包包含无效路径、链接或特殊文件：%1").arg(entry.path));
        if (entry.size > MaxContent - total) return fail(error, QStringLiteral("插件包解压后超过 16 MiB"));
        total += entry.size;
        if (!localEntry(bytes, central, entry)) return invalidZip(error);
        entries.append(std::move(entry));
        position = next;
    }
    if (position != end) return invalidZip(error);
    std::sort(entries.begin(), entries.end(), [](const Entry &left, const Entry &right) {
        return left.offset < right.offset;
    });
    qsizetype previousEnd = 0;
    for (const auto &entry : std::as_const(entries)) {
        if (entry.offset < previousEnd) return invalidZip(error);
        previousEnd = entry.end;
    }
    return true;
}

bool layout(QList<Entry> &entries, QString *error)
{
    struct Node { QString spelling; bool directory; bool explicitEntry; };
    QMap<QString, Node> paths;
    bool rootManifest = false;
    for (const auto &entry : std::as_const(entries)) {
        rootManifest |= !entry.directory && entry.path == QStringLiteral("manifest.json");
        const auto parts = entry.path.split(QLatin1Char('/'));
        QString path;
        for (qsizetype index = 0; index < parts.size(); ++index) {
            if (!path.isEmpty()) path += QLatin1Char('/');
            path += parts[index];
            const bool last = index + 1 == parts.size(), directory = !last || entry.directory;
            const auto key = path.normalized(QString::NormalizationForm_C).toCaseFolded().toUpper();
            auto existing = paths.find(key);
            if (existing == paths.end()) paths.insert(key, {path, directory, last});
            else if (existing->spelling != path || existing->directory != directory || (last && existing->explicitEntry))
                return fail(error, QStringLiteral("插件包包含重复或冲突的路径：%1").arg(path));
            else existing->explicitEntry |= last;
        }
        if (paths.size() > MaxEntries) return fail(error, QStringLiteral("插件包超过 512 项"));
    }
    if (rootManifest) return true;
    const auto wrapper = entries.first().path.section(QLatin1Char('/'), 0, 0);
    const auto prefix = wrapper + QLatin1Char('/');
    bool nestedManifest = false;
    for (auto &entry : entries) {
        if (entry.directory && entry.path == wrapper) { entry.path.clear(); continue; }
        if (!entry.path.startsWith(prefix)) return fail(error, QStringLiteral("插件包必须包含一个插件及其 manifest.json"));
        entry.path.remove(0, prefix.size());
        nestedManifest |= !entry.directory && entry.path == QStringLiteral("manifest.json");
    }
    return nestedManifest || fail(error, QStringLiteral("插件包缺少 manifest.json"));
}

bool extractEntry(QByteArrayView input, const Entry &entry, QIODevice *output, qsizetype &budget)
{
    auto crc = crc32(0, Z_NULL, 0);
    qsizetype size = 0;
    const auto consume = [&](const char *data, qsizetype count) {
        if (count > entry.size - size || count > budget || (output && output->write(data, count) != count))
            return false;
        crc = crc32(crc, reinterpret_cast<const Bytef *>(data), uInt(count));
        size += count;
        budget -= count;
        return true;
    };
    if (entry.method == Store) {
        constexpr qsizetype Block = 64 * 1024;
        for (qsizetype offset = 0; offset < input.size(); offset += Block)
            if (!consume(input.data() + offset, qMin(Block, input.size() - offset))) return false;
    } else {
        z_stream stream{};
        if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) return false;
        stream.next_in = reinterpret_cast<z_const Bytef *>(const_cast<char *>(input.data()));
        stream.avail_in = uInt(input.size());
        std::array<char, 64 * 1024> buffer;
        int result;
        do {
            stream.next_out = reinterpret_cast<Bytef *>(buffer.data());
            stream.avail_out = uInt(buffer.size());
            result = inflate(&stream, Z_NO_FLUSH);
            if (!consume(buffer.data(), qsizetype(buffer.size()) - stream.avail_out)) { result = Z_DATA_ERROR; break; }
        } while (result == Z_OK);
        const bool complete = result == Z_STREAM_END && stream.avail_in == 0;
        inflateEnd(&stream);
        if (!complete) return false;
    }
    return size == entry.size && crc == entry.crc;
}

bool writeEntry(QIODevice &output, const QString &source, Entry &entry, qsizetype &budget)
{
    entry.offset = quint32(output.pos());
    entry.flags = Utf8Names | (entry.directory ? 0 : Descriptor);
    entry.method = entry.directory ? Store : Deflate;
    QByteArray header;
    append(header, LocalSignature);
    append<quint16>(header, 20);
    append(header, entry.flags);
    append(header, entry.method);
    append<quint32>(header, 0x00210000); // 1980-01-01, the earliest DOS timestamp.
    header.append(12, '\0');
    append<quint16>(header, quint16(entry.name.size()));
    append<quint16>(header, 0);
    header += entry.name;
    if (output.write(header) != header.size()) return false;
    if (entry.directory) return true;

    QFile file(source);
    if (!file.open(QIODevice::ReadOnly)) return false;
    const auto start = output.pos();
    z_stream stream{};
    if (deflateInit2(&stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK)
        return false;
    std::array<char, 64 * 1024> input, compressed;
    auto crc = crc32(0, Z_NULL, 0);
    int result = Z_OK;
    while (result == Z_OK) {
        const auto count = file.read(input.data(), input.size());
        if (count < 0 || count > budget) { result = Z_ERRNO; break; }
        budget -= count;
        entry.size += quint32(count);
        crc = crc32(crc, reinterpret_cast<const Bytef *>(input.data()), uInt(count));
        stream.next_in = reinterpret_cast<Bytef *>(input.data());
        stream.avail_in = uInt(count);
        do {
            stream.next_out = reinterpret_cast<Bytef *>(compressed.data());
            stream.avail_out = uInt(compressed.size());
            result = deflate(&stream, count ? Z_NO_FLUSH : Z_FINISH);
            const auto produced = qint64(compressed.size()) - stream.avail_out;
            if (output.write(compressed.data(), produced) != produced) { result = Z_ERRNO; break; }
        } while (result == Z_OK && (stream.avail_in || !count));
    }
    deflateEnd(&stream);
    if (result != Z_STREAM_END) return false;
    entry.compressed = quint32(output.pos() - start);
    entry.crc = quint32(crc);
    QByteArray descriptor;
    append(descriptor, DescriptorSignature);
    append(descriptor, entry.crc);
    append(descriptor, entry.compressed);
    append(descriptor, entry.size);
    return output.write(descriptor) == descriptor.size();
}
}

bool hasSuffix(const QString &path)
{
    return path.endsWith(QStringLiteral(".ctxpkg"), Qt::CaseInsensitive);
}

bool validFileName(const QString &name)
{
    return !name.contains(QLatin1Char('/')) && validPath(name);
}

bool extract(const QString &path, const QString &emptyDirectory, QString *error)
{
    const QFileInfo info(path);
    QFile file(path);
    if (!hasSuffix(path) || !info.isFile() || info.isSymLink() || info.isJunction() || !file.open(QIODevice::ReadOnly))
        return fail(error, QStringLiteral("无法打开 .ctxpkg 插件包：%1").arg(path));
    if (file.size() > MaxArchive) return fail(error, QStringLiteral("插件包超过 32 MiB"));
    const auto bytes = file.read(MaxArchive + 1);
    if (bytes.size() > MaxArchive || file.error() != QFileDevice::NoError || !file.atEnd()) return invalidZip(error);
    QList<Entry> entries;
    if (!readEntries(bytes, entries, error) || !layout(entries, error)) return false;
    const QDir target(emptyDirectory);
    qsizetype budget = MaxContent;
    for (const auto &entry : std::as_const(entries)) {
        const auto destination = target.filePath(entry.path);
        QFile output(destination);
        if (entry.directory) {
            if (!entry.path.isEmpty() && !target.mkpath(entry.path))
                return fail(error, QStringLiteral("无法创建插件目录：%1").arg(entry.path));
        } else if (!target.mkpath(QFileInfo(destination).absolutePath()) ||
                   !output.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
            return fail(error, QStringLiteral("无法写入插件文件：%1").arg(entry.path));
        }
        if (!extractEntry(QByteArrayView(bytes).sliced(entry.data, entry.compressed), entry,
                          entry.directory ? nullptr : &output, budget) || (!entry.directory && !output.flush()))
            return fail(error, QStringLiteral("插件条目损坏、超过大小限制或写入失败：%1").arg(entry.path));
    }
    return true;
}

bool write(const QString &directory, QIODevice &output, QString *error)
{
    const QDir root(directory);
    QDirIterator files(directory, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System,
                       QDirIterator::Subdirectories);
    QList<Entry> entries;
    while (files.hasNext()) {
        const auto path = files.next();
        const auto info = files.fileInfo();
        Entry entry;
        entry.path = root.relativeFilePath(path);
        entry.directory = info.isDir();
        entry.name = entry.path.toUtf8() + (entry.directory ? QByteArray("/") : QByteArray());
        if (entries.size() >= MaxEntries || !validPath(entry.path) || info.isSymLink() || info.isJunction() ||
            (!entry.directory && !info.isFile()))
            return fail(error, QStringLiteral("无法打包插件条目：%1").arg(entry.path));
        entries.append(std::move(entry));
    }
    if (entries.isEmpty() || !QFileInfo(root.filePath(QStringLiteral("manifest.json"))).isFile())
        return fail(error, QStringLiteral("插件源目录缺少 manifest.json"));
    if (!layout(entries, error)) return false;
    std::sort(entries.begin(), entries.end(), [](const Entry &left, const Entry &right) { return left.path < right.path; });
    qsizetype budget = MaxContent;
    for (auto &entry : entries) {
        if (!writeEntry(output, root.filePath(entry.path), entry, budget))
            return fail(error, QStringLiteral("无法打包插件条目：%1").arg(entry.path));
    }

    const auto centralOffset = quint32(output.pos());
    QByteArray central;
    for (const auto &entry : std::as_const(entries)) {
        append(central, CentralSignature);
        append<quint16>(central, 20);
        append<quint16>(central, 20);
        append(central, entry.flags);
        append(central, entry.method);
        append<quint32>(central, 0x00210000);
        append(central, entry.crc);
        append(central, entry.compressed);
        append(central, entry.size);
        append<quint16>(central, quint16(entry.name.size()));
        central.append(8, '\0');
        append<quint32>(central, entry.directory ? 0x10 : 0);
        append(central, entry.offset);
        central += entry.name;
    }
    const auto centralSize = quint32(central.size());
    append(central, EndSignature);
    append<quint32>(central, 0);
    append<quint16>(central, quint16(entries.size()));
    append<quint16>(central, quint16(entries.size()));
    append(central, centralSize);
    append(central, centralOffset);
    append<quint16>(central, 0);
    if (output.pos() + central.size() > MaxArchive || output.write(central) != central.size())
        return fail(error, QStringLiteral("无法写入插件包中央目录"));
    return true;
}
}
