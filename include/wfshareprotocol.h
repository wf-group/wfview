#ifndef WFSHAREPROTOCOL_H
#define WFSHAREPROTOCOL_H

#include <QByteArray>
#include <QCborMap>
#include <QString>
#include <QStringList>

#include "wfviewtypes.h"

// wfshare session messages: the Session channel of radioTransportFrame.
//
// Each message is one CBOR map with a "type" string. Forward compatibility
// rules: a receiver ignores message types and fields it does not know, and a
// sender uses an optional message or field only after the peer named the
// matching feature in its hello. Add fields freely; never change the meaning
// or type of an existing one.
namespace wfShareProtocol {

// Version of the session rules; independent of the frame version.
constexpr int protocolVersion = 2;

// Message types.
inline QString typeHello() { return QStringLiteral("hello"); }
// Client to station: which channel of a 2-channel radio to send, as the
// "channel" field: "left", "right" or "sum" (both, averaged; the default).
inline QString typeAudioMix() { return QStringLiteral("audioMix"); }

// Each side sends hello once the call is up; the station answers the
// client's hello with its own. Until then the station sends no rig data.
struct Hello {
    int protocol = protocolVersion;
    QString role;          // "client" or "station"
    QString software;      // e.g. "wfview v3.0"
    QString manufacturer;  // the radio's make: "Icom", "Kenwood" or "Yaesu"
    QString radio;         // station: the radio's model, if known
    // station: how it reaches its radio, "serial", "lan", "wifi" or "wan".
    // The client then sends the commands that suit that connection.
    QString radioLink;
    QStringList features;  // optional things this side understands
    int maxMessage = 0;    // largest reassembled message accepted, 0 = unknown
};

QByteArray encodeMessage(const QString &type, QCborMap fields = QCborMap());
// False if the payload is not a CBOR map with a "type" string.
bool decodeMessage(const QByteArray &payload, QString *type, QCborMap *fields);

QByteArray encodeHello(const Hello &hello);
// A hello's radioLink for a connection type (USB stands for any serial port).
QString radioLinkName(connectionType_t type);
// False if the name is empty or not one we know.
bool radioLinkFromName(const QString &name, connectionType_t *type);
QByteArray encodeAudioMix(const QString &channel);
// The "channel" of an audioMix message; empty if it is not one we know.
QString audioMixFromFields(const QCborMap &fields);
Hello helloFromFields(const QCborMap &fields);
// One line for logs: "wfserver v3.0 (station, Icom IC-9700), protocol 2, features: ...".
QString describeHello(const Hello &hello);

// Features this build supports, for its hello.
QStringList localFeatures();

}

#endif // WFSHAREPROTOCOL_H
