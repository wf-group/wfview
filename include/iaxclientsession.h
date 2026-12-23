#ifndef IAXCLIENTSESSION_H
#define IAXCLIENTSESSION_H

#include <QByteArray>
#include <QDateTime>
#include <QElapsedTimer>
#include <QHostAddress>
#include <QList>
#include <QVariantMap>
#include <QMap>
#include <QObject>
#include <QTimer>
#include <QUdpSocket>
#include <functional>

struct IaxStats {
    quint32 fullFramesTx = 0;
    quint32 fullFramesRx = 0;
    quint32 miniFramesTx = 0;
    quint32 miniFramesRx = 0;
    quint32 textFramesTx = 0;
    quint32 textFramesRx = 0;
    quint32 retries = 0;
    quint32 acksRx = 0;
    quint32 invalidIaxFrames = 0;
    quint32 oSeqnoGaps = 0;       // frames that arrived ahead of a missing one
    quint32 duplicateFramesRx = 0; // frames already received (peer retransmits)
    quint32 vnaksTx = 0;
    quint32 vnaksRx = 0;
    quint32 voiceFramesTx = 0;
    quint32 voiceFramesRx = 0;
    quint32 voiceGapsRx = 0;    // 20 ms frames missing between received voice frames
    quint32 voiceLateRx = 0;    // voice frames dropped for arriving after a later one
    quint32 voiceTxResyncs = 0; // times sent voice timestamps rejoined the clock
    quint64 voiceFormat = 0;    // negotiated IAX format bit, 0 before a call is accepted
    quint32 pendingFullFrames = 0;
    quint32 lagMs = 0;
};
Q_DECLARE_METATYPE(IaxStats)

namespace iax {

constexpr quint16 defaultPort = 4569;

enum class FrameKind { Full, Mini };
enum class FrameType : quint8 { Dtmf = 1, Voice = 2, Video = 3, Control = 4, Null = 5, Iax = 6, Text = 7 };
enum class IaxSubclass : quint8 {
    New = 1,
    Ping = 2,
    Pong = 3,
    Ack = 4,
    Hangup = 5,
    Reject = 6,
    Accept = 7,
    AuthReq = 8,
    AuthRep = 9,
    Inval = 10,
    LagRq = 11,
    LagRp = 12,
    RegReq = 13,
    RegAuth = 14,
    RegAck = 15,
    RegRej = 16,
    Vnak = 18,
    Poke = 30,
    CallToken = 40
};

enum class InformationElement : quint8 {
    CalledNumber = 1,
    CallingNumber = 2,
    CallingName = 4,
    Username = 6,
    Capability = 8,
    Format = 9,
    Version = 11,
    AuthMethods = 14,
    Challenge = 15,
    Md5Result = 16,
    Refresh = 19,
    Cause = 22,
    CauseCode = 42,
    CallToken = 54,
    Capability2 = 55,   // 64-bit formats: version byte, then 8 bytes
    Format2 = 56
};

// IAX2 media format bits, as Asterisk numbers them (format_compatibility.h).
constexpr quint64 FormatUlaw = 1ULL << 2;
constexpr quint64 FormatSlin = 1ULL << 6;     // 16-bit PCM 8 kHz, big-endian on the wire
constexpr quint64 FormatSlin16 = 1ULL << 15;
constexpr quint64 FormatOpus = 1ULL << 34;


enum AuthMethod : quint16 {
    AuthPlaintext = 0x0001,
    AuthMd5 = 0x0002,
    AuthRsa = 0x0004
};

struct Frame {
    FrameKind kind = FrameKind::Full;
    quint16 sourceCall = 0;
    quint16 destCall = 0;
    quint32 timestamp = 0;
    quint8 outgoingSeq = 0;
    quint8 incomingSeq = 0;
    FrameType type = FrameType::Null;
    quint8 subclass = 0;
    QByteArray payload;
};

QByteArray encodeFullFrame(const Frame &frame);
QByteArray encodeMiniFrame(quint16 sourceCall, quint16 timestamp, const QByteArray &payload);
bool decodeFrame(const QByteArray &packet, Frame *frame);
QByteArray encodeInformationElement(InformationElement element, const QByteArray &value);
QByteArray encodeInformationElementString(InformationElement element, const QString &value);
QByteArray encodeInformationElementUShort(InformationElement element, quint16 value);
QByteArray encodeInformationElementUInt(InformationElement element, quint32 value);
QMap<InformationElement, QByteArray> decodeInformationElements(const QByteArray &payload);
QString informationElementString(const QMap<InformationElement, QByteArray> &elements, InformationElement element);
quint16 informationElementUShort(const QMap<InformationElement, QByteArray> &elements, InformationElement element);

// 64-bit format IEs (FORMAT2, CAPABILITY2) carry a version byte (0) first.
QByteArray encodeInformationElementFormat64(InformationElement element, quint64 value);
// Reads the 64-bit IE if present, else the 32-bit one, else 0.
quint64 informationElementFormat(const QMap<InformationElement, QByteArray> &elements,
                                 InformationElement element64, InformationElement element32);

// Voice frame subclass: formats below 0x80 as-is, larger ones as 0x80 | bit.
quint8 compressVoiceSubclass(quint64 format);
quint64 uncompressVoiceSubclass(quint8 subclass);

// The answering side's choice: keep the caller's preferred format when we
// support it (no transcoding in the PBX), else our best common one.
// Returns 0 when nothing is common.
quint64 chooseVoiceFormat(quint64 offeredFormat, quint64 offeredCapability,
                          const QList<quint64> &preference);
QString voiceFormatName(quint64 format);
// wfview audio codec byte and sample rate for an IAX format.
bool voiceFormatToAudioCodec(quint64 format, quint8 *codec, quint32 *sampleRate);
// Milliseconds of audio in one payload of the given format (Opus: 20).
quint32 voicePayloadDurationMs(quint64 format, int payloadBytes);
// Converts between wfview's sample order and the wire's: 8 kHz slin is
// big-endian in IAX, the others pass unchanged. The same swap works both ways.
QByteArray voicePayloadWireOrder(quint64 format, const QByteArray &payload);

// The formats wfview supports, best first.
QList<quint64> defaultVoicePreference();
// Setting text: format keys ("opus", "slin16", "slin", "ulaw") separated by
// commas, best first. Unknown keys are ignored; an empty result means the
// default.
QString voiceFormatKey(quint64 format);
QList<quint64> parseVoiceFormatList(const QString &text);
QString voiceFormatListToString(const QList<quint64> &formats);

// Call statistics as a map (for diagnostics, and to pass between threads).
QVariantMap statsToVariantMap(const IaxStats &stats);

}

