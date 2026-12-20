#include "icomudpaudio.h"
#include "logcategories.h"
#include "mcphooks.h"

static inline quint32 makeExtendedSeq(quint32 prefix, quint16 seq16) {
    return (prefix << 16) | quint32(seq16);
}

// Audio stream
icomUdpAudio::icomUdpAudio(QHostAddress local, QHostAddress ip, quint16 audioPort, quint16 lport,
                           audioSetup rxSetup, audioSetup txSetup, bool localTxInputEnabled)
{
    qInfo(logUdp()) << "Starting icomUdpAudio";
    this->localIP = local;
    this->port = audioPort;
    this->radioIP = ip;
    this->rxSetup = rxSetup;
    this->txSetup = txSetup;
    this->localTxInputEnabled = localTxInputEnabled;

    if (txSetup.sampleRate == 0) {
        enableTx = false;
    }

    init(lport); // Perform connection

    QUdpSocket::connect(udp, &QUdpSocket::readyRead, this, &icomUdpAudio::dataReceived);
 
    startAudio();

    watchdogTimer = new QTimer(this);
    connect(watchdogTimer, &QTimer::timeout, this, &icomUdpAudio::watchdog);
    watchdogTimer->start(WATCHDOG_PERIOD);

    areYouThereTimer = new QTimer(this);
    connect(areYouThereTimer, &QTimer::timeout, this, std::bind(&icomUdpBase::sendControl, this, false, 0x03, 0));
    areYouThereTimer->start(AREYOUTHERE_PERIOD);
    if (enableTx) {
        // Pace whole 20 ms frames, and send each one the way the radio frames
        // its own audio (and wfview 2.x did): in one datagram if it fits, else
        // as 1364-byte datagrams plus the remainder, back to back. At 48 kHz
        // 16-bit mono that is 1364 + 556 bytes per 20 ms. Pacing 1364-byte
        // packets every 14.2 ms instead broke the radio's 20 ms framing, and
        // an IC-7610 then transmitted no modulation at all.
        static constexpr int maxTxPayload = 1364; // static: MSVC x86 will not use it in the lambda uncaptured
        const int frameBytes20ms = int(txSetup.sampleRate / 50) * txAudioPacer::bytesPerFrame(txSetup.codec);
        txPacer = new txAudioPacer(txSetup.codec, txSetup.sampleRate, qMax(frameBytes20ms, maxTxPayload),
                                   [this](const QByteArray &payload) {
                                       for (int len = 0; len < payload.size(); len += maxTxPayload)
                                           sendTxPacket(payload.mid(len, maxTxPayload));
                                   }, this);
        txPacer->setRadioClock(&rxClock);
    }
}

icomUdpAudio::~icomUdpAudio()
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
    qDebug(logUdp()) << "icomUdpHandler successfully closed";
}

void icomUdpAudio::watchdog()
{
    if (lastReceived.msecsTo(QTime::currentTime()) > 30000)
    {
        if (!watchdogAlerted) {
            /* Just log it at the moment, maybe try signalling the control channel that it needs to
                try requesting civ/audio again? */

            qInfo(logUdp()) << " Audio Watchdog: no audio data received for 30s, restart required? last:" << lastReceived  ;
            watchdogAlerted = true;
            audioStarted = false;
            if (rxAudioThread != nullptr) {
                qDebug(logUdp()) << "Stopping rxaudio thread";
                rxAudioThread->quit();
                rxAudioThread->wait();
                rxAudioThread = nullptr;
                rxaudio = nullptr;
            }

            if (txAudioThread != nullptr) {
                qDebug(logUdp()) << "Stopping txaudio thread";
                txAudioThread->quit();
                txAudioThread->wait();
                txAudioThread = nullptr;
                txaudio = nullptr;
            }            
        }
    }
    else
    {
        watchdogAlerted = false;
    }
}


void icomUdpAudio::sendTxAudio()
{
    if (txaudio == nullptr) {
        return;
    }

}

