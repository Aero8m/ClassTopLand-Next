#include "CurlTransfer.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QNetworkProxy>
#include <QNetworkProxyFactory>
#include <QRegularExpression>
#ifndef QT_NO_SSL
#include <QSslCertificate>
#include <QSslConfiguration>
#endif
#include <utility>

namespace {
Q_LOGGING_CATEGORY(lcCurl, "ctx.curl")

constexpr size_t MaxRedirectBodyBytes = 64 * 1024;

struct CurlRuntime {
    bool initialized = curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK;
    ~CurlRuntime() { if (initialized) curl_global_cleanup(); }
};

QString sanitizeUrl(const QUrl& url)
{
    return url.toString(QUrl::RemoveUserInfo | QUrl::RemoveQuery | QUrl::RemoveFragment);
}

QString formatCurlError(CURLcode code, const char* errorBuffer)
{
    const QString detail = errorBuffer ? QString::fromUtf8(errorBuffer).trimmed() : QString();
    if (!detail.isEmpty()) return detail;
    return code != CURLE_OK ? QString::fromUtf8(curl_easy_strerror(code)) : QString();
}

#ifdef Q_OS_LINUX
bool isReadableFile(const QString& path)
{
    if (path.isEmpty()) return false;
    const QFileInfo info(path);
    return info.exists() && info.isFile() && info.isReadable();
}

bool isReadableHashedCaDir(const QString& path)
{
    if (path.isEmpty()) return false;
    const QFileInfo info(path);
    if (!info.exists() || !info.isDir() || !info.isReadable()) return false;
    static const QRegularExpression hashedCert(QStringLiteral("^[0-9a-fA-F]{8}\\.[0-9]+$"));
    const auto entries = QDir(path).entryList(QDir::Files | QDir::NoDotAndDotDot);
    for (const auto& entry : entries) {
        if (hashedCert.match(entry).hasMatch()) return true;
    }
    return false;
}

CURLcode configureCaCertificates(CURL* easy)
{
    const auto applyCaFile = [easy](const QString& path, const char* source) -> CURLcode {
        const QByteArray encoded = QFile::encodeName(path);
        CURLcode rc = curl_easy_setopt(easy, CURLOPT_CAINFO, encoded.constData());
        if (rc == CURLE_OK) rc = curl_easy_setopt(easy, CURLOPT_PROXY_CAINFO, encoded.constData());
        if (rc == CURLE_OK)
            qCDebug(lcCurl) << "Using CA bundle from" << source << path;
        else
            qCWarning(lcCurl) << "Failed to set CA bundle" << path << curl_easy_strerror(rc);
        return rc;
    };

    const QString envFile = qEnvironmentVariable("SSL_CERT_FILE");
    if (isReadableFile(envFile)) return applyCaFile(envFile, "SSL_CERT_FILE");

    static const char* const kCaBundles[] = {
        "/etc/ssl/certs/ca-certificates.crt",
        "/etc/pki/tls/certs/ca-bundle.crt",
        "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem",
        "/etc/ssl/ca-bundle.pem",
        "/etc/ssl/cert.pem",
    };
    for (const char* candidate : kCaBundles) {
        const QString path = QString::fromLatin1(candidate);
        if (isReadableFile(path)) return applyCaFile(path, "system bundle");
    }

    const auto applyCaDir = [easy](const QString& path, const char* source) -> CURLcode {
        const QByteArray encoded = QFile::encodeName(path);
        CURLcode rc = curl_easy_setopt(easy, CURLOPT_CAPATH, encoded.constData());
        if (rc == CURLE_OK) rc = curl_easy_setopt(easy, CURLOPT_PROXY_CAPATH, encoded.constData());
        if (rc == CURLE_OK)
            qCDebug(lcCurl) << "Using CA path from" << source << path;
        else
            qCWarning(lcCurl) << "Failed to set CA path" << path << curl_easy_strerror(rc);
        return rc;
    };

    const QString envDir = qEnvironmentVariable("SSL_CERT_DIR");
    if (isReadableHashedCaDir(envDir)) return applyCaDir(envDir, "SSL_CERT_DIR");
    const QString defaultDir = QStringLiteral("/etc/ssl/certs");
    if (isReadableHashedCaDir(defaultDir)) return applyCaDir(defaultDir, "system dir");

#ifndef QT_NO_SSL
    QByteArray pem;
    const auto certs = QSslConfiguration::systemCaCertificates();
    for (const auto& cert : certs) {
        pem.append(cert.toPem());
    }
    if (!pem.isEmpty()) {
        curl_blob blob{};
        blob.data = pem.data();
        blob.len = size_t(pem.size());
        blob.flags = CURL_BLOB_COPY;
        CURLcode rc = curl_easy_setopt(easy, CURLOPT_CAINFO_BLOB, &blob);
        if (rc == CURLE_OK) rc = curl_easy_setopt(easy, CURLOPT_PROXY_CAINFO_BLOB, &blob);
        if (rc == CURLE_OK)
            qCDebug(lcCurl) << "Using CA bundle from QSslConfiguration::systemCaCertificates()";
        else
            qCWarning(lcCurl) << "Failed to set CAINFO_BLOB:" << curl_easy_strerror(rc);
        return rc;
    }
#endif

    qCWarning(lcCurl) << "No readable system CA certificate bundle or directory found on Linux";
    return CURLE_OK;
}
#endif

CURLcode configureProxy(CURL* easy, const QUrl& url)
{
    const auto proxies = QNetworkProxyFactory::proxyForQuery(QNetworkProxyQuery(url));
    for (const auto& proxy : proxies) {
        const auto type = proxy.type();
        if (type == QNetworkProxy::NoProxy) break;
        if (type != QNetworkProxy::HttpProxy && type != QNetworkProxy::HttpCachingProxy
            && type != QNetworkProxy::Socks5Proxy) continue;
        const long mode = type == QNetworkProxy::Socks5Proxy ? CURLPROXY_SOCKS5_HOSTNAME : CURLPROXY_HTTP;
        const auto host = proxy.hostName().trimmed().toUtf8();
        const int port = proxy.port();
        if (host.isEmpty() || port <= 0) {
            qCDebug(lcCurl) << "Skipping invalid proxy entry for" << sanitizeUrl(url);
            continue;
        }
        const auto user = proxy.user().toUtf8();
        const auto password = proxy.password().toUtf8();
        CURLcode rc = curl_easy_setopt(easy, CURLOPT_PROXY, host.constData());
        if (rc == CURLE_OK) rc = curl_easy_setopt(easy, CURLOPT_PROXYPORT, long(port));
        if (rc == CURLE_OK) rc = curl_easy_setopt(easy, CURLOPT_PROXYTYPE, mode);
        if (rc == CURLE_OK && !user.isEmpty()) rc = curl_easy_setopt(easy, CURLOPT_PROXYUSERNAME, user.constData());
        if (rc == CURLE_OK && !password.isEmpty()) rc = curl_easy_setopt(easy, CURLOPT_PROXYPASSWORD, password.constData());
        if (rc != CURLE_OK) {
            qCWarning(lcCurl) << "Failed to configure proxy for" << sanitizeUrl(url) << curl_easy_strerror(rc);
            return rc;
        }
        break;
    }
    return CURLE_OK;
}
}

