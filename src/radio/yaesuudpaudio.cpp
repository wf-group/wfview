#include "yaesuudpaudio.h"
#include "logcategories.h"
#include "mcphooks.h"

namespace {
quint16 yaesuFrameBytes(quint8 codec, quint32 sampleRate, quint8 channels)
{
    if (sampleRate == 0)
        sampleRate = 16000;

    quint64 bytes = 0;
    switch (codec) {
    case 1:
    case 32:
        bytes = (quint64(sampleRate) * channels) / 100;
        break;
    case 4:
    case 16:
        bytes = (quint64(sampleRate) * channels * 2) / 100;
        break;
    case 64:
    case 65:
    case 128:
        return sizeof(yaesuAudioData::pcmData);
    default:
        return 0;
    }

    return quint16(qBound<quint64>(1, bytes, sizeof(yaesuAudioData::pcmData)));
}

void yaesuAudioFormatForCodec(quint8 codec, quint32 sampleRate, yaesuAudioFormat* format, quint16* size, quint8* channels)
{
    if (format == nullptr || size == nullptr || channels == nullptr)
        return;

    switch (codec) {
    case 1:
        *channels = 1;
        *format = MuLaw;
        *size = yaesuFrameBytes(codec, sampleRate, *channels);
        break;
    case 4:
        *channels = 1;
        *format = ShortLE;
        *size = yaesuFrameBytes(codec, sampleRate, *channels);
        break;
    case 16:
        *channels = 2;
        *format = ShortLE;
        *size = yaesuFrameBytes(codec, sampleRate, *channels);
        break;
    case 32:
        *channels = 2;
        *format = MuLaw;
        *size = yaesuFrameBytes(codec, sampleRate, *channels);
        break;
    case 64:
        *size = sizeof(yaesuAudioData::pcmData);
        *channels = 1;
        *format = OpusAudio;
        break;
    case 65:
        *size = sizeof(yaesuAudioData::pcmData);
        *channels = 2;
        *format = OpusAudio;
        break;
    case 128:
        *size = sizeof(yaesuAudioData::pcmData);
        *channels = 1;
        *format = AdpcmAudio;
        break;
    default:
        *size = 0;
        *channels = 0;
        *format = UnknownAudio;
        break;
    }
}

bool yaesuPacketizedCodec(quint8 codec)
{
    return codec == 64 || codec == 65 || codec == 128;
}
}

yaesuUdpAudio::yaesuUdpAudio(QHostAddress local, QHostAddress remote, quint16 port,
                             audioSetup rxAudio, audioSetup txAudio, bool localTxInputEnabled) :
    rxSetup(rxAudio),txSetup(txAudio),localTxInputEnabled(localTxInputEnabled)
{
    remotePort = port;
    remoteAddr = remote;
    localAddr = local;
}

yaesuUdpAudio::~yaesuUdpAudio()
{
    if (rxAudioThread != nullptr) {
        qDebug(logUdp()) << "Stopping rxaudio thread";
        rxAudioThread->quit();
        rxAudioThread->wait();
    }

    if (txAudioThread != nullptr) {
        qDebug(logUdp()) << "Stopping txaudio thread";
        txAudioThread->quit();
        txAudioThread->wait();
    }
    qDebug(logUdp()) << "Yaesu udpAudio successfully closed";
}

