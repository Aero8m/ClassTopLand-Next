#include "PluginPackageChannel.h"
#include "../../Core/Plugins/PluginPackageArchive.h"
#include <QPointer>

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QLocalSocket>
#include <QStringDecoder>
#include <QThread>
#include <QTimer>
#include <utility>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {
constexpr qsizetype MaxRequest = 128 * 1024;
constexpr qsizetype MaxResponse = 128 * 1024;
constexpr int Timeout = 5000;

QString channelName(const QString &dataDirectory)
{
    const QDir directory(dataDirectory);
    auto path = directory.canonicalPath();
    if (path.isEmpty()) path = directory.absolutePath();
#ifdef Q_OS_WIN
    path = path.toCaseFolded();
#endif
    return QStringLiteral("ClassTopLandNext-ctxpkg-") +
        QString::fromLatin1(QCryptographicHash::hash(path.toUtf8(), QCryptographicHash::Sha256).toHex().left(32));
}

QString unavailable()
{
    return QStringLiteral("无法将插件包交给正在运行的 ClassTopLand Next，请稍后重试或从托盘打开插件中心。");
}
}

PluginPackageChannel::PluginPackageChannel(const QString &dataDirectory, Receive receive)
    : name_(channelName(dataDirectory))
{
    setSocketOptions(QLocalServer::UserAccessOption);
    connect(this, &QLocalServer::newConnection, this, [this, receive = std::move(receive)] {
        while (auto *socket = nextPendingConnection()) {
            socket->setReadBufferSize(MaxRequest + 1);
            connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            QTimer::singleShot(Timeout, socket, [socket] { socket->abort(); });
            const auto handle = [socket, receive] {
                if (!socket->canReadLine() && socket->bytesAvailable() <= MaxRequest) return;
                QObject::disconnect(socket, &QLocalSocket::readyRead, socket, nullptr);
                QPointer<QLocalSocket> guard(socket);
                const auto line = socket->readLine(MaxRequest + 1);
                QStringDecoder decoder(QStringDecoder::Utf8, QStringConverter::Flag::Stateless);
                const QString path = decoder.decode(QByteArrayView(line).chopped(line.endsWith('\n') ? 1 : 0));
                const auto error = !line.endsWith('\n') || decoder.hasError() || path.contains(QChar::Null) ||
                    !QDir::isAbsolutePath(path) || !Plugins::PackageArchive::hasSuffix(path)
                    ? QStringLiteral("无效的插件包路径") : receive(path);
                if (!guard) return;
                QByteArray response = "OK\n";
                if (!error.isEmpty()) {
                    response = "ERROR64 " + error.toUtf8().toBase64() + '\n';
                    if (response.size() > MaxResponse)
                        response = "ERROR " + QStringLiteral("插件安装错误信息过长，请查看日志").toUtf8() + '\n';
                }
                socket->write(response);
                socket->disconnectFromServer();
            };
            connect(socket, &QLocalSocket::readyRead, socket, handle);
            handle();
        }
    });
}

bool PluginPackageChannel::start()
{
#ifndef Q_OS_WIN
    // The caller holds the data-directory lock, so a leftover socket is stale.
    QLocalServer::removeServer(name_);
#endif
    return listen(name_);
}

QString PluginPackageChannel::forward(const QString &dataDirectory, const QString &path)
{
    const auto request = path.toUtf8() + '\n';
    if (request.size() > MaxRequest || path.contains(QLatin1Char('\n'))) return QStringLiteral("插件包路径无效或过长");
    const auto name = channelName(dataDirectory);
    QElapsedTimer timer;
    timer.start();
    QLocalSocket socket;
    socket.setReadBufferSize(MaxResponse + 1);
    while (timer.elapsed() < Timeout) {
        socket.connectToServer(name);
        if (socket.state() == QLocalSocket::ConnectedState || socket.waitForConnected(150)) break;
        socket.abort();
        QThread::msleep(75);
    }
    if (socket.state() != QLocalSocket::ConnectedState) return unavailable();
#ifdef Q_OS_WIN
    ULONG pid = 0;
    if (GetNamedPipeServerProcessId(reinterpret_cast<HANDLE>(socket.socketDescriptor()), &pid))
        AllowSetForegroundWindow(pid);
#endif
    if (socket.write(request) != request.size()) return unavailable();
    while (!socket.canReadLine() && timer.elapsed() < Timeout && socket.bytesAvailable() < MaxResponse) {
        const auto remaining = qMax(0, Timeout - int(timer.elapsed()));
        if (!socket.waitForReadyRead(remaining)) break;
    }
    if (!socket.canReadLine()) return unavailable();
    const auto response = socket.readLine(MaxResponse + 1);
    if (response.startsWith("ERROR64 ") && response.endsWith('\n')) {
        const auto decoded = QByteArray::fromBase64(response.mid(8).chopped(1), QByteArray::AbortOnBase64DecodingErrors);
        return decoded.isEmpty() ? unavailable() : QString::fromUtf8(decoded);
    }
    if (response == "OK\n") return {};
    if (response.startsWith("ERROR ") && response.endsWith('\n'))
        return QString::fromUtf8(QByteArrayView(response).sliced(6, response.size() - 7));
    return unavailable();
}