CurlTransfer::CurlTransfer()
{
    static const CurlRuntime runtime;
    // A synchronous resolver can block the UI even on curl's multi interface.
    if (!runtime.initialized) {
        qCWarning(lcCurl) << "curl_global_init failed";
    } else if (!(curl_version_info(CURLVERSION_NOW)->features & CURL_VERSION_ASYNCHDNS)) {
        qCWarning(lcCurl) << "libcurl was built without CURL_VERSION_ASYNCHDNS";
    } else {
        multi_ = curl_multi_init();
        easy_ = curl_easy_init();
        if (!multi_ || !easy_) qCWarning(lcCurl) << "Failed to initialize libcurl handles";
    }
    pollTimer_.setInterval(25);
    QObject::connect(&pollTimer_, &QTimer::timeout, &pollTimer_, [this] { poll(); });
}

CurlTransfer::~CurlTransfer()
{
    cancel();
    if (easy_) curl_easy_cleanup(easy_);
    if (multi_) curl_multi_cleanup(multi_);
}

bool CurlTransfer::start(const QUrl& url, const QByteArray& range, bool reconnect, int idleTimeoutMs,
                         Body body, Completion completion)
{
    if (!easy_ || !multi_ || completion_) {
        qCWarning(lcCurl) << "Cannot start transfer for" << sanitizeUrl(url)
                          << "easy=" << bool(easy_) << "multi=" << bool(multi_) << "busy=" << bool(completion_);
        return false;
    }
    curl_easy_reset(easy_);
    errorBuffer_[0] = '\0';
    sanitizedUrl_ = sanitizeUrl(url);
    const auto address = url.toEncoded();
    const auto setOpt = [this](const char* name, CURLoption option, auto value) {
        const CURLcode rc = curl_easy_setopt(easy_, option, value);
        if (rc != CURLE_OK)
            qCWarning(lcCurl) << "curl_easy_setopt failed:" << name << curl_easy_strerror(rc) << "for" << sanitizedUrl_;
        return rc == CURLE_OK;
    };
    const bool configured =
        setOpt("CURLOPT_ERRORBUFFER", CURLOPT_ERRORBUFFER, errorBuffer_)
        && setOpt("CURLOPT_URL", CURLOPT_URL, address.constData())
        && setOpt("CURLOPT_PROTOCOLS_STR", CURLOPT_PROTOCOLS_STR, "http,https")
        && (range.isEmpty() || setOpt("CURLOPT_RANGE", CURLOPT_RANGE, range.constData()))
        && setOpt("CURLOPT_USERAGENT", CURLOPT_USERAGENT, "ClassTopLand-Next-Updater/1")
        && setOpt("CURLOPT_HTTP_VERSION", CURLOPT_HTTP_VERSION, long(CURL_HTTP_VERSION_1_1))
        && setOpt("CURLOPT_ACCEPT_ENCODING", CURLOPT_ACCEPT_ENCODING, "identity")
        && setOpt("CURLOPT_CONNECTTIMEOUT_MS", CURLOPT_CONNECTTIMEOUT_MS, 15000L)
        && setOpt("CURLOPT_NOSIGNAL", CURLOPT_NOSIGNAL, 1L)
        && setOpt("CURLOPT_FRESH_CONNECT", CURLOPT_FRESH_CONNECT, reconnect ? 1L : 0L)
        && setOpt("CURLOPT_SUPPRESS_CONNECT_HEADERS", CURLOPT_SUPPRESS_CONNECT_HEADERS, 1L)
        && setOpt("CURLOPT_HEADERFUNCTION", CURLOPT_HEADERFUNCTION, &CurlTransfer::header)
        && setOpt("CURLOPT_HEADERDATA", CURLOPT_HEADERDATA, this)
        && setOpt("CURLOPT_WRITEFUNCTION", CURLOPT_WRITEFUNCTION, &CurlTransfer::receive)
        && setOpt("CURLOPT_WRITEDATA", CURLOPT_WRITEDATA, this)
#ifdef Q_OS_LINUX
        && configureCaCertificates(easy_) == CURLE_OK
#endif
        && configureProxy(easy_, url) == CURLE_OK;
    if (!configured) return false;
    const CURLMcode mc = curl_multi_add_handle(multi_, easy_);
    if (mc != CURLM_OK) {
        qCWarning(lcCurl) << "curl_multi_add_handle failed:" << curl_multi_strerror(mc) << "for" << sanitizedUrl_;
        return false;
    }

    status_ = 0;
    redirectBodyBytes_ = 0;
    contentRange_.clear();
    body_ = std::move(body);
    completion_ = std::move(completion);
    idleTimeoutMs_ = idleTimeoutMs;
    idle_.start();
    pollTimer_.start();
    return true;
}

