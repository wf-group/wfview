#include "iaxclientsession.h"

#include <QCryptographicHash>
#include <QHostInfo>
#include <QRandomGenerator>
#include <QtEndian>

#include <cstring>
#include <utility>

namespace {
constexpr int fullFrameHeaderSize = 12;
constexpr int miniFrameHeaderSize = 4;
constexpr int retransmitMs = 500;
constexpr int maxRetries = 6;
constexpr int vnakIntervalMs = 100;
constexpr int maxDatagramsPerReadPass = 64;
constexpr int registrationRetryMs = 20000;   // until the PBX confirms
constexpr int loginTimeoutMs = 5000;         // for a direct caller to send its password
constexpr quint8 controlAnswer = 4;
constexpr quint8 controlBusy = 5;
constexpr quint8 controlCongestion = 8;
constexpr quint8 causeUserBusy = 17;
constexpr quint8 causeRejected = 21;
constexpr quint8 causeNoCommonFormat = 58;
constexpr auto applicationPayloadPrefix = "WFVIEW-DATA:";

QString stationBusyMessage()
{
    return QStringLiteral("The wfshare station is busy: another user is connected");
}
}

QByteArray iax::encodeFullFrame(const Frame &frame)
{
    QByteArray out;
    out.resize(fullFrameHeaderSize + frame.payload.size());
    char *data = out.data();
    qToBigEndian<quint16>(quint16(frame.sourceCall | 0x8000), data);
    qToBigEndian<quint16>(frame.destCall, data + 2);
    qToBigEndian<quint32>(frame.timestamp, data + 4);
    data[8] = char(frame.outgoingSeq);
    data[9] = char(frame.incomingSeq);
    data[10] = char(frame.type);
    data[11] = char(frame.subclass);
    if (!frame.payload.isEmpty()) {
        memcpy(data + fullFrameHeaderSize, frame.payload.constData(), size_t(frame.payload.size()));
    }
    return out;
}

QByteArray iax::encodeMiniFrame(quint16 sourceCall, quint16 timestamp, const QByteArray &payload)
{
    QByteArray out;
    out.resize(miniFrameHeaderSize + payload.size());
    char *data = out.data();
    qToBigEndian<quint16>(quint16(sourceCall & 0x7fff), data);
    qToBigEndian<quint16>(timestamp, data + 2);
    if (!payload.isEmpty()) {
        memcpy(data + miniFrameHeaderSize, payload.constData(), size_t(payload.size()));
    }
    return out;
}

bool iax::decodeFrame(const QByteArray &packet, Frame *frame)
{
    if (packet.size() < miniFrameHeaderSize || frame == nullptr) {
        return false;
    }

    const quint16 source = qFromBigEndian<quint16>(packet.constData());
    if ((source & 0x8000) == 0) {
        frame->kind = FrameKind::Mini;
        frame->sourceCall = source & 0x7fff;
        frame->timestamp = qFromBigEndian<quint16>(packet.constData() + 2);
        frame->payload = packet.mid(miniFrameHeaderSize);
        return true;
    }

    if (packet.size() < fullFrameHeaderSize) {
        return false;
    }

    frame->kind = FrameKind::Full;
    frame->sourceCall = source & 0x7fff;
    frame->destCall = qFromBigEndian<quint16>(packet.constData() + 2) & 0x7fff;
    frame->timestamp = qFromBigEndian<quint32>(packet.constData() + 4);
    frame->outgoingSeq = quint8(packet[8]);
    frame->incomingSeq = quint8(packet[9]);
    frame->type = FrameType(quint8(packet[10]));
    frame->subclass = quint8(packet[11]);
    frame->payload = packet.mid(fullFrameHeaderSize);
    return true;
}

QByteArray iax::encodeInformationElement(InformationElement element, const QByteArray &value)
{
    QByteArray out;
    out.reserve(value.size() + 2);
    out.append(char(element));
    out.append(char(value.size()));
    out.append(value);
    return out;
}

QByteArray iax::encodeInformationElementString(InformationElement element, const QString &value)
{
    return encodeInformationElement(element, value.toUtf8());
}

QByteArray iax::encodeInformationElementUShort(InformationElement element, quint16 value)
{
    QByteArray data;
    data.resize(2);
    qToBigEndian<quint16>(value, data.data());
    return encodeInformationElement(element, data);
}

QByteArray iax::encodeInformationElementUInt(InformationElement element, quint32 value)
{
    QByteArray data;
    data.resize(4);
    qToBigEndian<quint32>(value, data.data());
    return encodeInformationElement(element, data);
}

QMap<iax::InformationElement, QByteArray> iax::decodeInformationElements(const QByteArray &payload)
{
    QMap<InformationElement, QByteArray> elements;
    for (int pos = 0; pos + 2 <= payload.size();) {
        const InformationElement element = InformationElement(quint8(payload[pos]));
        const int len = quint8(payload[pos + 1]);
        pos += 2;
        if (pos + len > payload.size()) {
            break;
        }
        elements.insert(element, payload.mid(pos, len));
        pos += len;
    }
    return elements;
}

QString iax::informationElementString(const QMap<InformationElement, QByteArray> &elements, InformationElement element)
{
    return QString::fromUtf8(elements.value(element));
}

quint16 iax::informationElementUShort(const QMap<InformationElement, QByteArray> &elements, InformationElement element)
{
    const QByteArray data = elements.value(element);
    if (data.size() < 2) {
        return 0;
    }
    return qFromBigEndian<quint16>(data.constData());
}

QByteArray iax::encodeInformationElementFormat64(InformationElement element, quint64 value)
{
    QByteArray data(9, '\0');
    data[0] = 0; // version
    qToBigEndian<quint64>(value, data.data() + 1);
    return encodeInformationElement(element, data);
}

quint64 iax::informationElementFormat(const QMap<InformationElement, QByteArray> &elements,
                                      InformationElement element64, InformationElement element32)
{
    const QByteArray wide = elements.value(element64);
    if (wide.size() >= 9 && quint8(wide[0]) == 0) {
        return qFromBigEndian<quint64>(wide.constData() + 1);
    }
    const QByteArray narrow = elements.value(element32);
    if (narrow.size() >= 4) {
        return qFromBigEndian<quint32>(narrow.constData());
    }
    return 0;
}

quint8 iax::compressVoiceSubclass(quint64 format)
{
    if (format < 0x80) {
        return quint8(format);
    }
    for (quint8 bit = 0; bit < 64; ++bit) {
        if (format == (1ULL << bit)) {
            return quint8(0x80 | bit);
        }
    }
    return 0xff;
}

quint64 iax::uncompressVoiceSubclass(quint8 subclass)
{
    if ((subclass & 0x80) == 0) {
        return subclass;
    }
    if (subclass == 0xff) {
        return 0;
    }
    return 1ULL << (subclass & 0x3f);
}

quint64 iax::chooseVoiceFormat(quint64 offeredFormat, quint64 offeredCapability,
                               const QList<quint64> &preference)
{
    // A peer that states nothing gets IAX's default, µ-law.
    if (offeredFormat == 0 && offeredCapability == 0) {
        return preference.contains(FormatUlaw) ? FormatUlaw : 0;
    }
    if (offeredFormat != 0 && preference.contains(offeredFormat)) {
        return offeredFormat;
    }
    const quint64 capability = offeredCapability != 0 ? offeredCapability : offeredFormat;
    for (const quint64 format : preference) {
        if (capability & format) {
            return format;
        }
    }
    return 0;
}

QString iax::voiceFormatName(quint64 format)
{
    switch (format) {
    case FormatOpus: return QStringLiteral("Opus 16 kHz");
    case FormatSlin16: return QStringLiteral("16-bit PCM 16 kHz");
    case FormatSlin: return QStringLiteral("16-bit PCM 8 kHz");
    case FormatUlaw: return QStringLiteral("µ-law 8 kHz");
    case 0: return QStringLiteral("none");
    default: return QStringLiteral("format 0x%1").arg(format, 0, 16);
    }
}

bool iax::voiceFormatToAudioCodec(quint64 format, quint8 *codec, quint32 *sampleRate)
{
    quint8 c = 0;
    quint32 rate = 0;
    switch (format) {
    case FormatOpus: c = 0x40; rate = 16000; break;
    // Asterisk byte-swaps only 8 kHz slin on the wire; slin16 travels in the
    // host's order, which on every current Asterisk platform is little-endian,
    // the same as wfview's LPCM.
    case FormatSlin16: c = 0x04; rate = 16000; break;
    case FormatSlin: c = 0x04; rate = 8000; break;      // byte-swapped by voicePayloadWireOrder()
    case FormatUlaw: c = 0x01; rate = 8000; break;
    default: return false;
    }
    if (codec) *codec = c;
    if (sampleRate) *sampleRate = rate;
    return true;
}

quint32 iax::voicePayloadDurationMs(quint64 format, int payloadBytes)
{
    switch (format) {
    case FormatUlaw: return quint32(qMax(1, payloadBytes / 8));      // 8 samples per ms, 1 byte each
    case FormatSlin16: return quint32(qMax(1, payloadBytes / 32));   // 16 samples per ms, 2 bytes each
    case FormatSlin: return quint32(qMax(1, payloadBytes / 16));     // 8 samples per ms, 2 bytes each
    default: return 20;                                               // wfview sends 20 ms Opus frames
    }
}

QByteArray iax::voicePayloadWireOrder(quint64 format, const QByteArray &payload)
{
    if (format != FormatSlin) {
        return payload;
    }
    QByteArray swapped(payload);
    char *data = swapped.data();
    for (int i = 0; i + 1 < swapped.size(); i += 2) {
        std::swap(data[i], data[i + 1]);
    }
    return swapped;
}

QList<quint64> iax::defaultVoicePreference()
{
    return {FormatOpus, FormatSlin16, FormatSlin, FormatUlaw};
}