void yaesuUdpAudio::init()
{

    /* Once we have our own server, we need to add Opus/ADPCM options
        ("Opus 1ch", 64); ("Opus 2ch", 65); ("ADPCM 1ch", 128);
        Do this in init as cannot emit() from constructor
    */

    yaesuAudioFormatForCodec(this->rxSetup.codec, this->rxSetup.sampleRate, &rxAudioCodec, &rxAudioSize, &rxAudioChannels);
    yaesuAudioFormatForCodec(this->txSetup.codec, this->txSetup.sampleRate, &txAudioCodec, &txAudioSize, &txAudioChannels);

    if (rxAudioCodec == UnknownAudio || txAudioCodec == UnknownAudio) {
        qInfo(logUdp()) << "Unsupported audio codec";
        emit haveNetworkError(errorType(true, remoteAddr.toString(), "Unsupported audio codec"));
        return;
    }

    /* Setup RX Audio. Without local playback (wfserver re-serving a network
       radio) the received audio is only passed on through haveAudioData(). */
    if (rxSetup.playLocally) {
        rxaudio = newAudioHandler(rxSetup.type, false);
        if (rxaudio == nullptr)
        {
            qCritical(logAudio()) << "Unsupported Receive Audio Handler selected!" << rxSetup.type;
            return;
        }

        rxAudioThread = new QThread(this);
        rxAudioThread->setObjectName("rxAudio()");
        rxaudio->moveToThread(rxAudioThread);
        rxAudioThread->start(QThread::TimeCriticalPriority);
        connect(this, SIGNAL(setupRxAudio(audioSetup)), rxaudio, SLOT(init(audioSetup)));
        connect(this, SIGNAL(haveAudioData(audioPacket)), rxaudio, SLOT(incomingAudio(audioPacket)));
        //connect(this, SIGNAL(haveChangeLatency(quint16)), rxaudio, SLOT(changeLatency(quint16)));
        connect(this, SIGNAL(haveSetVolume(quint8)), rxaudio, SLOT(setVolume(quint8)));
        connect(rxaudio, SIGNAL(haveLevels(quint16,quint16,quint16,quint16,bool,bool)), this, SLOT(getRxLevels(quint16,quint16,quint16,quint16,bool,bool)));
        connect(rxAudioThread, SIGNAL(finished()), rxaudio, SLOT(deleteLater()));
        emit setupRxAudio(rxSetup);
    }



    if (localTxInputEnabled) {
        /* Setup TX Audio */
        if (txSetup.type == qtAudio) {
            txaudio = new audioHandlerQtInput();
        }
        else if (txSetup.type == portAudio) {
            txaudio = new audioHandlerPaInput();
        }
        else if (txSetup.type == rtAudio) {
            txaudio = new audioHandlerRtInput();
        }
            else
        {
            qCritical(logAudio()) << "Unsupported Transmit Audio Handler selected!" << txSetup.type;
            return;
        }

        txAudioThread = new QThread(this);
        txAudioThread->setObjectName("txAudio()");
        txaudio->moveToThread(txAudioThread);
        txAudioThread->start(QThread::TimeCriticalPriority);
        connect(this, SIGNAL(setupTxAudio(audioSetup)), txaudio, SLOT(init(audioSetup)));
        connect(txaudio, SIGNAL(haveAudioData(audioPacket)), this, SLOT(receiveAudioData(audioPacket)));
        connect(txaudio, SIGNAL(haveLevels(quint16, quint16, quint16, quint16, bool, bool)), this, SLOT(getTxLevels(quint16, quint16, quint16, quint16, bool, bool)));
        connect(txAudioThread, SIGNAL(finished()), txaudio, SLOT(deleteLater()));
        emit setupTxAudio(txSetup);
    }

    qInfo(logUdp()) << "Sending connect packet";
    yaesuUdpBase::init();
}

