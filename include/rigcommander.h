#ifndef RIGCOMMANDER_H
#define RIGCOMMANDER_H

#include <QObject>
#include <QMutexLocker>
#include <QSettings>
#include <QRegularExpression>
#include <QDebug>

#include "wfviewtypes.h"
#include "commhandler.h"
#include "vsphandler.h"
#include "icomudphandler.h"
#include "rigidentities.h"
#include "repeaterattributes.h"
#include "freqmemory.h"
#include "tcpserver.h"
#include "cachingqueue.h"
#include "radiotransport.h"

// This file figures out what to send to the comm and also
// parses returns into useful things.

// 0xE1 is new default, 0xE0 was before.
// note: using a define because switch case doesn't even work with const quint8. Surprised me.
#define compCivAddr 0xE1

//#define DEBUG_PARSE // Enable to output Info messages every 10s with command parse timing.

typedef QHash<quint16, rigInfo> rigTypedef;
Q_DECLARE_METATYPE(rigTypedef)


class rigCommander : public QObject
{
    Q_OBJECT

public:
    explicit rigCommander(QObject* parent=nullptr);
    explicit rigCommander(quint8 guid[GUIDLEN], QObject* parent = nullptr);
    ~rigCommander();

    bool usingLAN();

    quint8* getGUID();

public slots:
    // Most slots are virtual, but some simply pass data along so are common.

    // These slots are handled by the parent class:
    void receiveAudioData(const audioPacket& data);
    void handlePortError(errorType err);
    void handleStatusUpdate(const networkStatus status);
    void handleNetworkAudioLevels(networkAudioLevels);
    void changeLatency(const quint16 value);
    void radioSelection(QList<radio_cap_packet> radios);
    void radioUsage(quint8 radio, bool admin, quint8 busy, QString name, QString ip);
    void setCurrentRadio(quint8 radio);
    void getDebug();
    void spectrumTime(double tm) {specTime = tm; };
    void waterfallTime(double tm) { wfTime = tm; };

    virtual void dataFromServer(QByteArray data);
    virtual void process();
    virtual void serialCommSetup(rigTypedef rigList, quint16 rigCivAddr, QString rigSerialPort, quint32 rigBaudRate, QString vsp, bool vspUseQueue, quint16 tcp, quint8 wf);
    virtual void networkCommSetup(rigTypedef rigList, quint16 rigCivAddr, udpPreferences prefs, audioSetup rxSetup, audioSetup txSetup, QString vsp, bool vspUseQueue, quint16 tcp);
    virtual void wfShareCommSetup(rigTypedef rigList, quint16 rigCivAddr, QString host, quint16 port,
                                  QString username, QString password, QString calledNumber, QString audioFormats,
                                  audioSetup rxSetup, audioSetup txSetup);
    virtual void setLocalAudioVolume(quint8 level);
    // wfshare: which channel of a 2-channel station radio to hear.
    void setWfShareRxMix(stereoToMonoMode mode);
    virtual void closeComm();
    // Reconnect by itself when a network radio drops the session (wfserver,
    // which has no one to press Connect). Only makes that support it act.
    virtual void setNetworkAutoReconnect(bool enable) { Q_UNUSED(enable) }

    virtual void setPTTType(pttType_t ptt);

    // Power:
    virtual void powerOn();
    virtual void powerOff();


    // Rig ID and CIV:
    virtual void setRigID(quint16 rigID);
    virtual void setCIVAddr(quint16 civAddr);

    // UDP:
    virtual void handleNewData(const QByteArray& data);
    virtual void receiveBaudRate(quint32 baudrate);
    virtual void receiveTxAudioData(const audioPacket &packet);

    // Housekeeping:
    virtual void receiveCommand(funcs func, QVariant value, uchar receiver);


signals:
    // Right now, all signals are defined here as they should be rig agnostic.
    // Communication:
    void commReady();