class IaxClientSession : public QObject
{
    Q_OBJECT

public:
    explicit IaxClientSession(QObject *parent = nullptr);

    bool isActive() const;
    void listenForDirectCalls(quint16 port, std::function<QStringList(const QString&)> passwordLookup);

public slots:
    void connectToServer(const QString &host, quint16 port, const QString &username,
                         const QString &password, const QString &calledNumber);
    void registerWithServer(const QString &host, quint16 port, const QString &username,
                            const QString &password, quint16 refreshSeconds = 60);
    void disconnectFromServer();
    // Every IAX full frame must be delivered in order, so payloads are always
    // kept for retransmission; reliable is ignored. Audio goes in sendVoice().
    void sendPayload(const QByteArray &payload, bool reliable = false);
    // One block of audio in the negotiated format: a full voice frame when
    // needed (first frame, format change, 16-bit timestamp wrap), otherwise a
    // mini frame. Dropped before a call has a format.
    void sendVoice(const QByteArray &payload, quint32 durationMs = 20);

public:
    quint64 voiceFormat() const;
    // Formats offered or accepted, best first. Default: defaultVoicePreference().
    // An empty list means the default.
    void setVoiceFormatPreference(const QList<quint64> &preference);

signals:
    void connectedChanged(bool connected);
    void registrationChanged(bool registered);
    void payloadReceived(QByteArray payload);
    // The call's audio format, once agreed (0 when the call ends).
    void voiceFormatChanged(quint64 format);
    void voiceReceived(QByteArray payload, quint64 format, quint32 timestamp);
    void errorOccurred(QString message);
    void debugMessage(QString message);
    void statsChanged(IaxStats stats);

private slots:
    void readPendingDatagrams();
    void retransmitDueFrames();
    void sendLagRequest();
    void refreshRegistration();
    void emitStats();

private:
    void sendFullFrame(iax::Frame frame, bool trackForRetransmit);
    void sendAck(const iax::Frame &frame, quint16 sourceCallOverride = 0);
    void sendRegistrationAck(const iax::Frame &frame);
    void sendPokeReply(const iax::Frame &request);
    void sendMaintenanceReply(const iax::Frame &request, iax::IaxSubclass subclass,
                              quint16 sourceCallOverride = 0);
    void sendRegistrationMaintenanceReply(const iax::Frame &request, iax::IaxSubclass subclass);
    QByteArray encodeApplicationPayload(const QByteArray &payload) const;
    bool decodeApplicationPayload(const QByteArray &payload, QByteArray *decoded) const;
    void sendNew();
    void sendAuthReply(const iax::Frame &request);
    void sendRegisterRequest(const iax::Frame *authRequest = nullptr);
    void acceptIncomingCall(const iax::Frame &request);
    void acceptAuthenticatedDirectCall(const iax::Frame &request);
    void sendDirectAuthRequest(const iax::Frame &request);
    // Whether a packet belongs to this session. Packets that do not are
    // answered here if need be, and never affect a call in progress.
    bool isOurFrame(const iax::Frame &frame, const QHostAddress &sender, quint16 senderPort);
    bool isStationBusy() const;
    void handleDirectNew(const iax::Frame &request, const QHostAddress &sender, quint16 senderPort);
    void answerUnknownCall(const iax::Frame &frame, const QHostAddress &address, quint16 port);
    void noteIgnoredPacket(const QHostAddress &sender, quint16 senderPort);
    void sendStatelessReply(const iax::Frame &request, iax::IaxSubclass subclass, const QByteArray &payload,
                            const QHostAddress &address, quint16 port);
    void sendReject(const iax::Frame &request, const QString &cause, quint8 causeCode,
                    const QHostAddress &address, quint16 port);
    void rejectBusy(const iax::Frame &request, const QHostAddress &address, quint16 port);
    void endDeadCall();
    void dropPendingFrames(quint16 callNumber);
    QByteArray acceptInformationElements() const;
    void setVoiceFormat(quint64 format);
    void resetVoiceState();
    void handleVoiceFrame(const QByteArray &payload, quint64 format, quint32 fullTimestamp);
    QByteArray callInformationElements() const;
    QString rejectReason(const iax::Frame &frame) const;
    quint16 nextSourceCall();
    quint32 timestamp() const;
    void resetStats();
    void markConnectedCall();
    void clearActiveCallState();
    bool isCallFrame(const iax::Frame &frame) const;
    int acknowledgePendingFrames(quint16 sourceCall, quint8 incomingSeq);
    void retransmitFrom(quint16 sourceCall, quint8 fromSeq);
    void sendVnak(const iax::Frame &frame, quint16 sourceCallValue);
    quint32 pendingFrameKey(quint16 sourceCall, quint8 outgoingSeq) const;