void yaesuUdpAudio::incomingUdp(void* buf, size_t bufLen)
{
    // First cast buf to just the header to find the packet type;
    if (bufLen <= sizeof(yaesuFrameHeader))
    {
        qInfo(logUdp()) << "Packet too small!";
        return;
    }
    yaesuFrameHeader* h = (yaesuFrameHeader*)buf;

    switch (h->msgtype)
    {
    case R2C_ConnectReply:
        // Confirmed that we are connected.
        qInfo(logUdp()) << "Got Audio Connect reply";
        //state = yaesuAudioPending;
        yaesuC2R_AudioData d2;
        memset(&d2,0,sizeof(d2));
        d2.hdr.device=UsbAudio;
        d2.hdr.msgtype=C2R_Data;
        d2.session = session;
        d2.data.channels = this->rxAudioChannels;
        d2.data.format=this->rxAudioCodec;
        d2.data.seqNum = txPacketId++;
        d2.data.playbackLatency=this->rxSetup.latency*10;
        d2.data.recordLatency=this->txSetup.latency*10;
        d2.data.playbackVol=100;
        d2.data.recordVol=100;
        d2.data.sampleRate=this->rxSetup.sampleRate;
        d2.data.resendMode = 0x01;
        d2.data.pcmDataLen = 0;
        d2.hdr.len=sizeof(d2) - sizeof(d2.hdr) - sizeof(d2.data.pcmData) + d2.data.pcmDataLen;
        outgoing((quint8*)&d2,sizeof(d2) - sizeof(d2.data.pcmData) + d2.data.pcmDataLen);
        outgoing((quint8*)&d2,sizeof(d2) - sizeof(d2.data.pcmData) + d2.data.pcmDataLen);
        d2.data.seqNum = txPacketId++;
        d2.data.pcmDataLen = this->rxAudioSize;
        outgoing((quint8*)&d2,sizeof(d2) - sizeof(d2.data.pcmData) + d2.data.pcmDataLen);
        outgoing((quint8*)&d2,sizeof(d2) - sizeof(d2.data.pcmData) + d2.data.pcmDataLen);
        state = yaesuConnected;
        //heartbeat.setInterval(1000);

        break;
    case R2C_Data:
    {
        // Now audio is connected, should we connect scope, or wait until we have rigCaps?
        /*
        if (state != yaesuConnected)
        {
            state = yaesuConnected;
        }
        */

        if (bufLen <= sizeof(yaesuR2C_AudioData))
        {
            yaesuR2C_AudioData* r = (yaesuR2C_AudioData*)buf;
            // Ignore duplicate packets
            if (r->data.seqNum != rxPacketId)
            {
                rxPacketId = r->data.seqNum;
                if (r->data.channels != this->rxAudioChannels || r->data.format != (quint8)this->rxAudioCodec || r->data.sampleRate != this->rxSetup.sampleRate)
                {
                    qInfo(logUdp ) << "RX Audio packet mismatch" << r->data.channels << "channels, " << r->data.format  << "format, " << r->data.sampleRate << "sample rate, " << r->data.pcmDataLen << "bytes";

                } else {
                    if (r->data.seqNum == 0)
                    {
                        // Seq number has rolled over.
                        seqPrefix++;
                    }
                    audioPacket tempAudio;
                    tempAudio.seq = (quint32)seqPrefix << 16 | r->data.seqNum;
                    tempAudio.time = QTime::currentTime();
                    tempAudio.sent = 0;
                    // A copy: the packet is passed to other threads, and the
                    // receive buffer is reused.
                    tempAudio.data = QByteArray((const char *)r->data.pcmData, r->data.pcmDataLen);
                    if (const int bpf = txAudioPacer::bytesPerFrame(rxSetup.codec))
                        rxClock.packet(int(tempAudio.data.size()) / bpf, rxSetup.sampleRate);
                    tempAudio.sampleRate = rxSetup.sampleRate;
                    tempAudio.channels = rxAudioChannels;
                    tempAudio.codec = rxSetup.codec;
                    MCP_AUDIO_DIAG({
                        McpAudioDiag::event(McpAudioDiag::RadioRxPacket, tempAudio.data.size());
                        McpAudioDiag::sequence16(McpAudioDiag::RadioRxPacket, quint16(r->data.seqNum));
                        if (const int ch = McpAudioDiag::pcm16Channels(rxSetup.codec))
                            McpAudioDiag::recordPcm16(McpAudioDiag::RecordRadioRx, tempAudio.data.constData(),
                                                      int(tempAudio.data.size()), ch, int(rxSetup.sampleRate));
                    });
                    emit haveAudioData(tempAudio);
                }
            }
        } else {
            qInfo(logUdp()) << "Audio packet too large!" << bufLen << "bytes";
        }

        break;
    }

    default:
        qInfo(logUdp()) << QString("Yaesu audio, unsupported packet device:%0 type:%1 len:%2").arg(h->device).arg(h->msgtype).arg(h->len);
        break;
    }
}