    void havePortError(errorType err);
    void connectionLost();
    void haveStatusUpdate(const networkStatus status);
    // wfshare: the audio codec and rate agreed for the call, so the
    // microphone can be opened to match.
    void wfShareAudioFormat(quint8 codec, quint32 sampleRate);
    // wfshare IAX call statistics (iax::statsToVariantMap), for diagnostics.
    void wfShareCallStats(QVariantMap stats);

    void haveNetworkAudioLevels(const networkAudioLevels l);
    void dataForComm(const QByteArray &outData);
    void haveDataFromRig(const QByteArray &outData);

    void setHalfDuplex(bool en);

    // UDP:
    void haveChangeLatency(quint16 value);
    void haveDataForServer(QByteArray outData);
    void haveScopeDataForServer(QByteArray outData);
    void haveAudioData(audioPacket data);
    void initUdpHandler();
    void haveSetVolume(quint8 level);
    void haveBaudRate(quint32 baudrate);

    // Spectrum:
    void haveSpectrumData(QByteArray spectrum, double startFreq, double endFreq); // pass along data to UI
    void haveSpectrumBounds();
    void haveScopeSpan(freqt span, bool isSub);
    void havespectrumMode(uchar spectmode);
    void haveScopeEdge(char edge);

    // Rig ID:
    void haveRigID(rigCapabilities rigCaps);
    void discoveredRigID(rigCapabilities rigCaps);

    // Repeater:
    void haveDuplexMode(duplexMode_t);
    void haveTone(quint16 tone);
    void haveTSQL(quint16 tsql);
    void haveDTCS(quint16 dcscode, bool tinv, bool rinv);
    void haveRptOffsetFrequency(freqt f);
    void haveMemory(memoryType mem);
    void haveMemoryMode(bool active, uchar receiver); // Radio entered/left memory (channel) mode

    // Housekeeping:
    void requestRadioSelection(QList<radio_cap_packet> radios);
    void setRadioUsage(quint8 radio, bool admin, quint8 busy, QString user, QString ip);
    void selectedRadio(quint8 radio);
    void getMoreDebug();
    void finished();
    void haveReceivedValue(funcs func, QVariant value);
    void externalPttChanged(bool state);
    void sidetone(QString text);
    void stopsidetone();


protected:
    // These are common between all sub-classes, so define here
    cachingQueue* queue;
    udpPreferences prefs;
    audioSetup rxSetup;
    audioSetup txSetup;

    double getMeterCal(meter_t meter,int value);
    void determineRigCaps();
    // Called once the rig file is loaded, before anything else sees rigCaps.
    virtual void adjustRigCaps() {}
    queuePriority externalCommandPriority(funcs func) const;

    void printHex(const QByteArray &pdata);
    void printHex(const QByteArray &pdata, bool printVert, bool printHoriz);

    quint8 guid[GUIDLEN] = { 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0 };
    bool usingNativeLAN;
    bool rigPoweredOn = false; // Assume the radio is not powered-on until we know otherwise.

    struct rigCapabilities rigCaps;
    bool haveRigCaps=false;
    QHash<quint16,rigInfo> rigList;
    bool isRadioAdmin = true;
    commandErrorType lastCommand;
    double specTime=10; // Reasonable defaults until we have proper values
    double wfTime=10;

    // wfshare: the client end of a remote call (builds with WFSHARE_SUPPORT;
    // otherwise createWfShareClient() returns nullptr). It makes the client
    // and connects what every commander shares: errors, status, call
    // statistics, the audio format for the microphone, and receive audio
    // (held back until the radio is known). The commander then connects
    // rigDataReceived and callConnected, and calls connectToStation().
    class WfShareClient *wfShare = nullptr;
    stereoToMonoMode wfShareRxMix = stereoToMonoMode::Sum;
    WfShareClient *createWfShareClient(RadioTransportChannel rigChannel, const audioSetup &rxSetup);
    void closeWfShareClient();
    // Sends microphone audio over wfshare when a call is up and the radio
    // can transmit; false when there is no wfshare call.
    bool sendWfShareTxAudio(const audioPacket &packet);

private:
    // rigCommander should have no private vars as it is only ever subclassed.
};

#endif // RIGCOMMANDER_H