QString iax::voiceFormatKey(quint64 format)
{
    switch (format) {
    case FormatOpus: return QStringLiteral("opus");
    case FormatSlin16: return QStringLiteral("slin16");
    case FormatSlin: return QStringLiteral("slin");
    case FormatUlaw: return QStringLiteral("ulaw");
    default: return QString();
    }
}

QList<quint64> iax::parseVoiceFormatList(const QString &text)
{
    QList<quint64> formats;
    const QStringList keys = text.split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (const QString &rawKey : keys) {
        const QString key = rawKey.trimmed().toLower();
        for (const quint64 format : defaultVoicePreference()) {
            if (voiceFormatKey(format) == key && !formats.contains(format)) {
                formats.append(format);
            }
        }
    }
    return formats;
}

QString iax::voiceFormatListToString(const QList<quint64> &formats)
{
    QStringList keys;
    for (const quint64 format : formats) {
        const QString key = voiceFormatKey(format);
        if (!key.isEmpty()) {
            keys.append(key);
        }
    }
    return keys.join(QLatin1Char(','));
}

QVariantMap iax::statsToVariantMap(const IaxStats &stats)
{
    return {
        {QStringLiteral("audioFormat"), voiceFormatName(stats.voiceFormat)},
        {QStringLiteral("lagMs"), stats.lagMs},
        {QStringLiteral("voiceFramesTx"), stats.voiceFramesTx},
        {QStringLiteral("voiceFramesRx"), stats.voiceFramesRx},
        {QStringLiteral("voiceGapsRx"), stats.voiceGapsRx},
        {QStringLiteral("voiceLateRx"), stats.voiceLateRx},
        {QStringLiteral("voiceTxResyncs"), stats.voiceTxResyncs},
        {QStringLiteral("fullFramesTx"), stats.fullFramesTx},
        {QStringLiteral("fullFramesRx"), stats.fullFramesRx},
        {QStringLiteral("miniFramesTx"), stats.miniFramesTx},
        {QStringLiteral("miniFramesRx"), stats.miniFramesRx},
        {QStringLiteral("textFramesTx"), stats.textFramesTx},
        {QStringLiteral("textFramesRx"), stats.textFramesRx},
        {QStringLiteral("retries"), stats.retries},
        {QStringLiteral("seqGaps"), stats.oSeqnoGaps},
        {QStringLiteral("duplicatesRx"), stats.duplicateFramesRx},
        {QStringLiteral("vnaksTx"), stats.vnaksTx},
        {QStringLiteral("vnaksRx"), stats.vnaksRx},
        {QStringLiteral("pendingFullFrames"), stats.pendingFullFrames},
        {QStringLiteral("invalidFrames"), stats.invalidIaxFrames},
    };
}

IaxClientSession::IaxClientSession(QObject *parent) :
    QObject(parent)
{
    connect(&socket, &QUdpSocket::readyRead, this, &IaxClientSession::readPendingDatagrams);
    connect(&socket, &QUdpSocket::errorOccurred, this, [this](QAbstractSocket::SocketError error) {
        if (error == QAbstractSocket::ConnectionRefusedError ||
            error == QAbstractSocket::RemoteHostClosedError) {
            emit debugMessage(QStringLiteral("IAX UDP socket transient error: %1").arg(socket.errorString()));
            return;
        }
        emit errorOccurred(socket.errorString());
    });
    connect(&retransmitTimer, &QTimer::timeout, this, &IaxClientSession::retransmitDueFrames);
    retransmitTimer.setInterval(100);
    connect(&lagTimer, &QTimer::timeout, this, &IaxClientSession::sendLagRequest);
    lagTimer.setInterval(2000);
    connect(&registrationTimer, &QTimer::timeout, this, &IaxClientSession::refreshRegistration);
    registrationTimer.setSingleShot(true);
    connect(&statsTimer, &QTimer::timeout, this, &IaxClientSession::emitStats);
    statsTimer.setInterval(1000);
}

bool IaxClientSession::isActive() const
{
    return active;
}

void IaxClientSession::connectToServer(const QString &host, quint16 port, const QString &newUsername,
                                       const QString &newPassword, const QString &newCalledNumber)
{
    username = newUsername;
    password = newPassword;
    calledNumber = newCalledNumber;
    callToken.clear();
    registered = false;
    purpose = SessionPurpose::OutboundCall;
    remotePort = port == 0 ? iax::defaultPort : port;
    remoteAddress = QHostAddress(host);
    if (remoteAddress.isNull()) {
        const QHostInfo info = QHostInfo::fromName(host);
        for (const QHostAddress &address : info.addresses()) {
            if (address.protocol() == QAbstractSocket::IPv4Protocol) {
                remoteAddress = address;
                break;
            }
        }
    }

    if (remoteAddress.isNull()) {
        emit errorOccurred(QStringLiteral("Unable to resolve IAX host %1").arg(host));
        return;
    }

    if (socket.state() == QAbstractSocket::UnconnectedState &&
        !socket.bind(QHostAddress::AnyIPv4, 0, QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint)) {
        emit errorOccurred(socket.errorString());
        return;
    }

    startedAt = QDateTime::currentDateTimeUtc();
    sourceCall = nextSourceCall();
    registrationSourceCall = 0;
    registrationDestCall = 0;
    registrationOutgoingSeq = 0;
    registrationIncomingSeq = 0;
    qualifySourceCall = 0;
    qualifyDestCall = 0;
    qualifyOutgoingSeq = 0;
    qualifyIncomingSeq = 0;
    activeCallSourceCall = 0;
    destCall = 0;
    outgoingSeq = 0;
    incomingSeq = 0;
    haveExpectedIncomingSeq = false;
    pendingFrames.clear();
    resetStats();
    resetVoiceState();
    active = true;
    emit connectedChanged(false);

    sendNew();
    retransmitTimer.start();
    statsTimer.start();
    emit debugMessage(QStringLiteral("IAX NEW sent to %1:%2").arg(remoteAddress.toString()).arg(remotePort));
}

void IaxClientSession::registerWithServer(const QString &host, quint16 port, const QString &newUsername,
                                          const QString &newPassword, quint16 refreshSeconds)
{
    username = newUsername;
    password = newPassword;
    calledNumber.clear();
    callToken.clear();
    registered = false;
    purpose = SessionPurpose::Registration;
    registrationRefreshSeconds = refreshSeconds == 0 ? quint16(60) : refreshSeconds;
    remotePort = port == 0 ? iax::defaultPort : port;
    remoteAddress = QHostAddress(host);
    if (remoteAddress.isNull()) {
        const QHostInfo info = QHostInfo::fromName(host);
        for (const QHostAddress &address : info.addresses()) {
            if (address.protocol() == QAbstractSocket::IPv4Protocol) {
                remoteAddress = address;
                break;
            }
        }
    }

    if (remoteAddress.isNull()) {
        emit errorOccurred(QStringLiteral("Unable to resolve IAX host %1").arg(host));
        return;
    }

    if (socket.state() == QAbstractSocket::UnconnectedState &&
        !socket.bind(QHostAddress::AnyIPv4, 0, QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint)) {
        emit errorOccurred(socket.errorString());
        return;
    }

    startedAt = QDateTime::currentDateTimeUtc();
    sourceCall = nextSourceCall();
    registrationSourceCall = sourceCall;
    registrationDestCall = 0;
    registrationOutgoingSeq = 0;
    registrationIncomingSeq = 0;
    qualifySourceCall = 0;
    qualifyDestCall = 0;
    qualifyOutgoingSeq = 0;
    qualifyIncomingSeq = 0;
    activeCallSourceCall = 0;
    destCall = 0;
    outgoingSeq = 0;
    incomingSeq = 0;
    haveExpectedIncomingSeq = false;
    pendingFrames.clear();
    resetStats();
    active = true;

    registrationTimer.start(registrationRetryMs);
    sendRegisterRequest();
    retransmitTimer.start();
    statsTimer.start();
    emit debugMessage(QStringLiteral("IAX REGREQ sent to %1:%2").arg(remoteAddress.toString()).arg(remotePort));
}

void IaxClientSession::listenForDirectCalls(quint16 port, std::function<QStringList(const QString&)> passwordLookup)
{
    disconnectFromServer();
    directPasswordLookup = std::move(passwordLookup);
    purpose = SessionPurpose::DirectServer;
    remotePort = port == 0 ? iax::defaultPort : port;
    if (!socket.bind(QHostAddress::AnyIPv4, remotePort, QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint)) {
        emit errorOccurred(socket.errorString());
        purpose = SessionPurpose::None;
        return;
    }

    active = true;
    startedAt = QDateTime::currentDateTimeUtc();
    retransmitTimer.start();
    statsTimer.start();
    emit debugMessage(QStringLiteral("IAX direct listener bound to UDP %1").arg(remotePort));
}

void IaxClientSession::disconnectFromServer()
{
    if (active) {
        iax::Frame frame;
        frame.sourceCall = sourceCall;
        frame.destCall = destCall;
        frame.timestamp = timestamp();
        frame.outgoingSeq = outgoingSeq++;
        frame.incomingSeq = incomingSeq;
        frame.type = iax::FrameType::Iax;
        frame.subclass = quint8(iax::IaxSubclass::Hangup);
        sendFullFrame(frame, false);
    }
    retransmitTimer.stop();
    lagTimer.stop();
    registrationTimer.stop();
    statsTimer.stop();
    pendingFrames.clear();
    socket.close();
    active = false;
    registered = false;
    registrationSourceCall = 0;
    registrationDestCall = 0;
    registrationOutgoingSeq = 0;
    registrationIncomingSeq = 0;
    qualifySourceCall = 0;
    qualifyDestCall = 0;
    qualifyOutgoingSeq = 0;
    qualifyIncomingSeq = 0;
    activeCallSourceCall = 0;
    activeCallConnected = false;
    purpose = SessionPurpose::None;
    emit connectedChanged(false);
    emit registrationChanged(false);
    emitStats();
}

