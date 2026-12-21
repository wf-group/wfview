#include "wfshareclient.h"

#include "audiohandler.h"
#include "iaxradiotransport.h"
#include "logcategories.h"

#include <QTime>
#include <cstring>

namespace {

void applyIaxStatsToNetworkStatus(const IaxStats &stats, networkStatus *status)
{
    status->networkLatency = stats.lagMs;
    status->packetsSent = stats.fullFramesTx + stats.miniFramesTx + stats.fullFramesRx + stats.miniFramesRx;
    status->packetsLost = stats.retries + stats.oSeqnoGaps + stats.invalidIaxFrames;
    status->message = QStringLiteral("IAX %1 / rx: %2 ms / lag: %3 ms / retry: %4 / gap: %5 / dup: %6 / audio lost: %7")
                          .arg(iax::voiceFormatName(stats.voiceFormat))
                          .arg(status->rxCurrentLatency, 3)
                          .arg(stats.lagMs, 3)
                          .arg(stats.retries, 3)
                          .arg(stats.oSeqnoGaps, 3)
                          .arg(stats.duplicateFramesRx, 3)
                          .arg(stats.voiceGapsRx + stats.voiceLateRx, 3);
}

}

WfShareClient::WfShareClient(RadioTransportChannel rigChannel, const audioSetup &rxSetup, QObject *parent) :
    QObject(parent),
    rigChannel(rigChannel),
    rxSetup(rxSetup),
    status()
{
    // Until a call agrees a format, prepare for the preferred one.
    this->rxSetup.codec = 0x40;
    this->rxSetup.sampleRate = 16000;
    this->rxSetup.isinput = false;
}

WfShareClient::~WfShareClient()
{
    close();
}

void WfShareClient::connectToStation(const Settings &settings)
{
    close();

    transport = new IaxRadioTransport(this);
    connect(transport, &IaxRadioTransport::iaxStatsChanged, this, [this](IaxStats newStats) {
        stats = newStats;
        updateStatus();
        emit callStats(iax::statsToVariantMap(stats));
    });
    connect(transport, &RadioTransport::streamReceived, this,
            [this](RadioTransportChannel channel, QByteArray data) {
                // Audio arrives in IAX voice frames (voiceReceived), not here.
                if (channel == rigChannel || channel == RadioTransportChannel::Scope) {
                    emit rigDataReceived(channel, data);
                }
            });
    connect(transport, &IaxRadioTransport::voiceFormatChanged, this, &WfShareClient::handleVoiceFormat);
    connect(transport, &IaxRadioTransport::voiceReceived, this,
            [this](const QByteArray &payload, quint64 format, quint32 timestamp) {
                Q_UNUSED(timestamp)
                handleVoice(payload, format);
            });
    connect(transport, &RadioTransport::connectedChanged, this, [this](bool connected) {
        if (connected) {
            qInfo(logRig()) << "wfshare transport connected";
            emit callConnected();
        }
    });
    connect(transport, &RadioTransport::errorOccurred, this, &WfShareClient::errorOccurred);
    connect(transport, &IaxRadioTransport::stationHelloReceived, this,
            [this, expected = settings.manufacturer](const wfShareProtocol::Hello &hello) {
                // A station from before this check sends no make: carry on.
                if (expected.isEmpty() || hello.manufacturer.isEmpty() ||
                    hello.manufacturer.compare(expected, Qt::CaseInsensitive) == 0) {
                    return;
                }
                const QString radio = QStringList{hello.manufacturer, hello.radio}.join(QLatin1Char(' ')).trimmed();
                qWarning(logRig()).noquote()
                    << QStringLiteral("wfshare station has a %1 radio, but wfview is set up for %2; hanging up")
                           .arg(radio, expected);
                emit errorOccurred(tr("The station has a %1 radio, but wfview is set up for %2. "
                                      "Check the number called and the radio manufacturer setting.")
                                       .arg(radio, expected));
            });
    connect(transport, &IaxRadioTransport::stationHelloReceived, this, [this](const wfShareProtocol::Hello &hello) {
        sendRxMix();
        connectionType_t link = connectionUSB;
        if (wfShareProtocol::radioLinkFromName(hello.radioLink, &link)) {
            emit stationRadioLink(link);
        }
    });
    transport->setManufacturer(settings.manufacturer);

    RadioTransportEndpoint endpoint;
    endpoint.host = settings.host;
    endpoint.port = settings.port;
    endpoint.username = settings.username;
    endpoint.password = settings.password;
    endpoint.options.insert(QStringLiteral("calledNumber"), settings.calledNumber);
    endpoint.options.insert(QStringLiteral("audioFormats"), settings.audioFormats);
    transport->connectTransport(endpoint);
}