void yaesuUdpAudio::sendHeartbeat()
{
    yaesuC2R_HeartbeatFrame f;
    memset(&f,0,sizeof(f));
    f.hdr.device=ScuLan;
    f.hdr.msgtype=C2R_HealthCheck;
    f.hdr.len=sizeof(f)-sizeof(f.hdr);
    f.session=session;
    outgoing((quint8*)&f,sizeof(yaesuC2R_HeartbeatFrame));
}

void yaesuUdpAudio::sendConnect()
{
    yaesuResultFrame b1;
    memset(&b1,0,sizeof(b1));
    b1.hdr.device=UsbAudio;
    b1.hdr.msgtype=C2R_Connect;
    b1.hdr.len=sizeof(b1)-sizeof(b1.hdr);
    b1.result = session;
    outgoing((quint8*)&b1,sizeof(b1));
}

void yaesuUdpAudio::setVolume(quint8 vol)
{
    emit haveSetVolume(vol);
}

void yaesuUdpAudio::getRxLevels(quint16 amplitudePeak, quint16 amplitudeRMS, quint16 latency, quint16 current, bool under, bool over)
{
    status.rxAudioLevel = amplitudePeak;
    status.rxLatency = latency;
    status.rxCurrentLatency =   qint32(current);
    status.rxUnderrun = under;
    status.rxOverrun = over;
    audioLevelsRxPeak[(audioLevelsRxPosition)%audioLevelBufferSize] = amplitudePeak;
    audioLevelsRxRMS[(audioLevelsRxPosition)%audioLevelBufferSize] = amplitudeRMS;

    if((audioLevelsRxPosition)%4 == 0)
    {
        // calculate mean and emit signal
        quint8 meanPeak = findMax(audioLevelsRxPeak);
        quint8 meanRMS = findMean(audioLevelsRxRMS);
        networkAudioLevels l;
        l.haveRxLevels = true;
        l.rxAudioPeak = meanPeak;
        l.rxAudioRMS = meanRMS;
        emit haveNetworkAudioLevels(l);
    }
    audioLevelsRxPosition++;
}

void yaesuUdpAudio::getTxLevels(quint16 amplitudePeak, quint16 amplitudeRMS, quint16 latency, quint16 current, bool under, bool over)
{
    status.txAudioLevel = amplitudePeak;
    status.txLatency = latency;
    status.txCurrentLatency = qint32(current);
    status.txUnderrun = under;
    status.txOverrun = over;
    audioLevelsTxPeak[(audioLevelsTxPosition)%audioLevelBufferSize] = amplitudePeak;
    audioLevelsTxRMS[(audioLevelsTxPosition)%audioLevelBufferSize] = amplitudeRMS;

    if((audioLevelsTxPosition)%4 == 0)
    {
        // calculate mean and emit signal
        quint8 meanPeak = findMax(audioLevelsTxPeak);
        quint8 meanRMS = findMean(audioLevelsTxRMS);
        networkAudioLevels l;
        l.haveTxLevels = true;
        l.txAudioPeak = meanPeak;
        l.txAudioRMS = meanRMS;
        emit haveNetworkAudioLevels(l);
    }
    audioLevelsTxPosition++;
}


quint8 yaesuUdpAudio::findMean(quint8 *data)
{
    unsigned int sum=0;
    for(int p=0; p < audioLevelBufferSize; p++)
    {
        sum += data[p];
    }
    return sum / audioLevelBufferSize;
}