void IaxClientSession::sendPayload(const QByteArray &payload, bool reliable)
{
    if (!active || destCall == 0) {
        emit errorOccurred(QStringLiteral("IAX session is not established"));
        return;
    }

    iax::Frame frame;
    frame.sourceCall = sourceCall;
    frame.destCall = destCall;
    frame.timestamp = timestamp();
    frame.outgoingSeq = outgoingSeq++;
    frame.incomingSeq = incomingSeq;
    frame.type = iax::FrameType::Text;
    frame.subclass = 0;
    frame.payload = encodeApplicationPayload(payload);
    // The peer accepts full frames only in sequence order: one that is never
    // retransmitted stalls every later frame (the peer sends VNAK and stops
    // acknowledging). So every full frame is tracked, whatever "reliable" says.
    Q_UNUSED(reliable)
    sendFullFrame(frame, true);
    stats.textFramesTx++;
}

void IaxClientSession::sendVoice(const QByteArray &payload, quint32 durationMs)
{
    if (!active || !activeCallConnected || destCall == 0 || currentVoiceFormat == 0 || payload.isEmpty()) {
        return;
    }
    if (durationMs == 0) {
        durationMs = 20;
    }

    // Voice timestamps step by the audio's duration, so the far end's jitter
    // buffer sees an even stream even though sound cards deliver audio in
    // bursts. They follow the clock again only after a real pause (between
    // transmissions) or a large drift. They never go backwards.
    static constexpr qint64 pauseMs = 250;
    static constexpr qint32 maxDriftMs = 500;
    const quint32 now = timestamp();
    quint32 ts = now;
    if (voiceTxStarted) {
        const quint32 predicted = lastVoiceTxTs + lastVoiceTxDuration;
        const bool paused = voiceTxClock.isValid() && voiceTxClock.elapsed() > pauseMs;
        const bool drifted = qAbs(qint32(now - predicted)) > maxDriftMs;
        if ((paused || drifted) && qint32(now - predicted) > 0) {
            ts = now;
            stats.voiceTxResyncs++;
        } else {
            ts = predicted;
        }
        if (qint32(ts - lastVoiceTxTs) <= 0) {
            ts = lastVoiceTxTs + 1;
        }
    }
    voiceTxClock.start();

    const quint16 callNumber = activeCallSourceCall != 0 ? activeCallSourceCall : sourceCall;
    const bool needFullFrame = !voiceTxStarted ||
                               lastVoiceTxFormat != currentVoiceFormat ||
                               (ts & 0xffff0000u) != (lastFullVoiceTxTs & 0xffff0000u);
    if (needFullFrame) {
        iax::Frame frame;
        frame.sourceCall = callNumber;
        frame.destCall = destCall;
        frame.timestamp = ts;
        frame.outgoingSeq = outgoingSeq++;
        frame.incomingSeq = incomingSeq;
        frame.type = iax::FrameType::Voice;
        frame.subclass = iax::compressVoiceSubclass(currentVoiceFormat);
        frame.payload = iax::voicePayloadWireOrder(currentVoiceFormat, payload);
        sendFullFrame(frame, true);
        lastFullVoiceTxTs = ts;
        lastVoiceTxFormat = currentVoiceFormat;
    } else {
        socket.writeDatagram(iax::encodeMiniFrame(callNumber, quint16(ts & 0xffff),
                                                  iax::voicePayloadWireOrder(currentVoiceFormat, payload)),
                             remoteAddress, remotePort);
        stats.miniFramesTx++;
    }
    voiceTxStarted = true;
    lastVoiceTxTs = ts;
    lastVoiceTxDuration = durationMs;
    stats.voiceFramesTx++;
}

quint64 IaxClientSession::voiceFormat() const
{
    return currentVoiceFormat;
}

void IaxClientSession::setVoiceFormatPreference(const QList<quint64> &preference)
{
    voicePreference = preference.isEmpty() ? iax::defaultVoicePreference() : preference;
}

void IaxClientSession::setVoiceFormat(quint64 format)
{
    if (currentVoiceFormat == format) {
        return;
    }
    currentVoiceFormat = format;
    voiceTxStarted = false;
    emit debugMessage(QStringLiteral("IAX audio format: %1").arg(iax::voiceFormatName(format)));
    emit voiceFormatChanged(format);
}

void IaxClientSession::resetVoiceState()
{
    voiceTxStarted = false;
    voiceTxClock.invalidate();
    lastVoiceTxTs = 0;
    lastFullVoiceTxTs = 0;
    lastVoiceTxFormat = 0;
    lastVoiceTxDuration = 20;
    haveVoiceRxTs = false;
    lastVoiceRxTs = 0;
    lastVoiceRxDuration = 20;
    voiceRxFormat = 0;
    directOfferedFormat = 0;
    directOfferedCapability = 0;
    setVoiceFormat(0);
}

void IaxClientSession::handleVoiceFrame(const QByteArray &payload, quint64 format, quint32 fullTimestamp)
{
    if (payload.isEmpty() || format == 0) {
        return;
    }
    if (haveVoiceRxTs) {
        const qint32 delta = qint32(fullTimestamp - lastVoiceRxTs);
        if (delta <= 0) {
            // Older than a frame already played: too late to use.
            stats.voiceLateRx++;
            return;
        }
        const quint32 step = qMax<quint32>(1, lastVoiceRxDuration);
        if (quint32(delta) >= 2 * step && quint32(delta) < 1000) {
            stats.voiceGapsRx += quint32(delta) / step - 1;
        }
    }
    haveVoiceRxTs = true;
    lastVoiceRxTs = fullTimestamp;
    lastVoiceRxDuration = iax::voicePayloadDurationMs(format, payload.size());
    stats.voiceFramesRx++;
    emit voiceReceived(iax::voicePayloadWireOrder(format, payload), format, fullTimestamp);
}