void CurlTransfer::cancel()
{
    pollTimer_.stop();
    if (completion_) curl_multi_remove_handle(multi_, easy_);
    body_ = {};
    completion_ = {};
}

size_t CurlTransfer::header(char* data, size_t size, size_t count, void* context)
{
    auto& transfer = *static_cast<CurlTransfer*>(context);
    const size_t length = size * count;
    const QByteArrayView line(data, qsizetype(length));
    if (line.startsWith("HTTP/")) {
        const auto space = line.indexOf(' ');
        transfer.status_ = space >= 0 ? line.sliced(space + 1).first(qMin(qsizetype(3), line.size() - space - 1)).toInt() : 0;
        transfer.redirectBodyBytes_ = 0;
        transfer.contentRange_.clear();
    } else if (line.size() >= 14 && line.first(14).compare("Content-Range:", Qt::CaseInsensitive) == 0) {
        transfer.contentRange_ = line.sliced(14).trimmed().toByteArray();
    }
    return length;
}

size_t CurlTransfer::receive(char* data, size_t size, size_t count, void* context)
{
    auto& transfer = *static_cast<CurlTransfer*>(context);
    const size_t length = size * count;
    if (!length) return 0;
    if (transfer.status_ >= 300 && transfer.status_ < 400) {
        if (length > MaxRedirectBodyBytes - transfer.redirectBodyBytes_) return 0;
        transfer.redirectBodyBytes_ += length;
        return length;
    }
    if (transfer.status_ != 200 && transfer.status_ != 206) return 0;
    if (!transfer.body_(int(transfer.status_), transfer.contentRange_, QByteArrayView(data, qsizetype(length))))
        return 0;
    transfer.idle_.restart();
    return length;
}