void icomUdpAudio::receiveAudioData(audioPacket audio) {
    if (!enableTx) {
        return;
    }
    if (audio.channels > 1) {
        qWarning(logUdp()) << "Icom LAN TX audio expected mono, got" << audio.channels << "channels";
        return;
    }
    if (audio.data.length() > 0) {
        const auto peak = quint16(qBound(0, qRound(audio.amplitudePeak * 255.0f), 255));
        const auto rms = quint16(qBound(0, qRound(audio.amplitudeRMS * 255.0f), 255));
        emit haveTxLevels(peak, rms, txSetup.latency, 0, false, false);

        MCP_AUDIO_DIAG({
            McpAudioDiag::gaugeAgeMs(McpAudioDiag::RadioTxAgeMs, audio.time);
            if (const int ch = McpAudioDiag::pcm16Channels(txSetup.codec))
                McpAudioDiag::continuityInt16(McpAudioDiag::RadioTxPacket, audio.data.constData(),
                                              int(audio.data.size()), ch);
        });

        if (txPacer != nullptr) {
            txPacer->push(audio.data);
        } else {
            for (int len = 0; len < audio.data.length(); len += 1364)
                sendTxPacket(audio.data.mid(len, 1364));
        }
    }
}

void icomUdpAudio::sendTxPacket(const QByteArray &partial)
{
    if (udp == nullptr)
        return;
    audio_packet p;
    memset(p.packet, 0x0, sizeof(p)); // We can't be sure it is initialized with 0x00!
    p.len = (quint32)sizeof(p) + partial.length();
    p.sentid = myId;
    p.rcvdid = remoteId;
    if (partial.length() == 0xa0) {
        p.ident = 0x9781;
    }
    else {
        p.ident = 0x0080; // TX audio is always this?
    }
    p.datalen = (quint16)qToBigEndian((quint16)partial.length());
    p.sendseq = (quint16)qToBigEndian((quint16)sendAudioSeq); // THIS IS BIG ENDIAN!
    QByteArray tx = QByteArray::fromRawData((const char*)p.packet, sizeof(p));
    tx.append(partial);
    //qInfo(logUdp()) << "Sending audio packet length: " << tx.length();
    sendTrackedPacket(tx);
    MCP_AUDIO_DIAG({
        McpAudioDiag::event(McpAudioDiag::RadioTxPacket, partial.size());
        if (const int ch = McpAudioDiag::pcm16Channels(txSetup.codec))
            McpAudioDiag::recordPcm16(McpAudioDiag::RecordRadioTx, partial.constData(),
                                      int(partial.size()), ch, int(txSetup.sampleRate));
    });
    sendAudioSeq++;
}

void icomUdpAudio::changeLatency(quint16 value)
{
    emit haveChangeLatency(value);
}

void icomUdpAudio::setVolume(quint8 value)
{
    emit haveSetVolume(value);
}

void icomUdpAudio::getRxLevels(quint16 amplitudePeak, quint16 amplitudeRMS, quint16 latency, quint16 current, bool under, bool over) {

    emit haveRxLevels(amplitudePeak, amplitudeRMS, latency, current, under, over);
}

void icomUdpAudio::getTxLevels(quint16 amplitudePeak, quint16 amplitudeRMS, quint16 latency, quint16 current, bool under, bool over) {
    emit haveTxLevels(amplitudePeak, amplitudeRMS, latency, current, under, over);
}

