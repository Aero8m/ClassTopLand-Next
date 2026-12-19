#include "EdgeSpeechAuth.h"

#include <QDateTime>
#include <QNetworkRequest>
#include <QRandomGenerator>
#include <QTimeZone>
#include <QUrlQuery>

#include <array>
#include <cmath>
#include <cstdint>

using namespace Qt::StringLiterals;

namespace {

// Values verified against edge-tts 7.4.2. Microsoft changes this private
// contract independently of the application, so update them together.
constexpr char kTrustedClientToken[] = "6A5AA1D4EAFF4E9FB37E23D68491D6F4";
constexpr char kChromiumFullVersion[] = "143.0.3650.75";
constexpr char kChromiumMajorVersion[] = "143";

constexpr std::array<quint32, 8> kSha256Initial{
    0x6A09E667u, 0xBB67AE85u, 0x3C6EF372u, 0xA54FF53Au,
    0x510E527Fu, 0x9B05688Cu, 0x1F83D9ABu, 0x5BE0CD19u,
};
constexpr std::array<quint32, 8> kSha256State{
    0xFD9FBEA2u, 0x91243CE7u, 0xBE499094u, 0xCD2E1E0Au,
    0x6C006F49u, 0x04BD35ABu, 0xFEB0A7E4u, 0x03EFFBD2u,
};
constexpr std::array<quint32, 14> kSha256Schedule{
    0xEB24BF9Eu, 0x1558691Fu, 0xA0C09EE2u, 0x0CFA32BAu,
    0xA622EE8Cu, 0xD1DD9491u, 0xC0DD25A0u, 0xF9E70AB6u,
    0xF0C31573u, 0x7058CE4Eu, 0x7188E606u, 0x00E5AB33u,
    0xD258B060u, 0x72766564u,
};
constexpr std::array<quint32, 64> kSha256RoundConstants{
    0x428A2F98u, 0x71374491u, 0xB5C0FBCFu, 0xE9B5DBA5u,
    0x3956C25Bu, 0x59F111F1u, 0x923F82A4u, 0xAB1C5ED5u,
    0xD807AA98u, 0x12835B01u, 0x243185BEu, 0x550C7DC3u,
    0x72BE5D74u, 0x80DEB1FEu, 0x9BDC06A7u, 0xC19BF174u,
    0xE49B69C1u, 0xEFBE4786u, 0x0FC19DC6u, 0x240CA1CCu,
    0x2DE92C6Fu, 0x4A7484AAu, 0x5CB0A9DCu, 0x76F988DAu,
    0x983E5152u, 0xA831C66Du, 0xB00327C8u, 0xBF597FC7u,
    0xC6E00BF3u, 0xD5A79147u, 0x06CA6351u, 0x14292967u,
    0x27B70A85u, 0x2E1B2138u, 0x4D2C6DFCu, 0x53380D13u,
    0x650A7354u, 0x766A0ABBu, 0x81C2C92Eu, 0x92722C85u,
    0xA2BFE8A1u, 0xA81A664Bu, 0xC24B8B70u, 0xC76C51A3u,
    0xD192E819u, 0xD6990624u, 0xF40E3585u, 0x106AA070u,
    0x19A4C116u, 0x1E376C08u, 0x2748774Cu, 0x34B0BCB5u,
    0x391C0CB3u, 0x4ED8AA4Au, 0x5B9CCA4Fu, 0x682E6FF3u,
    0x748F82EEu, 0x78A5636Fu, 0x84C87814u, 0x8CC70208u,
    0x90BEFFFAu, 0xA4506CEBu, 0xBEF9A3F7u, 0xC67178F2u,
};
constexpr quint32 kSha256Adjustment = 0xC9DC06A7u;
constexpr quint32 kSha256Sigma0Adjustment = 0x059C0B80u;
constexpr quint32 kSha256Sigma1Adjustment = 0x000B92C0u;

constexpr std::array<std::array<quint32, 2>, 14> kCs64Coefficients{{
    {0xE82E91B1u, 0xB32700D0u}, {0x44DE24C6u, 0x88DFF51Du},
    {0x3BEB65BCu, 0x29514038u}, {0xC89C5933u, 0xB328CBDFu},
    {0x8D1EC211u, 0xD405B4D5u}, {0x314EF5D5u, 0x26E55F3Cu},
    {0xE92491B1u, 0x607801C6u}, {0xF0A5B9D5u, 0x82B2C1FBu},
    {0x06064CF3u, 0xFA51A3DAu}, {0xDA79FA60u, 0x207CC464u},
    {0xBED20560u, 0x3C3C74F3u}, {0x89F9C9F8u, 0xD2D14B61u},
    {0x35FA38C6u, 0xBB04A2C1u}, {0xCB49E3C6u, 0xC5626167u},
}};
constexpr quint32 kCs64Factor = 0x82893933u;
constexpr quint32 kCs64Adjustment0 = 0xF2F90B1Au;
constexpr quint32 kCs64Adjustment1 = 0x0B1A0000u;

constexpr quint64 kWinEpochSeconds = 11644473600ull;

quint32 rotateRight(quint32 value, int bits)
{
    return (value >> bits) | (value << (32 - bits));
}

quint32 rotate16(quint32 value)
{
    return (value << 16) | (value >> 16);
}

quint32 smallSigma0(quint32 value)
{
    return rotateRight(value, 7) ^ rotateRight(value, 18) ^ (value >> 3);
}

quint32 smallSigma1(quint32 value)
{
    return rotateRight(value, 17) ^ rotateRight(value, 19) ^ (value >> 10);
}

void expandSchedule(std::array<quint32, 64>& words, int first)
{
    for (int index = first; index < 64; ++index)
        words[index] = smallSigma1(words[index - 2]) + words[index - 7]
            + smallSigma0(words[index - 15]) + words[index - 16];
}

std::array<quint32, 8> rounds(const std::array<quint32, 8>& initial,
                              const std::array<quint32, 64>& words, int first)
{
    quint32 a = initial[0], b = initial[1], c = initial[2], d = initial[3];
    quint32 e = initial[4], f = initial[5], g = initial[6], h = initial[7];
    for (int index = first; index < 64; ++index) {
        const quint32 constant = (first == 14 && index == 14)
            ? kSha256Adjustment : kSha256RoundConstants[index];
        const quint32 choice = (e & f) ^ (~e & g);
        const quint32 majority = (a & b) ^ (a & c) ^ (b & c);
        const quint32 t1 = h + (rotateRight(e, 6) ^ rotateRight(e, 11) ^ rotateRight(e, 25))
            + choice + constant + words[index];
        const quint32 t2 = (rotateRight(a, 2) ^ rotateRight(a, 13) ^ rotateRight(a, 22))
            + majority;
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    return {a, b, c, d, e, f, g, h};
}

quint32 readBigEndian(const QByteArray& data, int offset, int count)
{
    quint32 value = 0;
    for (int index = 0; index < count; ++index)
        value = (value << 8) | quint8(data[offset + index]);
    return value;
}

quint32 readLittleEndian(const QByteArray& data, int offset)
{
    return quint32(quint8(data[offset]))
        | (quint32(quint8(data[offset + 1])) << 8)
        | (quint32(quint8(data[offset + 2])) << 16)
        | (quint32(quint8(data[offset + 3])) << 24);
}

std::array<quint32, 8> initialHashState(const QByteArray& prefix)
{
    std::array<quint32, 64> words{};
    words[14] = readBigEndian(prefix, 0, 3);
    words[15] = readBigEndian(prefix, 3, 4);
    for (int index = 16; index < 30; ++index) {
        quint32 value = kSha256Schedule[index - 16];
        quint32 sigma1 = smallSigma1(words[index - 2]);
        if (index == 16) sigma1 ^= kSha256Sigma1Adjustment;
        value += sigma1;
        if (index - 7 >= 14) value += words[index - 7];
        if (index - 15 >= 14) {
            quint32 sigma0 = smallSigma0(words[index - 15]);
            if (index == 29) sigma0 ^= kSha256Sigma0Adjustment;
            value += sigma0;
        }
        words[index] = value;
    }
    words[30] = smallSigma1(words[28]) + words[23] + smallSigma0(words[15])
        + words[14] + kSha256Adjustment - kSha256RoundConstants[14];
    expandSchedule(words, 31);
    const auto working = rounds(kSha256State, words, 14);
    std::array<quint32, 8> result{};
    for (int index = 0; index < 8; ++index)
        result[index] = kSha256Initial[index] + working[index];
    return result;
}

QByteArray sha256Digest(const QByteArray& data)
{
    const int length = 57 + data.size();
    QByteArray padded = data.mid(7);
    padded.append(char(0x80));
    padded.append(QByteArray((55 - length % 64 + 64) % 64, '\0'));
    const quint64 bitLength = quint64(length) * 8;
    for (int shift = 56; shift >= 0; shift -= 8)
        padded.append(char((bitLength >> shift) & 0xff));

    std::array<quint32, 8> state = initialHashState(data.left(7));
    for (int offset = 0; offset < padded.size(); offset += 64) {
        std::array<quint32, 64> words{};
        for (int index = 0; index < 16; ++index)
            words[index] = readBigEndian(padded, offset + index * 4, 4);
        expandSchedule(words, 16);
        const auto working = rounds(state, words, 0);
        for (int index = 0; index < 8; ++index)
            state[index] += working[index];
    }

    QByteArray digest;
    digest.reserve(32);
    for (quint32 word : state) {
        digest.append(char(word >> 24));
        digest.append(char(word >> 16));
        digest.append(char(word >> 8));
        digest.append(char(word));
    }
    return digest;
}

std::array<quint32, 2> cs64Digest(const QByteArray& data, const QByteArray& digest)
{
    quint32 keyA = readLittleEndian(digest, 0);
    const quint32 keyB = readLittleEndian(digest, 4);
    keyA |= 1;
    const quint32 keyBodd = keyB | 1;
    const std::array<quint32, 2> factors{
        keyA * kCs64Factor, keyBodd * kCs64Factor,
    };

    QList<quint32> terms;
    QList<quint32> offsets;
    for (int index = 0; index < int(kCs64Coefficients.size()); ++index) {
        terms.append(kCs64Coefficients[index][0] * factors[index % 2]);
        offsets.append(kCs64Coefficients[index][1]);
    }

    QByteArray wordsData(1, '\0');
    wordsData.append(data);
    while (wordsData.size() % 4)
        wordsData.append('\0');
    QList<quint32> words;
    for (int offset = 0; offset < wordsData.size(); offset += 4) {
        quint32 word = 0;
        for (int byte = 0; byte < 4; ++byte)
            word |= quint32(quint8(wordsData[offset + byte])) << (byte * 8);
        words.append(word);
    }
    if (words.size() % 2)
        words.append(0);

    for (int index = 0; index < words.size(); ++index) {
        const quint32 word = words[index];
        quint32 term = word * (index % 2 ? keyBodd : keyA);
        quint32 offset = rotate16(word) * (index % 2 ? 0xC31713DBu : 0xEF0569FBu);
        if (index == 0) {
            term += kCs64Adjustment0 * factors[0];
            offset += kCs64Adjustment1;
        }
        terms.append(term);
        offsets.append(offset);
    }

    quint32 swapAcc = 0, swapLast = 0, state = 0, acc = 0;
    for (int index = 0; index < terms.size(); index += 2) {
        const quint32 x = terms[index];
        const quint32 y = terms[index + 1];
        quint32 t = rotate16(offsets[index] + x);
        quint32 q = t * 0x76F50F34u;
        swapAcc += rotate16(q) * 0xC3EFEA97u + q;
        t = rotate16(offsets[index + 1] + y);
        q = t * 0x1881CE3Cu;
        swapLast = rotate16(q) * 0x35BD1EC9u + q;
        swapAcc += swapLast;

        state = state * keyA + x;
        state = rotate16(state) * 0xCF98B111u;
        state = rotate16(state) * 0x87085B9Fu;
        state = rotate16(state) * 0x12CEB96Du;
        state = rotate16(state) * 0x257E1D83u;
        acc += state;
        t = state * keyBodd + y;
        t = rotate16(t) * 0xA27416F5u;
        t = rotate16(t) * 0xD38396FFu;
        state = rotate16(rotate16(t) * 0x7C932B89u) * 0xBFA49F69u;
        acc += state;
    }
    return {swapLast ^ state, swapAcc ^ acc};
}

QByteArray littleEndian(quint32 value)
{
    QByteArray bytes;
    bytes.append(char(value));
    bytes.append(char(value >> 8));
    bytes.append(char(value >> 16));
    bytes.append(char(value >> 24));
    return bytes;
}

double& clockSkew()
{
    static double skew = 0;
    return skew;
}

}

namespace EdgeSpeechAuth {

QString secMsGecVersion()
{
    return u"2-"_s + QString::fromLatin1(kChromiumFullVersion);
}

QString secMsGec(double unixSeconds)
{
    double ticks = unixSeconds + kWinEpochSeconds;
    double remainder = std::fmod(ticks, 300.0);
    if (remainder < 0)
        remainder += 300.0;
    ticks = (ticks - remainder) * 10000000.0;
    const QByteArray value = QString::number(ticks, 'f', 0).toLatin1()
        + QByteArray(kTrustedClientToken);
    const QByteArray digest = sha256Digest(value);
    const auto cs64 = cs64Digest(value, digest);
    const QByteArray cs64Hex = (littleEndian(cs64[0]) + littleEndian(cs64[1])).toHex().toUpper();
    return QString::fromLatin1(cs64Hex + '-' + digest.toHex().toUpper());
}

QUrl webSocketUrl(const QString& connectionId, double unixSeconds)
{
    QUrl url(u"wss://speech.platform.bing.com/consumer/speech/synthesize/readaloud/edge/v1"_s);
    QUrlQuery query;
    query.addQueryItem(u"TrustedClientToken"_s, QString::fromLatin1(kTrustedClientToken));
    query.addQueryItem(u"ConnectionId"_s, connectionId);
    query.addQueryItem(u"Sec-MS-GEC"_s, secMsGec(unixSeconds));
    query.addQueryItem(u"Sec-MS-GEC-Version"_s, secMsGecVersion());
    url.setQuery(query);
    return url;
}

QByteArray newMuid()
{
    std::array<quint32, 4> words{};
    for (quint32& word : words)
        word = QRandomGenerator::system()->generate();
    return QByteArray(reinterpret_cast<const char*>(words.data()), sizeof(words)).toHex().toUpper();
}

void setWebSocketHeaders(QNetworkRequest& request, const QByteArray& muid)
{
    request.setHeader(QNetworkRequest::UserAgentHeader,
        u"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/"_s
            + QString::fromLatin1(kChromiumMajorVersion)
            + u".0.0.0 Safari/537.36 Edg/"_s
            + QString::fromLatin1(kChromiumMajorVersion) + u".0.0.0"_s);
    request.setRawHeader("Accept-Encoding", "gzip, deflate, br, zstd");
    request.setRawHeader("Accept-Language", "en-US,en;q=0.9");
    request.setRawHeader("Pragma", "no-cache");
    request.setRawHeader("Cache-Control", "no-cache");
    request.setRawHeader("Origin", "chrome-extension://jdiccldimpdaibmpdkjnbmckianbfold");
    request.setRawHeader("Cookie", "muid=" + muid + ';');
}

double unixTime()
{
    return QDateTime::currentMSecsSinceEpoch() / 1000.0 + clockSkew();
}

void adjustClock(double serverUnixTime)
{
    clockSkew() += serverUnixTime - unixTime();
}

void resetClock()
{
    clockSkew() = 0;
}

bool parseHttpDate(const QByteArray& date, double* unixSeconds)
{
    QDateTime parsed = QDateTime::fromString(QString::fromLatin1(date).trimmed(),
                                              u"ddd, dd MMM yyyy HH:mm:ss 'GMT'"_s);
    if (!parsed.isValid())
        return false;
    parsed.setTimeZone(QTimeZone::UTC);
    *unixSeconds = parsed.toMSecsSinceEpoch() / 1000.0;
    return true;
}

}
