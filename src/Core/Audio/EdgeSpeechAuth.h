#pragma once

#include <QByteArray>
#include <QString>
#include <QUrl>

class QNetworkRequest;

// Authentication material for Microsoft's Edge read-aloud WebSocket.
namespace EdgeSpeechAuth {

// The protocol is private and its version changes independently of the app.
// Keep all values tied to the verified client version in one place.
QString secMsGecVersion();
QString secMsGec(double unixSeconds);
QUrl webSocketUrl(const QString& connectionId, double unixSeconds);
QByteArray newMuid();
void setWebSocketHeaders(QNetworkRequest& request, const QByteArray& muid);

// The service token is time based. Adjustments live for this process only.
double unixTime();
void adjustClock(double serverUnixTime);
void resetClock();
bool parseHttpDate(const QByteArray& date, double* unixSeconds);

}