void icomUdpAudio::dataReceived()
{

    while (udp->hasPendingDatagrams()) {
        QNetworkDatagram datagram = udp->receiveDatagram();
        //qInfo(logUdp()) << "Received: " << datagram.data().mid(0,10);
        QByteArray r = datagram.data();

        switch (r.length())
        {
        case (16): // Response to control packet handled in icomUdpBase
        {
            //control_packet_t in = (control_packet_t)r.constData();
            break;
        }
        default:
            {
                /* Audio packets start as follows:
                        PCM 16bit and PCM8/uLAW stereo: 0x44,0x02 for first packet and 0x6c,0x05 for second.
                        uLAW 8bit/PCM 8bit 0xd8,0x03 for all packets
                        PCM 16bit stereo 0x6c,0x05 first & second 0x70,0x04 third


                */
            control_packet_t in = (control_packet_t)r.constData();

            if (in->type != 0x01 && in->len >= 0x20) {

                if (in->seq == 0) {
                    seqPrefix++;
                }

                if (!audioStarted)
                    startAudio();

                // Every audio packet counts towards the radio's clock, even
                // one dropped below as late.
                if (const int bpf = txAudioPacer::bytesPerFrame(rxSetup.codec))
                    rxClock.packet((int(r.size()) - 0x18) / bpf, rxSetup.sampleRate);

                // Drop audio that is arriving later than the configured latency allows,
                // so that a delay spike does not leave us playing behind real time.
                // pingLatenessMs is measured above the recent best-case delay, so it
                // returns to ~0 by itself once the spike is over.
                const int excessMs = pingLatenessMs;
                const int dropThresholdMs = PingDelayTracker::dropThresholdMs(rxSetup.latency);

                if (excessMs > dropThresholdMs) {
                    ++droppedLatencyPackets;
                    MCP_AUDIO_DIAG(McpAudioDiag::anomaly(McpAudioDiag::RadioRxPacket,
                                                         "RX packet dropped as too late (value: ms over)", excessMs));
                    if (!lastLatencyDropLog.isValid() || lastLatencyDropLog.elapsed() > 2000) {
                        qInfo(logUdp()) << "Dropping delayed RX audio packet to reduce latency"
                                        << "excessDelay" << excessMs
                                        << "configuredLatency" << rxSetup.latency
                                        << "threshold" << dropThresholdMs
                                        << "dropped" << droppedLatencyPackets;
                        lastLatencyDropLog.restart();
                    }
                    break;
                }

                audioPacket tempAudio;
                tempAudio.seq  = quint32(seqPrefix << 16) | quint32(in->seq) ;
                // Arrival time: the lateness decision has been made above, so the
                // output handler's age check must not drop it a second time.
                tempAudio.time = QTime::currentTime();
                tempAudio.sent = 0;
                tempAudio.data = r.mid(0x18);
                MCP_AUDIO_DIAG({
                    McpAudioDiag::event(McpAudioDiag::RadioRxPacket, tempAudio.data.size());
                    McpAudioDiag::sequence16(McpAudioDiag::RadioRxPacket, quint16(in->seq));
                    if (const int ch = McpAudioDiag::pcm16Channels(rxSetup.codec))
                        McpAudioDiag::recordPcm16(McpAudioDiag::RecordRadioRx, tempAudio.data.constData(),
                                                  int(tempAudio.data.size()), ch, int(rxSetup.sampleRate));
                });
                emit haveAudioData(tempAudio);
                lastReceived = QTime::currentTime();
            }
            break;
        }
        }

        icomUdpBase::dataReceived(r); // Call parent function to process the rest.
        r.clear();
        datagram.clear();
    }
}

void icomUdpAudio::startAudio() {

    // Without local playback the received audio is only passed on through
    // haveAudioData(); no output device is opened.
    if (rxSetup.playLocally) {
        if (rxSetup.type == qtAudio) {
            rxaudio = new audioHandlerQtOutput();
        }
        else if (rxSetup.type == portAudio) {
            rxaudio = new audioHandlerPaOutput();
        }
        else if (rxSetup.type == rtAudio) {
            rxaudio = new audioHandlerRtOutput();
        }
        else
        {
            qCritical(logAudio()) << "Unsupported Receive Audio Handler selected!" << rxSetup.type;
            return;
        }

        rxAudioThread = new QThread(this);
        rxAudioThread->setObjectName("rxAudio()");

        rxaudio->moveToThread(rxAudioThread);

        rxAudioThread->start(QThread::TimeCriticalPriority);

        connect(this, SIGNAL(setupRxAudio(audioSetup)), rxaudio, SLOT(init(audioSetup)));

        // signal/slot not currently used.
        connect(this, SIGNAL(haveAudioData(audioPacket)), rxaudio, SLOT(incomingAudio(audioPacket)));
        connect(this, SIGNAL(haveChangeLatency(quint16)), rxaudio, SLOT(changeLatency(quint16)));
        connect(this, SIGNAL(haveSetVolume(quint8)), rxaudio, SLOT(setVolume(quint8)));
        connect(rxaudio, SIGNAL(haveLevels(quint16, quint16, quint16, quint16, bool, bool)), this, SLOT(getRxLevels(quint16, quint16, quint16, quint16, bool, bool)));
        connect(rxAudioThread, SIGNAL(finished()), rxaudio, SLOT(deleteLater()));

        connect(rxAudioThread, SIGNAL(finished()), rxaudio, SLOT(deleteLater()));
    }
    audioStarted = true;

    sendControl(false, 0x03, 0x00); // First connect packet

    // startAudio() runs again after the watchdog has stopped audio; keep a single ping timer.
    if (pingTimer == nullptr) {
        pingTimer = new QTimer(this);
        connect(pingTimer, &QTimer::timeout, this, &icomUdpBase::sendPing);
        pingTimer->start(PING_PERIOD); // send ping packets every 100ms
    }

    if (enableTx && localTxInputEnabled) {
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

    if (rxSetup.playLocally)
        emit setupRxAudio(rxSetup);

}