void IaxClientSession::readPendingDatagrams()
{
    readDrainQueued = false;

    int processed = 0;
    while (socket.hasPendingDatagrams()) {
        if (processed >= maxDatagramsPerReadPass) {
            if (!readDrainQueued) {
                readDrainQueued = true;
                QMetaObject::invokeMethod(this, &IaxClientSession::readPendingDatagrams, Qt::QueuedConnection);
            }
            return;
        }
        processed++;

        QByteArray packet;
        packet.resize(int(socket.pendingDatagramSize()));
        QHostAddress sender;
        quint16 senderPort = 0;
        socket.readDatagram(packet.data(), packet.size(), &sender, &senderPort);

        iax::Frame frame;
        if (!iax::decodeFrame(packet, &frame)) {
            stats.invalidIaxFrames++;
            emit debugMessage(QStringLiteral("Invalid IAX frame received"));
            continue;
        }
        if (!isOurFrame(frame, sender, senderPort)) {
            continue;
        }

        if (frame.kind == iax::FrameKind::Mini) {
            // Mini frames are voice in the format of the last full voice
            // frame, with the low 16 bits of its timestamp.
            stats.miniFramesRx++;
            if (!activeCallConnected || frame.sourceCall != destCall || voiceRxFormat == 0 || !haveVoiceRxTs) {
                continue;
            }
            quint32 ts = (lastVoiceRxTs & 0xffff0000u) | (frame.timestamp & 0xffffu);
            if (qint32(ts - lastVoiceRxTs) < -0x8000) {
                ts += 0x10000; // wrapped before the next full voice frame arrived
            }
            handleVoiceFrame(frame.payload, voiceRxFormat, ts);
            continue;
        }

        stats.fullFramesRx++;
        const bool isAckFrame = frame.type == iax::FrameType::Iax &&
                                frame.subclass == quint8(iax::IaxSubclass::Ack);
        // ACK, VNAK and INVAL carry a sequence number but do not consume one.
        const bool isUnsequenced = frame.type == iax::FrameType::Iax &&
                                   (frame.subclass == quint8(iax::IaxSubclass::Ack) ||
                                    frame.subclass == quint8(iax::IaxSubclass::Vnak) ||
                                    frame.subclass == quint8(iax::IaxSubclass::Inval));
        if (isCallFrame(frame) && !isUnsequenced) {
            if (haveExpectedIncomingSeq && frame.outgoingSeq != expectedIncomingSeq) {
                // Full frames must be handled strictly in order, as Asterisk
                // does. A frame we already have is a retransmit: ACK it again
                // and drop it. A frame ahead of a gap is dropped and VNAKed;
                // the peer then resends from the missing one.
                const quint16 replySource = activeCallSourceCall != 0 ? activeCallSourceCall : sourceCall;
                acknowledgePendingFrames(frame.destCall, frame.incomingSeq);
                if (quint8(expectedIncomingSeq - frame.outgoingSeq) < 128) {
                    stats.duplicateFramesRx++;
                    sendAck(frame, replySource);
                } else {
                    stats.oSeqnoGaps++;
                    sendVnak(frame, replySource);
                }
                continue;
            }
            expectedIncomingSeq = quint8(frame.outgoingSeq + 1);
            haveExpectedIncomingSeq = true;
        }

        const int ackedFrames = acknowledgePendingFrames(frame.destCall, frame.incomingSeq);
        if (ackedFrames > 0) {
            stats.acksRx += quint32(ackedFrames);
        }

        if (isAckFrame) {
            continue;
        }

        // VNAK: the peer lost a frame and is waiting for it; its incoming
        // sequence number is the first frame it still needs.
        if (frame.type == iax::FrameType::Iax &&
            frame.subclass == quint8(iax::IaxSubclass::Vnak)) {
            retransmitFrom(frame.destCall, frame.incomingSeq);
            continue;
        }

        // INVAL: the peer no longer has this call.
        if (frame.type == iax::FrameType::Iax &&
            frame.subclass == quint8(iax::IaxSubclass::Inval)) {
            if (purpose == SessionPurpose::OutboundCall) {
                if (activeCallConnected && frame.destCall == sourceCall) {
                    emit errorOccurred(QStringLiteral("The wfshare station ended the call"));
                    disconnectFromServer();
                    return;
                }
            } else if (activeCallSourceCall != 0 && frame.destCall == activeCallSourceCall) {
                endDeadCall();
            }
            continue;
        }

        if (purpose == SessionPurpose::DirectServer) {
            if (frame.type == iax::FrameType::Iax &&
                frame.subclass == quint8(iax::IaxSubclass::AuthRep)) {
                const auto elements = iax::decodeInformationElements(frame.payload);
                const QByteArray digest = elements.value(iax::InformationElement::Md5Result);
                incomingSeq = quint8(frame.outgoingSeq + 1);
                sendAck(frame);
                bool authenticated = false;
                for (const QString &candidate : directPasswords) {
                    const QByteArray expected = QCryptographicHash::hash(directChallenge + candidate.toUtf8(),
                                                                          QCryptographicHash::Md5).toHex();
                    if (digest.compare(expected, Qt::CaseInsensitive) == 0) {
                        authenticated = true;
                        break;
                    }
                }
                if (!authenticated) {
                    sendReject(frame, QStringLiteral("Authentication failed"), causeRejected, sender, senderPort);
                    emit debugMessage(QStringLiteral("IAX direct authentication failed for %1").arg(username));
                    clearActiveCallState();
                    continue;
                }

                acceptAuthenticatedDirectCall(frame);
                continue;
            }

            // Before the password is checked, a caller may only hang up.
            if (!activeCallConnected && !(frame.type == iax::FrameType::Iax &&
                                          frame.subclass == quint8(iax::IaxSubclass::Hangup))) {
                continue;
            }
        }

        if (purpose == SessionPurpose::Registration &&
            frame.type == iax::FrameType::Iax &&
            frame.subclass == quint8(iax::IaxSubclass::New)) {
            emit debugMessage(QStringLiteral("IAX incoming NEW received during station registration"));
            if (activeCallSourceCall != 0 && frame.sourceCall == destCall) {
                continue; // a late copy of the current call's NEW
            }
            if (isStationBusy()) {
                rejectBusy(frame, sender, senderPort);
                continue;
            }
            acceptIncomingCall(frame);
            continue;
        }

        if (frame.type == iax::FrameType::Iax &&
            (frame.subclass == quint8(iax::IaxSubclass::Ping) ||
             frame.subclass == quint8(iax::IaxSubclass::Poke) ||
             frame.subclass == quint8(iax::IaxSubclass::LagRq) ||
             frame.subclass == quint8(iax::IaxSubclass::LagRp))) {
            if (frame.subclass == quint8(iax::IaxSubclass::Poke) && frame.destCall == 0) {
                sendPokeReply(frame);
                emit debugMessage(QStringLiteral("IAX PONG sent for POKE"));
                continue;
            }

            const bool isRegistrationMaintenance = purpose == SessionPurpose::Registration &&
                                                   registrationSourceCall != 0 &&
                                                   frame.destCall == registrationSourceCall;
            const bool isQualifyMaintenance = purpose == SessionPurpose::Registration &&
                                              qualifySourceCall != 0 &&
                                              frame.destCall == qualifySourceCall;
            if (isRegistrationMaintenance) {
                registrationIncomingSeq = quint8(frame.outgoingSeq + 1);
                sendRegistrationAck(frame);
                if (frame.subclass == quint8(iax::IaxSubclass::LagRp)) {
                    stats.lagMs = timestamp() >= frame.timestamp ? timestamp() - frame.timestamp : 0;
                } else {
                    sendRegistrationMaintenanceReply(frame,
                                                     frame.subclass == quint8(iax::IaxSubclass::LagRq) ?
                                                         iax::IaxSubclass::LagRp :
                                                         iax::IaxSubclass::Pong);
                }
            } else if (isQualifyMaintenance) {
                qualifyDestCall = frame.sourceCall;
                qualifyIncomingSeq = quint8(frame.outgoingSeq + 1);

                iax::Frame ack;
                ack.sourceCall = qualifySourceCall;
                ack.destCall = frame.sourceCall;
                ack.timestamp = frame.timestamp;
                ack.outgoingSeq = qualifyOutgoingSeq;
                ack.incomingSeq = qualifyIncomingSeq;
                ack.type = iax::FrameType::Iax;
                ack.subclass = quint8(iax::IaxSubclass::Ack);
                sendFullFrame(ack, false);

                if (frame.subclass == quint8(iax::IaxSubclass::LagRp)) {
                    stats.lagMs = timestamp() >= frame.timestamp ? timestamp() - frame.timestamp : 0;
                } else {
                    iax::Frame reply;
                    reply.sourceCall = qualifySourceCall;
                    reply.destCall = frame.sourceCall;
                    reply.timestamp = frame.timestamp;
                    reply.outgoingSeq = qualifyOutgoingSeq++;
                    reply.incomingSeq = qualifyIncomingSeq;
                    reply.type = iax::FrameType::Iax;
                    reply.subclass = frame.subclass == quint8(iax::IaxSubclass::LagRq) ?
                                         quint8(iax::IaxSubclass::LagRp) :
                                         quint8(iax::IaxSubclass::Pong);
                    sendFullFrame(reply, false);
                }
            } else {
                incomingSeq = quint8(frame.outgoingSeq + 1);
                sendAck(frame);
                if (frame.subclass == quint8(iax::IaxSubclass::LagRp)) {
                    stats.lagMs = timestamp() >= frame.timestamp ? timestamp() - frame.timestamp : 0;
                } else {
                    sendMaintenanceReply(frame,
                                         frame.subclass == quint8(iax::IaxSubclass::LagRq) ?
                                             iax::IaxSubclass::LagRp :
                                             iax::IaxSubclass::Pong);
                }
            }
            emit debugMessage(QStringLiteral("IAX maintenance reply sent for subclass %1").arg(frame.subclass));
            continue;
        }

        const bool isRegistrationFrame =
            purpose == SessionPurpose::Registration &&
            frame.type == iax::FrameType::Iax &&
            (frame.destCall == registrationSourceCall ||
             frame.subclass == quint8(iax::IaxSubclass::CallToken) ||
             frame.subclass == quint8(iax::IaxSubclass::RegAuth) ||
             frame.subclass == quint8(iax::IaxSubclass::RegAck) ||
             frame.subclass == quint8(iax::IaxSubclass::RegRej));

        if (isRegistrationFrame) {
            registrationDestCall = frame.sourceCall;
            registrationIncomingSeq = quint8(frame.outgoingSeq + 1);
            sendRegistrationAck(frame);

            if (frame.subclass == quint8(iax::IaxSubclass::CallToken)) {
                const auto elements = iax::decodeInformationElements(frame.payload);
                callToken = elements.value(iax::InformationElement::CallToken);
                dropPendingFrames(registrationSourceCall);
                registrationSourceCall = nextSourceCall();
                registrationDestCall = 0;
                registrationOutgoingSeq = 0;
                registrationIncomingSeq = 0;
                if (!activeCallConnected) {
                    sourceCall = registrationSourceCall;
                    startedAt = QDateTime::currentDateTimeUtc();
                }
                emit debugMessage(QStringLiteral("IAX CALLTOKEN received, retrying REGREQ"));
                sendRegisterRequest();
            } else if (frame.subclass == quint8(iax::IaxSubclass::RegAuth)) {
                emit debugMessage(QStringLiteral("IAX REGAUTH received"));
                sendRegisterRequest(&frame);
            } else if (frame.subclass == quint8(iax::IaxSubclass::RegAck)) {
                // Not the current call's frames: they may still need resending.
                dropPendingFrames(registrationSourceCall);
                registered = true;
                const quint16 refresh = iax::informationElementUShort(iax::decodeInformationElements(frame.payload),
                                                                       iax::InformationElement::Refresh);
                if (refresh > 0) {
                    registrationRefreshSeconds = refresh;
                }
                registrationTimer.start(qMax(1000, int(registrationRefreshSeconds) * 800));
                emit registrationChanged(true);
                emit debugMessage(QStringLiteral("IAX REGACK received"));
            } else if (frame.subclass == quint8(iax::IaxSubclass::RegRej)) {
                emit errorOccurred(rejectReason(frame));
                disconnectFromServer();
                return;
            }
            continue;
        }

        if (purpose == SessionPurpose::Registration &&
            frame.type == iax::FrameType::Iax &&
            frame.subclass == quint8(iax::IaxSubclass::Hangup)) {
            const bool isActiveCallHangup = activeCallSourceCall != 0 &&
                                            frame.destCall == activeCallSourceCall;
            const bool isRegistrationHangup = registrationSourceCall != 0 &&
                                              frame.destCall == registrationSourceCall;
            const bool isQualifyHangup = qualifySourceCall != 0 &&
                                         frame.destCall == qualifySourceCall;

            if (isActiveCallHangup) {
                incomingSeq = quint8(frame.outgoingSeq + 1);
                sendAck(frame, activeCallSourceCall);
                if (activeCallConnected) {
                    emit connectedChanged(false);
                }
                clearActiveCallState();
                emit debugMessage(QStringLiteral("IAX wfshare call hung up"));
                return;
            }

            if (!isRegistrationHangup) {
                sendStatelessReply(frame, iax::IaxSubclass::Ack, QByteArray(), sender, senderPort);
                if (isQualifyHangup) {
                    qualifySourceCall = 0;
                    qualifyDestCall = 0;
                    qualifyOutgoingSeq = 0;
                    qualifyIncomingSeq = 0;
                }
                emit debugMessage(QStringLiteral("IAX ignored stale wfshare call hangup"));
                return;
            }
        }

        // From here on, a registered station only handles its current call.
        if (purpose == SessionPurpose::Registration &&
            (activeCallSourceCall == 0 || frame.destCall != activeCallSourceCall)) {
            continue;
        }

        const quint16 replySourceCall =
            (purpose == SessionPurpose::Registration && activeCallSourceCall != 0 &&
             frame.destCall == activeCallSourceCall) ?
                activeCallSourceCall :
                sourceCall;
        destCall = frame.sourceCall;
        incomingSeq = quint8(frame.outgoingSeq + 1);
        sendAck(frame, replySourceCall);

        if (frame.type == iax::FrameType::Iax && frame.subclass == quint8(iax::IaxSubclass::CallToken)) {
            const auto elements = iax::decodeInformationElements(frame.payload);
            callToken = elements.value(iax::InformationElement::CallToken);
            emit debugMessage(purpose == SessionPurpose::Registration
                              ? QStringLiteral("IAX CALLTOKEN received, retrying REGREQ")
                              : QStringLiteral("IAX CALLTOKEN received, retrying NEW"));
            pendingFrames.clear();
            if (purpose == SessionPurpose::Registration) {
                sourceCall = nextSourceCall();
                registrationSourceCall = sourceCall;
                activeCallSourceCall = 0;
                activeCallConnected = false;
                startedAt = QDateTime::currentDateTimeUtc();
            } else {
                sourceCall = nextSourceCall();
                startedAt = QDateTime::currentDateTimeUtc();
            }
            destCall = 0;
            outgoingSeq = 0;
            incomingSeq = 0;
            haveExpectedIncomingSeq = false;
            if (purpose == SessionPurpose::Registration) {
                sendRegisterRequest();
            } else {
                sendNew();
            }
        } else if (frame.type == iax::FrameType::Iax && frame.subclass == quint8(iax::IaxSubclass::AuthReq)) {
            sendAuthReply(frame);
        } else if (frame.type == iax::FrameType::Iax && frame.subclass == quint8(iax::IaxSubclass::RegAuth)) {
            emit debugMessage(QStringLiteral("IAX REGAUTH received"));
            sendRegisterRequest(&frame);
        } else if (frame.type == iax::FrameType::Iax && frame.subclass == quint8(iax::IaxSubclass::RegAck)) {
            pendingFrames.clear();
            registered = true;
            const quint16 refresh = iax::informationElementUShort(iax::decodeInformationElements(frame.payload),
                                                                   iax::InformationElement::Refresh);
            if (refresh > 0) {
                registrationRefreshSeconds = refresh;
            }
            registrationTimer.start(qMax(1000, int(registrationRefreshSeconds) * 800));
            emit registrationChanged(true);
            emit debugMessage(QStringLiteral("IAX REGACK received"));
        } else if (frame.type == iax::FrameType::Iax && frame.subclass == quint8(iax::IaxSubclass::Accept)) {
            pendingFrames.clear();
            emit debugMessage(QStringLiteral("IAX ACCEPT received"));
            quint64 format = iax::informationElementFormat(iax::decodeInformationElements(frame.payload),
                                                           iax::InformationElement::Format2,
                                                           iax::InformationElement::Format);
            if (format == 0) {
                format = iax::FormatUlaw; // IAX default when ACCEPT names none
            }
            if (!voicePreference.contains(format)) {
                emit errorOccurred(QStringLiteral("The server chose an audio format wfview does not support (%1)")
                                       .arg(iax::voiceFormatName(format)));
                disconnectFromServer();
                return;
            }
            setVoiceFormat(format);
        } else if (frame.type == iax::FrameType::Control && frame.subclass == controlAnswer) {
            pendingFrames.clear();
            markConnectedCall();
            emit connectedChanged(true);
            emit debugMessage(QStringLiteral("IAX ANSWER received"));
        } else if (frame.type == iax::FrameType::Control && !activeCallConnected &&
                   (frame.subclass == controlBusy || frame.subclass == controlCongestion)) {
            // How Asterisk reports a call it could not put through.
            emit errorOccurred(frame.subclass == controlBusy ?
                                   stationBusyMessage() :
                                   QStringLiteral("The wfshare station could not be reached"));
            disconnectFromServer();
            return;
        } else if (frame.type == iax::FrameType::Iax &&
                   (frame.subclass == quint8(iax::IaxSubclass::Reject) ||
                    frame.subclass == quint8(iax::IaxSubclass::Hangup) ||
                    frame.subclass == quint8(iax::IaxSubclass::RegRej))) {
            if (purpose == SessionPurpose::DirectServer &&
                frame.subclass == quint8(iax::IaxSubclass::Hangup)) {
                if (activeCallConnected) {
                    emit connectedChanged(false);
                }
                clearActiveCallState();
                emit debugMessage(QStringLiteral("IAX direct wfshare call hung up"));
                return;
            }
            emit errorOccurred(rejectReason(frame));
            disconnectFromServer();
            return;
        } else if (frame.type == iax::FrameType::Text) {
            QByteArray decoded;
            if (decodeApplicationPayload(frame.payload, &decoded)) {
                stats.textFramesRx++;
                emit payloadReceived(decoded);
            } else {
                emit debugMessage(QStringLiteral("IAX text frame ignored because it is not wfshare data"));
            }
        } else if (frame.type == iax::FrameType::Voice && activeCallConnected) {
            const quint64 format = iax::uncompressVoiceSubclass(frame.subclass);
            if (format != voiceRxFormat) {
                emit debugMessage(QStringLiteral("IAX receiving audio as %1").arg(iax::voiceFormatName(format)));
            }
            voiceRxFormat = format;
            // A full frame sets the timestamp base for the mini frames after it.
            if (haveVoiceRxTs && qint32(frame.timestamp - lastVoiceRxTs) <= 0) {
                lastVoiceRxTs = frame.timestamp - 1;
            }
            handleVoiceFrame(frame.payload, format, frame.timestamp);
        }
    }
}