quint8 yaesuUdpAudio::findMax(quint8 *data)
{
    unsigned int max=0;
    for(int p=0; p < audioLevelBufferSize; p++)
    {
        if(data[p] > max)
            max = data[p];
    }
    return max;
}


void yaesuUdpAudio::receiveAudioData(audioPacket audio) {
    if (audio.data.length() > 0) {
        const auto peak = quint16(qBound(0, qRound(audio.amplitudePeak * 255.0f), 255));
        const auto rms = quint16(qBound(0, qRound(audio.amplitudeRMS * 255.0f), 255));
        getTxLevels(peak, rms, txSetup.latency, 0, false, false);

        MCP_AUDIO_DIAG({
            McpAudioDiag::gaugeAgeMs(McpAudioDiag::RadioTxAgeMs, audio.time);
            if (const int ch = McpAudioDiag::pcm16Channels(txSetup.codec))
                McpAudioDiag::continuityInt16(McpAudioDiag::RadioTxPacket, audio.data.constData(),
                                              int(audio.data.size()), ch);
        });

        if (yaesuPacketizedCodec(txSetup.codec) && audio.data.size() > int(sizeof(yaesuAudioData::pcmData))) {
            qWarning(logUdp()) << "Yaesu TX encoded audio packet too large" << audio.data.size() << "bytes codec" << txSetup.codec;
            return;
        }

        if (yaesuPacketizedCodec(txSetup.codec)) {
            // Encoded audio: one packet per frame, as it arrives.
            sendTxPacket(audio.data);
            return;
        }

        // Created here, on first use, so it lives in the thread that sends.
        if (txPacer == nullptr && txAudioSize > 0) {
            txPacer = new txAudioPacer(txSetup.codec, txSetup.sampleRate, txAudioSize,
                                       [this](const QByteArray &payload) { sendTxPacket(payload); }, this);
            txPacer->setRadioClock(&rxClock);
        }

        if (txPacer != nullptr && txPacer->enabled()) {
            txPacer->push(audio.data);
        } else {
            const int size = txAudioSize > 0 ? txAudioSize : 640;
            for (int len = 0; len < audio.data.length(); len += size)
                sendTxPacket(audio.data.mid(len, size));
        }
    }
}

void yaesuUdpAudio::sendTxPacket(const QByteArray &partial)
{
    yaesuC2R_AudioData d2;
    memset(&d2,0,sizeof(d2));
    d2.hdr.device=UsbAudio;
    d2.hdr.msgtype=C2R_Data;
    d2.session = session;
    d2.data.channels = this->txAudioChannels;
    d2.data.format=this->txAudioCodec;
    d2.data.seqNum = txPacketId++;
    d2.data.playbackLatency=this->rxSetup.latency*10;
    d2.data.recordLatency=this->txSetup.latency*10;
    d2.data.playbackVol=100;
    d2.data.recordVol=100;
    d2.data.sampleRate=this->txSetup.sampleRate;
    d2.data.resendMode = 0x01;
    d2.data.pcmDataLen = partial.size();
    d2.hdr.len=sizeof(d2) - sizeof(d2.hdr) - sizeof(d2.data.pcmData) + d2.data.pcmDataLen;
    memcpy(d2.data.pcmData,partial.constData(),partial.size());
    outgoing((quint8*)&d2,sizeof(d2) - sizeof(d2.data.pcmData) + d2.data.pcmDataLen);
    outgoing((quint8*)&d2,sizeof(d2) - sizeof(d2.data.pcmData) + d2.data.pcmDataLen);
    // Each packet is sent twice; counted (and recorded) once.
    MCP_AUDIO_DIAG({
        McpAudioDiag::event(McpAudioDiag::RadioTxPacket, partial.size());
        if (const int ch = McpAudioDiag::pcm16Channels(txSetup.codec))
            McpAudioDiag::recordPcm16(McpAudioDiag::RecordRadioTx, partial.constData(),
                                      int(partial.size()), ch, int(txSetup.sampleRate));
    });
}