void WfShareClient::close()
{
    if (transport != nullptr) {
        disconnect(transport, nullptr, this, nullptr);
        transport->disconnectTransport();
        delete transport;
        transport = nullptr;
    }
    stopRxAudio();
    voiceFormat = 0;
    rxSeq = 0;
    audioRxFrames = 0;
    audioTxFrames = 0;
    stats = IaxStats();
    status = networkStatus();
}

bool WfShareClient::isConnected() const
{
    return transport != nullptr && transport->isConnected();
}

void WfShareClient::setRxMix(stereoToMonoMode mode)
{
    if (mode == rxMix) {
        return;
    }
    rxMix = mode;
    sendRxMix();
}

void WfShareClient::sendRxMix()
{
    // Before the station's hello it may not be listening yet; the hello
    // handler sends it then.
    if (transport == nullptr || !transport->havePeerHello()) {
        return;
    }
    qInfo(logRig()).noquote() << QStringLiteral("wfshare asking the station for %1 receive audio")
                                     .arg(stereoToMonoName(rxMix));
    transport->sendSessionMessage(wfShareProtocol::encodeAudioMix(stereoToMonoName(rxMix)));
}

void WfShareClient::sendRigData(const QByteArray &data)
{
    if (transport != nullptr) {
        transport->sendStream(rigChannel, data);
    }
}

void WfShareClient::sendTxAudio(const audioPacket &packet)
{
    if (!isConnected() || voiceFormat == 0) {
        return;
    }
    audioTxFrames++;
    if (audioTxFrames <= 10 || audioTxFrames % 250 == 0) {
        qDebug(logRig()).noquote()
            << QStringLiteral("wfshare sent TX audio frame %1 bytes %2").arg(audioTxFrames).arg(packet.data.size());
    }
    transport->sendVoice(packet.data, iax::voicePayloadDurationMs(voiceFormat, packet.data.size()));
}

void WfShareClient::setLocalVolume(quint8 level)
{
    rxSetup.localAFgain = level;
    if (rxAudioHandler != nullptr) {
        QMetaObject::invokeMethod(rxAudioHandler, "setVolume", Qt::QueuedConnection, Q_ARG(quint8, level));
    }
}

void WfShareClient::handleVoiceFormat(quint64 format)
{
    voiceFormat = format;
    quint8 codec = 0;
    quint32 rate = 0;
    if (!iax::voiceFormatToAudioCodec(format, &codec, &rate)) {
        return; // call ended (0) or a format we did not offer
    }
    // The microphone is opened by MainController; tell it what to encode.
    emit audioFormatChanged(codec, rate);
}

void WfShareClient::handleVoice(const QByteArray &payload, quint64 format)
{
    if (rxAudioGate && !rxAudioGate()) {
        return;
    }
    quint8 codec = 0;
    quint32 rate = 0;
    if (!iax::voiceFormatToAudioCodec(format, &codec, &rate)) {
        return;
    }
    if (rxAudioHandler != nullptr && (rxSetup.codec != codec || rxSetup.sampleRate != rate)) {
        stopRxAudio(); // the far end changed format
    }
    if (rxAudioHandler == nullptr) {
        rxSetup.codec = codec;
        rxSetup.sampleRate = rate;
        startRxAudio();
        if (rxAudioHandler == nullptr) {
            return;
        }
    }

    audioPacket packet;
    packet.seq = ++rxSeq;
    packet.time = QTime::currentTime();
    packet.sent = 0;
    packet.data = payload;
    memcpy(packet.guid, rxSetup.guid, GUIDLEN);
    packet.codec = codec;
    packet.sampleRate = rate;
    packet.channels = 1;

    audioRxFrames++;
    if (audioRxFrames <= 10 || audioRxFrames % 250 == 0) {
        qDebug(logRig()).noquote()
            << QStringLiteral("wfshare received RX audio frame %1 bytes %2").arg(audioRxFrames).arg(payload.size());
    }
    QMetaObject::invokeMethod(rxAudioHandler, "incomingAudio", Qt::QueuedConnection, Q_ARG(audioPacket, packet));
    emit rxAudio(packet);
}