void IaxClientSession::retransmitDueFrames()
{
    const QDateTime now = QDateTime::currentDateTimeUtc();
    for (auto it = pendingFrames.begin(); it != pendingFrames.end();) {
        if (it.value().lastSent.msecsTo(now) < retransmitMs) {
            ++it;
            continue;
        }
        if (it.value().retries >= maxRetries) {
            const quint16 callNumber = quint16((it.key() >> 8) & 0x7fff);
            if (purpose == SessionPurpose::OutboundCall) {
                retransmitTimer.stop();
                pendingFrames.clear();
                emit errorOccurred(QStringLiteral("IAX frame retransmit limit reached"));
            } else if (activeCallSourceCall != 0 && callNumber == activeCallSourceCall) {
                // A station goes on serving: free it for the next caller.
                endDeadCall();
            } else {
                dropPendingFrames(callNumber);
                if (registered) {
                    registered = false;
                    emit registrationChanged(false);
                }
                emit errorOccurred(QStringLiteral("The wfshare server is not answering; trying again shortly"));
            }
            return;
        }
        socket.writeDatagram(it.value().packet, remoteAddress, remotePort);
        it.value().lastSent = now;
        it.value().retries++;
        stats.retries++;
        ++it;
    }
}

void IaxClientSession::sendFullFrame(iax::Frame frame, bool trackForRetransmit)
{
    const QByteArray packet = iax::encodeFullFrame(frame);
    socket.writeDatagram(packet, remoteAddress, remotePort);
    stats.fullFramesTx++;
    if (trackForRetransmit) {
        pendingFrames.insert(pendingFrameKey(frame.sourceCall, frame.outgoingSeq),
                             PendingFrame{packet, QDateTime::currentDateTimeUtc(), 0});
    }
}

void IaxClientSession::sendAck(const iax::Frame &frame, quint16 sourceCallOverride)
{
    iax::Frame ack;
    ack.sourceCall = sourceCallOverride == 0 ? sourceCall : sourceCallOverride;
    ack.destCall = frame.sourceCall;
    ack.timestamp = frame.timestamp;
    ack.outgoingSeq = outgoingSeq;
    ack.incomingSeq = incomingSeq;
    ack.type = iax::FrameType::Iax;
    ack.subclass = quint8(iax::IaxSubclass::Ack);
    sendFullFrame(ack, false);
}

void IaxClientSession::sendRegistrationAck(const iax::Frame &frame)
{
    iax::Frame ack;
    ack.sourceCall = registrationSourceCall;
    ack.destCall = frame.sourceCall;
    ack.timestamp = frame.timestamp;
    ack.outgoingSeq = registrationOutgoingSeq;
    ack.incomingSeq = registrationIncomingSeq;
    ack.type = iax::FrameType::Iax;
    ack.subclass = quint8(iax::IaxSubclass::Ack);
    sendFullFrame(ack, false);
}

void IaxClientSession::sendPokeReply(const iax::Frame &request)
{
    const bool trackQualifyCall = purpose == SessionPurpose::Registration;
    if (trackQualifyCall) {
        qualifySourceCall = nextSourceCall();
        qualifyDestCall = request.sourceCall;
        qualifyOutgoingSeq = 0;
        qualifyIncomingSeq = quint8(request.outgoingSeq + 1);
    }

    iax::Frame reply;
    reply.sourceCall = trackQualifyCall ? qualifySourceCall : nextSourceCall();
    reply.destCall = request.sourceCall;
    reply.timestamp = request.timestamp;
    reply.outgoingSeq = trackQualifyCall ? qualifyOutgoingSeq++ : 0;
    reply.incomingSeq = trackQualifyCall ? qualifyIncomingSeq : quint8(request.outgoingSeq + 1);
    reply.type = iax::FrameType::Iax;
    reply.subclass = quint8(iax::IaxSubclass::Pong);
    sendFullFrame(reply, false);
}

