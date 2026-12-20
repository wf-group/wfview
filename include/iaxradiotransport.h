#ifndef IAXRADIOTRANSPORT_H
#define IAXRADIOTRANSPORT_H

#include "iaxclientsession.h"
#include "radiotransport.h"
#include "radiotransportframe.h"
#include "wfshareprotocol.h"

class IaxRadioTransport : public RadioTransport
{
    Q_OBJECT

public:
    explicit IaxRadioTransport(QObject *parent = nullptr);

    QString name() const override;
    bool isConnected() const override;
    RadioTransportState state() const override;

    quint64 voiceFormat() const;
    // The station's hello, once received on this call.
    bool havePeerHello() const { return peerHelloReceived; }
    // A message on the session channel (wfShareProtocol), sent reliably.
    void sendSessionMessage(const QByteArray &message) { sendMessage(RadioTransportChannel::Session, message, true); }
    wfShareProtocol::Hello peerHello() const { return stationHello; }
    // The make of radio this client expects, sent in its hello.
    void setManufacturer(const QString &name) { manufacturer = name; }

signals:
    void iaxStatsChanged(IaxStats stats);
    // Audio travels in IAX voice frames, not through streamReceived().
    void voiceFormatChanged(quint64 format);
    void voiceReceived(QByteArray payload, quint64 format, quint32 timestamp);
    void stationHelloReceived(const wfShareProtocol::Hello &hello);

public slots:
    void connectTransport(const RadioTransportEndpoint &endpoint) override;
    void disconnectTransport() override;
    void sendDatagram(RadioTransportChannel channel, const QByteArray &data,
                      const QHostAddress &remoteAddress = QHostAddress(),
                      quint16 remotePort = 0) override;
    void sendStream(RadioTransportChannel channel, const QByteArray &data) override;
    void sendVoice(const QByteArray &payload, quint32 durationMs);

private:
    void startSession();
    void setState(RadioTransportState newState);
    void sendMessage(RadioTransportChannel channel, const QByteArray &data, bool reliable);
    void handlePayload(const QByteArray &payload);
    void handleSessionMessage(const QByteArray &payload);
    void sendHello(int attempt);

    IaxClientSession session;
    RadioTransportEndpoint currentEndpoint;
    RadioTransportState currentState = RadioTransportState::Disconnected;
    quint32 sentFrames = 0;
    quint32 receivedFrames = 0;
    int reconnectAttempts = 0;
    bool manualDisconnect = false;
    bool callAnswered = false;
    radioTransportFrame::Encoder frameEncoder;
    radioTransportFrame::Reassembler frameReassembler;
    quint32 callGeneration = 0;   // ends hello retries from an earlier call
    bool peerHelloReceived = false;
    bool versionErrorReported = false;
    wfShareProtocol::Hello stationHello;
    QString manufacturer;
};

#endif // IAXRADIOTRANSPORT_H