void WfShareClient::startRxAudio()
{
    if (rxSetup.type == qtAudio) {
        rxAudioHandler = new audioHandlerQtOutput();
    } else if (rxSetup.type == portAudio) {
        rxAudioHandler = new audioHandlerPaOutput();
    } else if (rxSetup.type == rtAudio) {
        rxAudioHandler = new audioHandlerRtOutput();
    } else {
        qCritical(logAudio()) << "Unsupported wfshare receive audio handler selected" << rxSetup.type;
        return;
    }

    qInfo(logAudio()) << "Starting wfshare RX audio output codec" << rxSetup.codec
                      << "sampleRate" << rxSetup.sampleRate;
    rxAudioThread = new QThread(this);
    rxAudioThread->setObjectName(QStringLiteral("wfshareRxAudio()"));
    rxAudioHandler->moveToThread(rxAudioThread);
    rxAudioThread->start(QThread::TimeCriticalPriority);
    connect(rxAudioThread, SIGNAL(finished()), rxAudioHandler, SLOT(deleteLater()));
    connect(rxAudioHandler, &audioHandlerBase::haveLevels, this,
            [this](quint16 amplitudePeak, quint16 amplitudeRMS, quint16 latency, quint16 current,
                   bool under, bool over) {
                Q_UNUSED(amplitudeRMS)
                status.rxAudioLevel = quint8(qMin<quint16>(amplitudePeak, 255));
                status.rxLatency = latency;
                status.rxCurrentLatency = qint16(current);
                status.rxUnderrun = under;
                status.rxOverrun = over;
                updateStatus();
            });

    const audioSetup setup = rxSetup;
    audioHandlerBase *handler = rxAudioHandler;
    QMetaObject::invokeMethod(handler, [handler, setup]() {
        handler->init(setup);
    }, Qt::QueuedConnection);
}

void WfShareClient::stopRxAudio()
{
    if (rxAudioHandler != nullptr) {
        disconnect(rxAudioHandler, nullptr, this, nullptr);
        if (rxAudioThread == nullptr ||
            rxAudioHandler->thread() == QThread::currentThread() ||
            !rxAudioThread->isRunning()) {
            rxAudioHandler->dispose();
        } else {
            QMetaObject::invokeMethod(rxAudioHandler, &audioHandlerBase::dispose,
                                      Qt::BlockingQueuedConnection);
        }
    }

    if (rxAudioThread != nullptr) {
        rxAudioThread->quit();
        rxAudioThread->wait();
        delete rxAudioThread;
        rxAudioThread = nullptr;
    }
    rxAudioHandler = nullptr;
}

void WfShareClient::updateStatus()
{
    applyIaxStatsToNetworkStatus(stats, &status);
    emit statusUpdate(status);
}

WfShareRigPort::WfShareRigPort(WfShareClient *client, QObject *parent)
    : QIODevice(parent), client(client)
{
}

void WfShareRigPort::receive(RadioTransportChannel channel, const QByteArray &data)
{
    Q_UNUSED(channel)
    if (!isOpen() || data.isEmpty()) {
        return;
    }
    received.append(data);
    emit readyRead();
}

qint64 WfShareRigPort::readData(char *data, qint64 maxSize)
{
    const qint64 count = qMin<qint64>(maxSize, received.size());
    memcpy(data, received.constData(), size_t(count));
    received.remove(0, int(count));
    return count;
}

qint64 WfShareRigPort::writeData(const char *data, qint64 size)
{
    if (client.isNull()) {
        return -1;
    }
    client->sendRigData(QByteArray(data, int(size)));
    return size;
}
