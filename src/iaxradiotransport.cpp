#include "iaxradiotransport.h"

#include "logcategories.h"
#include "radiotransportframe.h"

#include <QTimer>

IaxRadioTransport::IaxRadioTransport(QObject *parent) :
    RadioTransport(parent)
{
    connect(&session, &IaxClientSession::connectedChanged, this, [this](bool connected) {
        qInfo(logRig()) << (connected ? "wfshare IAX call answered" : "wfshare IAX call disconnected");
        if (connected) {
            callAnswered = true;
            reconnectAttempts = 0;
            sendHello(0);
        } else if (!manualDisconnect && callAnswered && receivedFrames == 0 && reconnectAttempts < 3) {
            reconnectAttempts++;
            qInfo(logRig()).noquote()
                << QStringLiteral("wfshare transport retrying connection attempt %1").arg(reconnectAttempts);
            QTimer::singleShot(2000, this, [this]() {
                if (!manualDisconnect) {
                    startSession();
                }
            });
            callAnswered = false;
            return;
        }
        if (!connected) {
            callAnswered = false;
        }
        setState(connected ? RadioTransportState::Connected :
                             (currentState == RadioTransportState::Connected ? RadioTransportState::Disconnected :
                                                                        RadioTransportState::Connecting));
    });
    connect(&session, &IaxClientSession::debugMessage, this, [](const QString &message) {
        qDebug(logRig()).noquote() << QStringLiteral("wfshare transport: %1").arg(message);
    });
    connect(&session, &IaxClientSession::payloadReceived, this, &IaxRadioTransport::handlePayload);
    connect(&session, &IaxClientSession::errorOccurred, this, [this](const QString &message) {
        setState(RadioTransportState::Error);
        emit errorOccurred(message);
    });
    connect(&session, &IaxClientSession::statsChanged, this, &IaxRadioTransport::iaxStatsChanged);
    connect(&session, &IaxClientSession::voiceFormatChanged, this, [this](quint64 format) {
        if (format != 0) {
            qInfo(logRig()).noquote() << QStringLiteral("wfshare audio format: %1").arg(iax::voiceFormatName(format));
        }
        emit voiceFormatChanged(format);
    });
    connect(&session, &IaxClientSession::voiceReceived, this, &IaxRadioTransport::voiceReceived);
}

void IaxRadioTransport::handlePayload(const QByteArray &payload)
{
    radioTransportFrame::Reassembler::Message message;
    switch (frameReassembler.push(payload, &message)) {
    case radioTransportFrame::Reassembler::Pending:
        return;
    case radioTransportFrame::Reassembler::Dropped:
        qDebug(logRig()) << "wfshare transport dropped a broken or unsupported message; dropped so far:"
                         << frameReassembler.droppedMessages();
        return;
    case radioTransportFrame::Reassembler::Invalid:
        if (frameReassembler.lastDecodeResult() == radioTransportFrame::DecodeUnsupportedVersion) {
            if (!versionErrorReported) {
                versionErrorReported = true;
                emit errorOccurred(QStringLiteral("The wfshare station uses transport frame version %1, this wfview "
                                                  "uses version %2: update both to the same wfview release")
                                       .arg(frameReassembler.lastVersion())
                                       .arg(radioTransportFrame::version));
            }
        } else {
            qWarning(logRig()) << "wfshare transport received an invalid frame";
        }
        return;
    case radioTransportFrame::Reassembler::Complete:
        break;
    }

    switch (message.channel) {
    case RadioTransportChannel::Session:
        handleSessionMessage(message.payload);
        return;
    case RadioTransportChannel::Civ:
    case RadioTransportChannel::Cat:
    case RadioTransportChannel::Scope:
        break;
    default:
        // A channel from a newer peer, or one not used over wfshare.
        qDebug(logRig()) << "wfshare transport ignored a message on channel" << message.channelByte;
        return;
    }

    receivedFrames++;
    if (receivedFrames <= 10 || receivedFrames % 100 == 0) {
        qDebug(logRig()).noquote()
            << QStringLiteral("wfshare transport received message %1 channel %2 bytes %3")
                   .arg(receivedFrames)
                   .arg(int(message.channel))
                   .arg(message.payload.size());
    }
    emit streamReceived(message.channel, message.payload);
}

void IaxRadioTransport::sendHello(int attempt)
{
    // Introduce ourselves; the station sends rig data after its reply. A PBX
    // may lose a frame sent the moment the call is answered, so try again a
    // couple of times until the station answers.
    if (!callAnswered || peerHelloReceived) {
        return;
    }
    wfShareProtocol::Hello hello;
    hello.role = QStringLiteral("client");
    hello.manufacturer = manufacturer;
    hello.software = QStringLiteral("wfview %1").arg(QStringLiteral(WFVIEW_VERSION));
    hello.features = wfShareProtocol::localFeatures();
    hello.maxMessage = radioTransportFrame::defaultMaxMessage;
    sendMessage(RadioTransportChannel::Session, wfShareProtocol::encodeHello(hello), true);
    if (attempt < 2) {
        const quint32 call = callGeneration;
        QTimer::singleShot(3000, this, [this, attempt, call]() {
            if (call == callGeneration) {
                sendHello(attempt + 1);
            }
        });
    } else {
        qInfo(logRig()) << "wfshare station sent no hello; it may be an older wfserver";
    }
}