void IaxClientSession::sendMaintenanceReply(const iax::Frame &request, iax::IaxSubclass subclass,
                                            quint16 sourceCallOverride)
{
    iax::Frame reply;
    reply.sourceCall = sourceCallOverride == 0 ? sourceCall : sourceCallOverride;
    reply.destCall = request.sourceCall;
    reply.timestamp = request.timestamp;
    reply.outgoingSeq = outgoingSeq++;
    reply.incomingSeq = incomingSeq;
    reply.type = iax::FrameType::Iax;
    reply.subclass = quint8(subclass);
    sendFullFrame(reply, true);
}

void IaxClientSession::sendRegistrationMaintenanceReply(const iax::Frame &request, iax::IaxSubclass subclass)
{
    iax::Frame reply;
    reply.sourceCall = registrationSourceCall;
    reply.destCall = request.sourceCall;
    reply.timestamp = request.timestamp;
    reply.outgoingSeq = registrationOutgoingSeq++;
    reply.incomingSeq = registrationIncomingSeq;
    reply.type = iax::FrameType::Iax;
    reply.subclass = quint8(subclass);
    sendFullFrame(reply, false);
}

QByteArray IaxClientSession::encodeApplicationPayload(const QByteArray &payload) const
{
    return QByteArray(applicationPayloadPrefix) + payload.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
}

