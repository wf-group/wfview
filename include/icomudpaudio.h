#ifndef ICOMUDPAUDIO_H
#define ICOMUDPAUDIO_H


#include <QObject>
#include <QUdpSocket>
#include <QNetworkDatagram>
#include <QHostInfo>
#include <QTimer>
#include <QMutex>
#include <QDateTime>
#include <QByteArray>
#include <QVector>
#include <QMap>
#include <QUuid>

// Allow easy endian-ness conversions
#include <QtEndian>

// Needed for audio
#include <QBuffer>
#include <QThread>

#include <QDebug>

#include "packettypes.h"

#include "icomudpbase.h"

#include "audiohandler.h"
#include "txaudiopacer.h"

// Class for all audio communications.
class icomUdpAudio : public icomUdpBase
{
	Q_OBJECT

public:
    icomUdpAudio(QHostAddress local, QHostAddress ip, quint16 aport, quint16 lport, audioSetup rxSetup,
                 audioSetup txSetup, bool localTxInputEnabled = true);
	~icomUdpAudio();

	int audioLatency = 0;

signals:
    void haveAudioData(audioPacket data);

    void setupTxAudio(audioSetup setup);
    void setupRxAudio(audioSetup setup);

    void haveChangeLatency(quint16 value);
    void haveSetVolume(quint8 value);
    void haveRxLevels(quint16 amplitudePeak, quint16 amplitudeRMS, quint16 latency, quint16 current, bool under, bool over);
    void haveTxLevels(quint16 amplitudePeak, quint16 amplitudeRMS, quint16 latency, quint16 current, bool under, bool over);


public slots:
	void changeLatency(quint16 value);
	void setVolume(quint8 value);
    void getRxLevels(quint16 amplitude, quint16 amplitudeRMS, quint16 latency, quint16 current, bool under, bool over);
    void getTxLevels(quint16 amplitude, quint16 amplitudeRMS, quint16 latency, quint16 current, bool under, bool over);
    void receiveAudioData(audioPacket audio);


private:

	void sendTxAudio();
    void sendTxPacket(const QByteArray &partial);
    // Sends TX audio at a steady rate (see txaudiopacer.h).
    txAudioPacer *txPacer = nullptr;
    radioAudioClock rxClock; // the radio's clock, from its RX audio (see txaudiopacer.h)
	void dataReceived();
	void watchdog();
	void startAudio();
    audioSetup rxSetup;
    audioSetup txSetup;
    bool localTxInputEnabled = true;
    // startAudio() has run. Needed when receive audio is not played locally,
    // as rxAudioThread then stays null.
    bool audioStarted = false;

	uint16_t sendAudioSeq = 0;

    audioHandlerBase* rxaudio = nullptr;
    QThread* rxAudioThread = nullptr;

    audioHandlerBase* txaudio = nullptr;
    QThread* txAudioThread = nullptr;

    QTimer* txAudioTimer = nullptr;
	bool enableTx = true;
	bool watchdogAlerted = false;

	QMutex audioMutex;

    int     droppedLatencyPackets = 0;
    QElapsedTimer lastLatencyDropLog;


};

#endif