void IaxRadioTransport::handleSessionMessage(const QByteArray &payload)
{
    QString type;
    QCborMap fields;
    if (!wfShareProtocol::decodeMessage(payload, &type, &fields)) {
        qWarning(logRig()) << "wfshare transport received an unreadable session message";
        return;
    }
    if (type == wfShareProtocol::typeHello()) {
        stationHello = wfShareProtocol::helloFromFields(fields);
        peerHelloReceived = true;
        qInfo(logRig()).noquote() << QStringLiteral("wfshare station: %1")
                                         .arg(wfShareProtocol::describeHello(stationHello));
        emit stationHelloReceived(stationHello);
        return;
    }
    // Message types from newer peers are ignored.
    qDebug(logRig()).noquote() << QStringLiteral("wfshare transport ignored session message \"%1\"").arg(type);
}

void IaxRadioTransport::sendMessage(RadioTransportChannel channel, const QByteArray &data, bool reliable)
{
    const QList<QByteArray> frames = frameEncoder.encodeMessage(channel, data);
    for (const QByteArray &frame : frames) {
        session.sendPayload(frame, reliable);
    }
}

quint64 IaxRadioTransport::voiceFormat() const
{
    return session.voiceFormat();
}

void IaxRadioTransport::sendVoice(const QByteArray &payload, quint32 durationMs)
{
    session.sendVoice(payload, durationMs);
}

QString IaxRadioTransport::name() const
{
    return QStringLiteral("iax");
}

bool IaxRadioTransport::isConnected() const
{
    return currentState == RadioTransportState::Connected;
}

RadioTransportState IaxRadioTransport::state() const
{
    return currentState;
}

void IaxRadioTransport::connectTransport(const RadioTransportEndpoint &endpoint)
{
    currentEndpoint = endpoint;
    sentFrames = 0;
    receivedFrames = 0;
    reconnectAttempts = 0;
    manualDisconnect = false;
    callAnswered = false;
    setState(RadioTransportState::Connecting);
    startSession();
}

void IaxRadioTransport::startSession()
{
    sentFrames = 0;
    receivedFrames = 0;
    callAnswered = false;
    callGeneration++;
    frameEncoder.reset();
    frameReassembler.reset();
    peerHelloReceived = false;
    versionErrorReported = false;
    stationHello = wfShareProtocol::Hello();
    qInfo(logRig()).noquote()
        << QStringLiteral("wfshare transport connecting to %1:%2 as %3 for station %4")
               .arg(currentEndpoint.host)
               .arg(currentEndpoint.port == 0 ? iax::defaultPort : currentEndpoint.port)
               .arg(currentEndpoint.username.isEmpty() ? QStringLiteral("<empty>") : currentEndpoint.username)
               .arg(currentEndpoint.options.value(QStringLiteral("calledNumber")).toString().isEmpty()
                        ? QStringLiteral("<empty>")
                        : currentEndpoint.options.value(QStringLiteral("calledNumber")).toString());
    session.setVoiceFormatPreference(
        iax::parseVoiceFormatList(currentEndpoint.options.value(QStringLiteral("audioFormats")).toString()));
    session.connectToServer(currentEndpoint.host, currentEndpoint.port, currentEndpoint.username, currentEndpoint.password,
                            currentEndpoint.options.value(QStringLiteral("calledNumber")).toString());
}

void IaxRadioTransport::disconnectTransport()
{
    manualDisconnect = true;
    session.disconnectFromServer();
    setState(RadioTransportState::Disconnected);
}

void IaxRadioTransport::sendDatagram(RadioTransportChannel channel, const QByteArray &data,
                                     const QHostAddress &remoteAddress, quint16 remotePort)
{
    Q_UNUSED(remoteAddress)
    Q_UNUSED(remotePort)

    sendStream(channel, data);
}

void IaxRadioTransport::sendStream(RadioTransportChannel channel, const QByteArray &data)
{
    sentFrames++;
    if (sentFrames <= 10 || sentFrames % 100 == 0) {
        qDebug(logRig()).noquote()
            << QStringLiteral("wfshare transport sent frame %1 channel %2 bytes %3")
                   .arg(sentFrames)
                   .arg(int(channel))
                   .arg(data.size());
    }
    const bool reliable = channel == RadioTransportChannel::Control ||
                          channel == RadioTransportChannel::Civ ||
                          channel == RadioTransportChannel::Cat;
    sendMessage(channel, data, reliable);
}

void IaxRadioTransport::setState(RadioTransportState newState)
{
    if (currentState == newState) {
        return;
    }

    currentState = newState;
    emit stateChanged(currentState);
    emit connectedChanged(currentState == RadioTransportState::Connected);
}