bool IaxClientSession::decodeApplicationPayload(const QByteArray &payload, QByteArray *decoded) const
{
    if (!payload.startsWith(applicationPayloadPrefix) || decoded == nullptr) {
        return false;
    }

    *decoded = QByteArray::fromBase64(payload.mid(int(strlen(applicationPayloadPrefix))),
                                      QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
    return !decoded->isEmpty();
}

void IaxClientSession::sendNew()
{
    iax::Frame frame;
    frame.sourceCall = sourceCall;
    frame.timestamp = timestamp();
    frame.outgoingSeq = outgoingSeq++;
    frame.incomingSeq = incomingSeq;
    frame.type = iax::FrameType::Iax;
    frame.subclass = quint8(iax::IaxSubclass::New);
    frame.payload = callInformationElements();
    sendFullFrame(frame, true);
}

void IaxClientSession::sendAuthReply(const iax::Frame &request)
{
    const auto elements = iax::decodeInformationElements(request.payload);
    const quint16 authMethods = iax::informationElementUShort(elements, iax::InformationElement::AuthMethods);
    const QString challenge = iax::informationElementString(elements, iax::InformationElement::Challenge);

    if ((authMethods & iax::AuthMd5) == 0 || challenge.isEmpty()) {
        emit errorOccurred(QStringLiteral("IAX server did not offer MD5 challenge authentication"));
        return;
    }

    const QByteArray digest = QCryptographicHash::hash((challenge + password).toUtf8(), QCryptographicHash::Md5).toHex();

    iax::Frame frame;
    frame.sourceCall = sourceCall;
    frame.destCall = destCall;
    frame.timestamp = timestamp();
    frame.outgoingSeq = outgoingSeq++;
    frame.incomingSeq = incomingSeq;
    frame.type = iax::FrameType::Iax;
    frame.subclass = quint8(iax::IaxSubclass::AuthRep);
    frame.payload = iax::encodeInformationElementString(iax::InformationElement::Username, username) +
                    iax::encodeInformationElement(iax::InformationElement::Md5Result, digest);
    sendFullFrame(frame, true);
    emit debugMessage(QStringLiteral("IAX AUTHREP sent using MD5 challenge"));
}

void IaxClientSession::sendRegisterRequest(const iax::Frame *authRequest)
{
    QByteArray payload;
    payload += iax::encodeInformationElementString(iax::InformationElement::Username, username);
    payload += iax::encodeInformationElementUShort(iax::InformationElement::Refresh, registrationRefreshSeconds);
    payload += iax::encodeInformationElement(iax::InformationElement::CallToken, callToken);

    if (authRequest != nullptr) {
        const auto elements = iax::decodeInformationElements(authRequest->payload);
        const quint16 authMethods = iax::informationElementUShort(elements, iax::InformationElement::AuthMethods);
        const QString challenge = iax::informationElementString(elements, iax::InformationElement::Challenge);
        if ((authMethods & iax::AuthMd5) == 0 || challenge.isEmpty()) {
            emit errorOccurred(QStringLiteral("IAX registrar did not offer MD5 challenge authentication"));
            return;
        }

        const QByteArray digest = QCryptographicHash::hash((challenge + password).toUtf8(),
                                                           QCryptographicHash::Md5).toHex();
        payload += iax::encodeInformationElement(iax::InformationElement::Md5Result, digest);
    }

    const bool registrationMode = purpose == SessionPurpose::Registration;

    iax::Frame frame;
    frame.sourceCall = registrationMode ? registrationSourceCall : sourceCall;
    frame.destCall = registrationMode ? registrationDestCall : destCall;
    frame.timestamp = timestamp();
    frame.outgoingSeq = registrationMode ? registrationOutgoingSeq++ : outgoingSeq++;
    frame.incomingSeq = registrationMode ? registrationIncomingSeq : incomingSeq;
    frame.type = iax::FrameType::Iax;
    frame.subclass = quint8(iax::IaxSubclass::RegReq);
    frame.payload = payload;
    sendFullFrame(frame, !(registrationMode && activeCallConnected));
    emit debugMessage(authRequest == nullptr
                      ? QStringLiteral("IAX REGREQ sent")
                      : QStringLiteral("IAX authenticated REGREQ sent using MD5 challenge"));
}

void IaxClientSession::sendDirectAuthRequest(const iax::Frame &request)
{
    directChallenge = QByteArray::number(QRandomGenerator::global()->generate() & 0x7fffffff);

    iax::Frame frame;
    frame.sourceCall = sourceCall;
    frame.destCall = request.sourceCall;
    frame.timestamp = timestamp();
    frame.outgoingSeq = outgoingSeq++;
    frame.incomingSeq = incomingSeq;
    frame.type = iax::FrameType::Iax;
    frame.subclass = quint8(iax::IaxSubclass::AuthReq);
    frame.payload = iax::encodeInformationElementUShort(iax::InformationElement::AuthMethods, iax::AuthMd5) +
                    iax::encodeInformationElement(iax::InformationElement::Challenge, directChallenge) +
                    iax::encodeInformationElementString(iax::InformationElement::Username, username);
    sendFullFrame(frame, false);
    emit debugMessage(QStringLiteral("IAX direct AUTHREQ sent for %1").arg(username));
}

void IaxClientSession::acceptAuthenticatedDirectCall(const iax::Frame &request)
{
    const quint64 format = iax::chooseVoiceFormat(directOfferedFormat, directOfferedCapability, voicePreference);
    if (format == 0) {
        sendReject(request, QStringLiteral("No common audio format"), causeNoCommonFormat, remoteAddress, remotePort);
        emit debugMessage(QStringLiteral("IAX direct call rejected: no common audio format (offered 0x%1)")
                              .arg(directOfferedCapability, 0, 16));
        clearActiveCallState();
        return;
    }
    resetVoiceState();
    markConnectedCall();
    setVoiceFormat(format);

    iax::Frame accept;
    accept.sourceCall = sourceCall;
    accept.destCall = destCall;
    accept.timestamp = timestamp();
    accept.outgoingSeq = outgoingSeq++;
    accept.incomingSeq = incomingSeq;
    accept.type = iax::FrameType::Iax;
    accept.subclass = quint8(iax::IaxSubclass::Accept);
    accept.payload = acceptInformationElements();
    sendFullFrame(accept, true);

    iax::Frame answer;
    answer.sourceCall = sourceCall;
    answer.destCall = destCall;
    answer.timestamp = timestamp();
    answer.outgoingSeq = outgoingSeq++;
    answer.incomingSeq = incomingSeq;
    answer.type = iax::FrameType::Control;
    answer.subclass = controlAnswer;
    sendFullFrame(answer, true);

    emit connectedChanged(true);
    emit debugMessage(QStringLiteral("IAX direct wfshare call accepted for %1").arg(username));
}

void IaxClientSession::sendStatelessReply(const iax::Frame &request, iax::IaxSubclass subclass,
                                          const QByteArray &payload, const QHostAddress &address, quint16 port)
{
    // Everything comes from the request, so a call in progress is not touched.
    iax::Frame reply;
    reply.sourceCall = request.destCall != 0 ? request.destCall : nextSourceCall();
    reply.destCall = request.sourceCall;
    reply.timestamp = request.timestamp;
    reply.outgoingSeq = request.incomingSeq;
    reply.incomingSeq = quint8(request.outgoingSeq + 1);
    reply.type = iax::FrameType::Iax;
    reply.subclass = quint8(subclass);
    reply.payload = payload;
    socket.writeDatagram(iax::encodeFullFrame(reply), address, port);
    stats.fullFramesTx++;
}

void IaxClientSession::sendReject(const iax::Frame &request, const QString &cause, quint8 causeCode,
                                  const QHostAddress &address, quint16 port)
{
    sendStatelessReply(request, iax::IaxSubclass::Reject,
                       iax::encodeInformationElementString(iax::InformationElement::Cause, cause) +
                       iax::encodeInformationElement(iax::InformationElement::CauseCode,
                                                     QByteArray(1, char(causeCode))),
                       address, port);
}

void IaxClientSession::rejectBusy(const iax::Frame &request, const QHostAddress &address, quint16 port)
{
    sendReject(request, QStringLiteral("Station is busy"), causeUserBusy, address, port);
    emit debugMessage(QStringLiteral("IAX second caller refused, the station is busy"));
}

bool IaxClientSession::isStationBusy() const
{
    // One call at a time for now. This is the only place that decides it:
    // serving several listeners at once needs per-call state (numbers,
    // sequences, pending frames, voice) and a caller lookup in isOurFrame().
    if (activeCallSourceCall == 0) {
        return false;
    }
    // A caller that never finishes logging in does not hold the station.
    return activeCallConnected || loginClock.elapsed() < loginTimeoutMs;
}

bool IaxClientSession::isOurFrame(const iax::Frame &frame, const QHostAddress &sender, quint16 senderPort)
{
    const bool full = frame.kind == iax::FrameKind::Full;
    const bool fromRemote = senderPort == remotePort &&
                            sender.isEqual(remoteAddress, QHostAddress::TolerantConversion);

    if (purpose != SessionPurpose::DirectServer) {
        if (!fromRemote) {
            noteIgnoredPacket(sender, senderPort);
            return false;
        }
        // The PBX's calls all come from one address: tell them apart by number.
        if (purpose == SessionPurpose::Registration && full && frame.destCall != 0 &&
            frame.destCall != activeCallSourceCall && frame.destCall != registrationSourceCall &&
            frame.destCall != qualifySourceCall) {
            answerUnknownCall(frame, sender, senderPort);
            return false;
        }
        return true;
    }

    // A direct listener hears from anyone. Only the caller being served gets
    // through; new calls and pings are answered without touching that call.
    if (activeCallSourceCall != 0 && fromRemote && frame.sourceCall == destCall &&
        (!full || frame.destCall == activeCallSourceCall)) {
        return true;
    }
    if (full && frame.type == iax::FrameType::Iax && frame.destCall == 0) {
        if (frame.subclass == quint8(iax::IaxSubclass::New)) {
            handleDirectNew(frame, sender, senderPort);
            return false;
        }
        if (frame.subclass == quint8(iax::IaxSubclass::Poke)) {
            sendStatelessReply(frame, iax::IaxSubclass::Pong, QByteArray(), sender, senderPort);
            return false;
        }
    }
    noteIgnoredPacket(sender, senderPort);
    if (full && frame.destCall != 0) {
        answerUnknownCall(frame, sender, senderPort);
    }
    return false;
}

void IaxClientSession::answerUnknownCall(const iax::Frame &frame, const QHostAddress &address, quint16 port)
{
    if (frame.type == iax::FrameType::Iax) {
        switch (iax::IaxSubclass(frame.subclass)) {
        case iax::IaxSubclass::Ack:
        case iax::IaxSubclass::Vnak:
        case iax::IaxSubclass::Inval:
            return; // never answered, or two peers could go on forever
        case iax::IaxSubclass::Hangup:
            sendStatelessReply(frame, iax::IaxSubclass::Ack, QByteArray(), address, port);
            return;
        default:
            break;
        }
    }
    // INVAL tells the peer that its call no longer exists here.
    sendStatelessReply(frame, iax::IaxSubclass::Inval, QByteArray(), address, port);
}

void IaxClientSession::noteIgnoredPacket(const QHostAddress &sender, quint16 senderPort)
{
    static constexpr qint64 intervalMs = 10000;
    if (ignoredClock.isValid() && ignoredClock.elapsed() < intervalMs) {
        return;
    }
    ignoredClock.start();
    emit debugMessage(QStringLiteral("IAX ignoring packets from %1:%2, which is not in this call")
                          .arg(sender.toString()).arg(senderPort));
}

void IaxClientSession::handleDirectNew(const iax::Frame &request, const QHostAddress &sender, quint16 senderPort)
{
    if (activeCallConnected && request.sourceCall == destCall && senderPort == remotePort &&
        sender.isEqual(remoteAddress, QHostAddress::TolerantConversion)) {
        return; // a late copy of this call's own NEW
    }

    const auto elements = iax::decodeInformationElements(request.payload);
    const QString caller = iax::informationElementString(elements, iax::InformationElement::Username).trimmed();
    QStringList passwords = directPasswordLookup ? directPasswordLookup(caller) : QStringList();
    passwords.removeAll(QString());
    passwords.removeDuplicates();
    if (caller.isEmpty() || passwords.isEmpty()) {
        sendReject(request, QStringLiteral("Authentication failed"), causeRejected, sender, senderPort);
        emit debugMessage(QStringLiteral("IAX direct rejected unknown user %1").arg(caller));
        return;
    }

    // The same caller asking again, because our challenge was lost, starts over.
    const bool sameCaller = senderPort == remotePort && request.sourceCall == destCall &&
                            sender.isEqual(remoteAddress, QHostAddress::TolerantConversion);
    if (isStationBusy() && !sameCaller) {
        rejectBusy(request, sender, senderPort);
        return;
    }

    clearActiveCallState();
    remoteAddress = sender;
    remotePort = senderPort;
    username = caller;
    directPasswords = passwords;
    directOfferedFormat = iax::informationElementFormat(elements, iax::InformationElement::Format2,
                                                        iax::InformationElement::Format);
    directOfferedCapability = iax::informationElementFormat(elements, iax::InformationElement::Capability2,
                                                            iax::InformationElement::Capability);
    sourceCall = nextSourceCall();
    activeCallSourceCall = sourceCall;
    destCall = request.sourceCall;
    incomingSeq = quint8(request.outgoingSeq + 1);
    expectedIncomingSeq = incomingSeq;
    haveExpectedIncomingSeq = true;
    startedAt = QDateTime::currentDateTimeUtc();
    loginClock.start();
    sendAck(request);
    sendDirectAuthRequest(request);
}

void IaxClientSession::endDeadCall()
{
    emit debugMessage(QStringLiteral("IAX wfshare call ended: the caller stopped answering"));
    iax::Frame hangup;
    hangup.sourceCall = activeCallSourceCall;
    hangup.destCall = destCall;
    hangup.timestamp = timestamp();
    hangup.outgoingSeq = outgoingSeq++;
    hangup.incomingSeq = incomingSeq;
    hangup.type = iax::FrameType::Iax;
    hangup.subclass = quint8(iax::IaxSubclass::Hangup);
    sendFullFrame(hangup, false);
    if (activeCallConnected) {
        emit connectedChanged(false);
    }
    clearActiveCallState();
}

void IaxClientSession::dropPendingFrames(quint16 callNumber)
{
    for (auto it = pendingFrames.begin(); it != pendingFrames.end();) {
        if (quint16((it.key() >> 8) & 0x7fff) == callNumber) {
            it = pendingFrames.erase(it);
        } else {
            ++it;
        }
    }
}

void IaxClientSession::acceptIncomingCall(const iax::Frame &request)
{
    const auto elements = iax::decodeInformationElements(request.payload);
    const quint64 offeredFormat = iax::informationElementFormat(elements, iax::InformationElement::Format2,
                                                                iax::InformationElement::Format);
    const quint64 offeredCapability = iax::informationElementFormat(elements, iax::InformationElement::Capability2,
                                                                    iax::InformationElement::Capability);
    const quint64 format = iax::chooseVoiceFormat(offeredFormat, offeredCapability, voicePreference);
    if (format == 0) {
        // Check the station's allow= list in the PBX: it must include one of
        // Opus, slin16 or µ-law.
        sendReject(request, QStringLiteral("No common audio format"), causeNoCommonFormat, remoteAddress, remotePort);
        emit debugMessage(QStringLiteral("IAX call rejected: no common audio format (offered 0x%1)")
                              .arg(offeredCapability, 0, 16));
        return;
    }

    resetVoiceState();
    sourceCall = nextSourceCall();
    activeCallSourceCall = sourceCall;
    markConnectedCall();
    setVoiceFormat(format);
    destCall = request.sourceCall;
    outgoingSeq = 0;
    incomingSeq = quint8(request.outgoingSeq + 1);
    expectedIncomingSeq = incomingSeq;
    haveExpectedIncomingSeq = true;
    startedAt = QDateTime::currentDateTimeUtc();

    sendAck(request);

    iax::Frame accept;
    accept.sourceCall = sourceCall;
    accept.destCall = destCall;
    accept.timestamp = timestamp();
    accept.outgoingSeq = outgoingSeq++;
    accept.incomingSeq = incomingSeq;
    accept.type = iax::FrameType::Iax;
    accept.subclass = quint8(iax::IaxSubclass::Accept);
    accept.payload = acceptInformationElements();
    sendFullFrame(accept, true);

    iax::Frame answer;
    answer.sourceCall = sourceCall;
    answer.destCall = destCall;
    answer.timestamp = timestamp();
    answer.outgoingSeq = outgoingSeq++;
    answer.incomingSeq = incomingSeq;
    answer.type = iax::FrameType::Control;
    answer.subclass = controlAnswer;
    sendFullFrame(answer, true);

    emit connectedChanged(true);
    emit debugMessage(QStringLiteral("IAX incoming wfshare call accepted"));
}

QByteArray IaxClientSession::callInformationElements() const
{
    QByteArray payload;
    payload += iax::encodeInformationElementUShort(iax::InformationElement::Version, 2);
    payload += iax::encodeInformationElementString(iax::InformationElement::Username, username);
    if (!calledNumber.isEmpty()) {
        payload += iax::encodeInformationElementString(iax::InformationElement::CalledNumber, calledNumber);
    }
    payload += iax::encodeInformationElement(iax::InformationElement::CallToken, callToken);
    // Offer every format we support, best first. The 32-bit IEs cannot hold
    // Opus, so they carry the best format that fits; FORMAT2/CAPABILITY2
    // carry the full set.
    quint64 capability = 0;
    quint32 narrowFormat = 0;
    for (const quint64 format : voicePreference) {
        capability |= format;
        if (narrowFormat == 0 && format <= 0xffffffffULL) {
            narrowFormat = quint32(format);
        }
    }
    const quint64 preferred = voicePreference.isEmpty() ? iax::FormatUlaw : voicePreference.first();
    payload += iax::encodeInformationElementUInt(iax::InformationElement::Format, narrowFormat);
    payload += iax::encodeInformationElementUInt(iax::InformationElement::Capability, quint32(capability & 0xffffffffULL));
    payload += iax::encodeInformationElementFormat64(iax::InformationElement::Format2, preferred);
    payload += iax::encodeInformationElementFormat64(iax::InformationElement::Capability2, capability);
    return payload;
}

QByteArray IaxClientSession::acceptInformationElements() const
{
    QByteArray payload;
    if (currentVoiceFormat <= 0xffffffffULL) {
        payload += iax::encodeInformationElementUInt(iax::InformationElement::Format, quint32(currentVoiceFormat));
    }
    payload += iax::encodeInformationElementFormat64(iax::InformationElement::Format2, currentVoiceFormat);
    return payload;
}

QString IaxClientSession::rejectReason(const iax::Frame &frame) const
{
    const auto elements = iax::decodeInformationElements(frame.payload);
    const QString cause = iax::informationElementString(elements, iax::InformationElement::Cause);
    const QByteArray causeCodeData = elements.value(iax::InformationElement::CauseCode);
    const int causeCode = causeCodeData.isEmpty() ? -1 : quint8(causeCodeData.constData()[0]);
    if (purpose == SessionPurpose::OutboundCall && causeCode == causeUserBusy) {
        return stationBusyMessage();
    }
    const QString action = (frame.subclass == quint8(iax::IaxSubclass::Reject) ||
                            frame.subclass == quint8(iax::IaxSubclass::RegRej)) ?
                               QStringLiteral("rejected") :
                               QStringLiteral("hung up");
    const QString purposeLabel = purpose == SessionPurpose::Registration ?
                                     QStringLiteral("IAX registration") :
                                     QStringLiteral("IAX session");

    if (!cause.isEmpty() && causeCode >= 0) {
        return QStringLiteral("%1 %2: %3 (%4)").arg(purposeLabel, action, cause).arg(causeCode);
    }
    if (!cause.isEmpty()) {
        return QStringLiteral("%1 %2: %3").arg(purposeLabel, action, cause);
    }
    if (causeCode >= 0) {
        return QStringLiteral("%1 %2 with cause code %3").arg(purposeLabel, action).arg(causeCode);
    }
    return QStringLiteral("%1 %2").arg(purposeLabel, action);
}

quint16 IaxClientSession::nextSourceCall()
{
    static quint16 lastCall = 1;
    lastCall++;
    if (lastCall == 0 || lastCall > 0x7fff) {
        lastCall = 1;
    }
    return lastCall;
}

quint32 IaxClientSession::timestamp() const
{
    return quint32(startedAt.msecsTo(QDateTime::currentDateTimeUtc()));
}

void IaxClientSession::resetStats()
{
    stats = IaxStats();
    expectedIncomingSeq = 0;
    haveExpectedIncomingSeq = false;
}

void IaxClientSession::markConnectedCall()
{
    activeCallConnected = true;
    if (!lagTimer.isActive()) {
        lagTimer.start();
    }
}

void IaxClientSession::clearActiveCallState()
{
    activeCallConnected = false;
    lagTimer.stop();
    activeCallSourceCall = 0;
    sourceCall = purpose == SessionPurpose::Registration ? registrationSourceCall : 0;
    destCall = 0;
    outgoingSeq = 0;
    incomingSeq = 0;
    expectedIncomingSeq = 0;
    haveExpectedIncomingSeq = false;
    pendingFrames.clear();
    resetVoiceState();
}

bool IaxClientSession::isCallFrame(const iax::Frame &frame) const
{
    if (frame.kind != iax::FrameKind::Full) {
        return false;
    }
    if (activeCallSourceCall != 0) {
        return frame.destCall == activeCallSourceCall;
    }
    // A registered station has no call until one is accepted; until then its
    // call number belongs to the registration exchange, which keeps its own
    // sequence numbers (and restarts them after CALLTOKEN).
    if (purpose == SessionPurpose::Registration) {
        return false;
    }
    return sourceCall != 0 && frame.destCall == sourceCall;
}

int IaxClientSession::acknowledgePendingFrames(quint16 sourceCallValue, quint8 incomingSeqValue)
{
    int removed = 0;
    for (auto it = pendingFrames.begin(); it != pendingFrames.end();) {
        const quint16 pendingSourceCall = quint16((it.key() >> 8) & 0x7fff);
        const quint8 pendingOutgoingSeq = quint8(it.key() & 0xff);
        const quint8 seqDistance = quint8(incomingSeqValue - pendingOutgoingSeq);

        if (pendingSourceCall == (sourceCallValue & 0x7fff) && seqDistance > 0 && seqDistance <= 128) {
            it = pendingFrames.erase(it);
            removed++;
        } else {
            ++it;
        }
    }
    return removed;
}

void IaxClientSession::retransmitFrom(quint16 sourceCallValue, quint8 fromSeq)
{
    // The peer sends a VNAK for every frame that arrives after a lost one.
    // Answer the first; repeats for the same frame within a short time were
    // caused by frames already in flight, and resending again only adds load.
    stats.vnaksRx++;
    const QDateTime now = QDateTime::currentDateTimeUtc();
    if (lastVnakRx.isValid() && lastVnakRxSeq == fromSeq && lastVnakRx.msecsTo(now) < vnakIntervalMs)
        return;
    lastVnakRx = now;
    lastVnakRxSeq = fromSeq;

    // Resend, in sequence order, every unacknowledged frame from fromSeq on.
    QMap<quint8, quint32> bySeqDistance;
    for (auto it = pendingFrames.cbegin(); it != pendingFrames.cend(); ++it) {
        const quint16 pendingSourceCall = quint16((it.key() >> 8) & 0x7fff);
        const quint8 pendingOutgoingSeq = quint8(it.key() & 0xff);
        const quint8 distance = quint8(pendingOutgoingSeq - fromSeq);
        if (pendingSourceCall == (sourceCallValue & 0x7fff) && distance < 128)
            bySeqDistance.insert(distance, it.key());
    }

    for (const quint32 key : std::as_const(bySeqDistance)) {
        PendingFrame &pending = pendingFrames[key];
        socket.writeDatagram(pending.packet, remoteAddress, remotePort);
        pending.lastSent = now;
        stats.retries++;
    }
    emit debugMessage(QStringLiteral("IAX VNAK: resent %1 frame(s) from sequence %2")
                          .arg(bySeqDistance.size()).arg(fromSeq));
}

void IaxClientSession::sendVnak(const iax::Frame &frame, quint16 sourceCallValue)
{
    const QDateTime now = QDateTime::currentDateTimeUtc();
    if (lastVnakTx.isValid() && lastVnakTxSeq == expectedIncomingSeq && lastVnakTx.msecsTo(now) < vnakIntervalMs)
        return;
    lastVnakTx = now;
    lastVnakTxSeq = expectedIncomingSeq;

    iax::Frame vnak;
    vnak.sourceCall = sourceCallValue;
    vnak.destCall = frame.sourceCall;
    vnak.timestamp = timestamp();
    vnak.outgoingSeq = outgoingSeq;
    vnak.incomingSeq = expectedIncomingSeq;
    vnak.type = iax::FrameType::Iax;
    vnak.subclass = quint8(iax::IaxSubclass::Vnak);
    sendFullFrame(vnak, false);
    stats.vnaksTx++;
}

quint32 IaxClientSession::pendingFrameKey(quint16 sourceCallValue, quint8 outgoingSeqValue) const
{
    return (quint32(sourceCallValue & 0x7fff) << 8) | quint32(outgoingSeqValue);
}

void IaxClientSession::sendLagRequest()
{
    if (!active || !activeCallConnected || sourceCall == 0 || destCall == 0) {
        return;
    }

    iax::Frame frame;
    frame.sourceCall = sourceCall;
    frame.destCall = destCall;
    frame.timestamp = timestamp();
    frame.outgoingSeq = outgoingSeq++;
    frame.incomingSeq = incomingSeq;
    frame.type = iax::FrameType::Iax;
    frame.subclass = quint8(iax::IaxSubclass::LagRq);
    sendFullFrame(frame, true);
}

void IaxClientSession::refreshRegistration()
{
    if (!active || purpose != SessionPurpose::Registration || registrationSourceCall == 0) {
        return;
    }

    // Try again if this gets no answer; a REGACK sets the normal interval.
    registrationTimer.start(registrationRetryMs);
    callToken.clear();
    dropPendingFrames(registrationSourceCall);
    registrationSourceCall = nextSourceCall();
    registrationDestCall = 0;
    registrationOutgoingSeq = 0;
    registrationIncomingSeq = 0;
    if (!activeCallConnected) {
        sourceCall = registrationSourceCall;
        startedAt = QDateTime::currentDateTimeUtc();
    }
    emit debugMessage(QStringLiteral("IAX refreshing registration with new REGREQ"));
    sendRegisterRequest();
}

void IaxClientSession::emitStats()
{
    IaxStats snapshot = stats;
    snapshot.pendingFullFrames = quint32(pendingFrames.size());
    snapshot.voiceFormat = currentVoiceFormat;
    emit statsChanged(snapshot);

    // Summary every 10 s during a call, so wfserver logs show link health too.
    static constexpr int summaryTicks = 10;
    if (activeCallConnected && ++statsTicks % summaryTicks == 0) {
        emit debugMessage(QStringLiteral("IAX stats: full tx %1 rx %2, retries %3, gaps %4, duplicates %5, "
                                         "VNAK rx %6 tx %7, pending %8, lag %9 ms; "
                                         "audio %10, voice tx %11 rx %12, voice gaps %13, late %14, tx resyncs %15")
                              .arg(stats.fullFramesTx).arg(stats.fullFramesRx).arg(stats.retries)
                              .arg(stats.oSeqnoGaps).arg(stats.duplicateFramesRx)
                              .arg(stats.vnaksRx).arg(stats.vnaksTx)
                              .arg(snapshot.pendingFullFrames).arg(stats.lagMs)
                              .arg(iax::voiceFormatName(currentVoiceFormat))
                              .arg(stats.voiceFramesTx).arg(stats.voiceFramesRx)
                              .arg(stats.voiceGapsRx).arg(stats.voiceLateRx).arg(stats.voiceTxResyncs));
    }
}