    struct PendingFrame {
        QByteArray packet;
        QDateTime lastSent;
        int retries = 0;
    };

    enum class SessionPurpose {
        None,
        OutboundCall,
        Registration,
        DirectServer
    };

    QUdpSocket socket;
    QTimer retransmitTimer;
    QTimer lagTimer;
    QTimer registrationTimer;
    QTimer statsTimer;
    QHostAddress remoteAddress;
    quint16 remotePort = iax::defaultPort;
    QString username;
    QString password;
    QString calledNumber;
    QByteArray callToken;
    QByteArray directChallenge;
    QStringList directPasswords;
    std::function<QStringList(const QString&)> directPasswordLookup;
    quint16 registrationRefreshSeconds = 60;
    quint16 sourceCall = 0;
    quint16 registrationSourceCall = 0;
    quint16 registrationDestCall = 0;
    quint8 registrationOutgoingSeq = 0;
    quint8 registrationIncomingSeq = 0;
    quint16 qualifySourceCall = 0;
    quint16 qualifyDestCall = 0;
    quint8 qualifyOutgoingSeq = 0;
    quint8 qualifyIncomingSeq = 0;
    quint16 activeCallSourceCall = 0;
    quint16 destCall = 0;
    quint8 outgoingSeq = 0;
    quint8 incomingSeq = 0;
    QDateTime startedAt;
    QMap<quint32, PendingFrame> pendingFrames;
    IaxStats stats;
    quint8 expectedIncomingSeq = 0;
    bool haveExpectedIncomingSeq = false;
    // VNAK rate limits: the peer VNAKs every frame that arrives after a lost
    // one, and answering each in full floods the link with duplicates.
    quint32 statsTicks = 0;
    QList<quint64> voicePreference = iax::defaultVoicePreference();
    quint64 currentVoiceFormat = 0;
    quint64 directOfferedFormat = 0;      // from a direct caller's NEW
    quint64 directOfferedCapability = 0;
    QElapsedTimer loginClock;             // since a direct caller's NEW
    QElapsedTimer ignoredClock;           // paces the log about other senders
    bool voiceTxStarted = false;
    quint32 lastVoiceTxTs = 0;
    quint32 lastFullVoiceTxTs = 0;
    quint32 lastVoiceTxDuration = 20;
    QElapsedTimer voiceTxClock;   // time since the last voice frame was sent
    quint64 lastVoiceTxFormat = 0;
    bool haveVoiceRxTs = false;
    quint32 lastVoiceRxTs = 0;
    quint32 lastVoiceRxDuration = 20;
    quint64 voiceRxFormat = 0;
    QDateTime lastVnakTx;
    quint8 lastVnakTxSeq = 0;
    QDateTime lastVnakRx;
    quint8 lastVnakRxSeq = 0;
    bool active = false;
    bool registered = false;
    bool activeCallConnected = false;
    bool readDrainQueued = false;
    SessionPurpose purpose = SessionPurpose::None;
};

#endif // IAXCLIENTSESSION_H