void CurlTransfer::poll()
{
    int running = 0;
    if (curl_multi_perform(multi_, &running) != CURLM_OK || !running) {
        finish();
    } else if (idle_.elapsed() >= idleTimeoutMs_) {
        finish(true);
    }
}

void CurlTransfer::finish(bool stalled)
{
    Result result;
    result.stalled = stalled;
    int messagesRemaining = 0;
    const auto* message = curl_multi_info_read(multi_, &messagesRemaining);
    if (message && message->msg == CURLMSG_DONE) result.code = message->data.result;
    long status = 0;
    curl_easy_getinfo(easy_, CURLINFO_RESPONSE_CODE, &status);
    result.status = int(status);
    char* redirect = nullptr;
    if (curl_easy_getinfo(easy_, CURLINFO_REDIRECT_URL, &redirect) == CURLE_OK && redirect)
        result.redirect = QUrl::fromEncoded(redirect, QUrl::StrictMode);
    result.error = formatCurlError(result.code, errorBuffer_);
    const bool okStatus = result.status == 200 || result.status == 206
                          || (result.status >= 300 && result.status < 400);
    if (result.stalled || result.code != CURLE_OK || !okStatus) {
        qCWarning(lcCurl) << "Transfer failed:" << sanitizedUrl_
                          << "stalled=" << result.stalled
                          << "status=" << result.status
                          << "code=" << int(result.code)
                          << curl_easy_strerror(result.code)
                          << result.error;
    }
    // Remove the completed easy handle before the callback may start another range.
    curl_multi_remove_handle(multi_, easy_);
    pollTimer_.stop();
    body_ = {};
    auto completion = std::exchange(completion_, {});
    completion(result);
}
