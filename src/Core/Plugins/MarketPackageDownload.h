#pragma once

#include <QCryptographicHash>
#include <QDir>
#include <QTemporaryFile>
#include <memory>

namespace Plugins {
inline constexpr qint64 maxMarketPackage = 32 * 1024 * 1024;

struct MarketPackageDownload
{
    explicit MarketPackageDownload(qint64 size)
        : file(std::make_shared<QTemporaryFile>(QDir::temp().filePath(QStringLiteral("ctx-market-XXXXXX.ctxpkg")))),
          expectedSize(size) {}

    std::shared_ptr<QTemporaryFile> file;
    QCryptographicHash hash{QCryptographicHash::Sha256};
    qint64 expectedSize;
    qint64 received = 0;
    bool failed = false;

    bool write(QByteArrayView bytes)
    {
        if (bytes.size() > expectedSize - received || file->write(bytes.data(), bytes.size()) != bytes.size()) {
            failed = true;
            return false;
        }
        hash.addData(bytes);
        received += bytes.size();
        return true;
    }

    bool reset()
    {
        if (!file->seek(0) || !file->resize(0)) {
            failed = true;
            return false;
        }
        hash.reset();
        received = 0;
        failed = false;
        return true;
    }

    bool verify(const QByteArray& sha256)
    {
        return !failed && received == expectedSize && hash.result().toHex() == sha256 && file->flush();
    }
};
}
