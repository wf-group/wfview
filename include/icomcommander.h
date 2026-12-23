#ifndef ICOMCOMMANDER_H
#define ICOMCOMMANDER_H

#ifdef WFSHARE_SUPPORT
#include "iaxclientsession.h"
#endif
#include "rigcommander.h"

// This file figures out what to send to the comm and also
// parses returns into useful things.

// 0xE1 is new default, 0xE0 was before.
// note: using a define because switch case doesn't even work with const quint8. Surprised me.
#define compCivAddr 0xE1

//#define DEBUG_PARSE // Enable to output Info messages every 10s with command parse timing.

class RadioTransport;

class icomCommander : public rigCommander
{
    Q_OBJECT

public:
    explicit icomCommander(rigCommander* parent=nullptr);
    explicit icomCommander(quint8 guid[GUIDLEN], rigCommander* parent = nullptr);
    ~icomCommander();

public slots:
    void process() override;
    void serialCommSetup(rigTypedef rigList, quint16 rigCivAddr, QString rigSerialPort, quint32 rigBaudRate, QString vsp, bool vspUseQueue, quint16 tcp, quint8 wf) override;
    void networkCommSetup(rigTypedef rigList, quint16 rigCivAddr, udpPreferences prefs, audioSetup rxSetup, audioSetup txSetup, QString vsp, bool vspUseQueue, quint16 tcp) override;
    void wfShareCommSetup(rigTypedef rigList, quint16 rigCivAddr, QString host, quint16 port,
                          QString username, QString password, QString calledNumber,
                          audioSetup rxSetup, audioSetup txSetup) override;
    void setLocalAudioVolume(quint8 level) override;
    void dataFromServer(QByteArray data) override;
    void dataFromVspClient(QByteArray data);
    void dataFromExternalClient(QByteArray data);
    void dataFromRigToExternalClient(QByteArray data);
    void receiveRawExternalCommand(QByteArray data, uchar receiver);
    void receiveTxAudioData(const audioPacket &packet) override;
    void closeComm() override;
    void setPTTType(pttType_t) override;
    void handlePttState(bool on);
    void handlePttSent(const QByteArray &frame);

    // Power:
    void powerOn() override;
    void powerOff() override;


    // Rig ID and CIV:
    void setRigID(quint16 rigID) override;
    void setCIVAddr(quint16 civAddr) override;

    // UDP:
    void handleNewData(const QByteArray& data) override;
    void receiveBaudRate(quint32 baudrate) override;

    // Housekeeping:
    void receiveCommand(funcs func, QVariant value, uchar receiver) override;

signals:
    // All signals are defined in rigcommander.h as they should be common for all rig types.
    void sidetone(QString text);
    void stopsidetone();
    void haveDataForVsp(QByteArray data);

private:
    struct PendingExternalRead {
        QByteArray requestFrame;
        QByteArray commandData;
        funcs requestedFunc = funcNone;
        funcs cacheFunc = funcNone;
        uchar receiver = 0;
        QDateTime created;
    };

    void commonSetup();

    void parseData(QByteArray data); // new data come here
    void parseCommand(); // Entry point for complete commands
    quint8 bcdHexToUChar(quint8 in);
    quint8 bcdHexToUChar(quint8 hundreds, quint8 tensunits);
    unsigned int bcdHexToUInt(quint8 hundreds, quint8 tensunits);
    unsigned int bcdHexToUInt(quint8 tenthou, quint8 hundreds, quint8 tensunits);

    QByteArray bcdEncodeChar(quint8 num);
    QByteArray bcdEncodeInt(quint16 num);
    QByteArray bcdEncodeInt(unsigned int num);
    QByteArray setMemory(memoryType mem);
    freqt parseFrequency();
    freqt parseFrequency(QByteArray data, quint8 lastPosition); // supply index where Mhz is found

    freqt parseFreqData(QByteArray data, uchar receiver);
    quint64 parseFreqDataToInt(QByteArray data);
    freqt parseFrequencyRptOffset(QByteArray data);
    bool parseMemory(QVector<memParserFormat>* memParser, memoryType* mem);
    QByteArray makeFreqPayloadRptOffset(freqt freq);
    QByteArray makeFreqPayload(double frequency);
    QByteArray makeFreqPayload(freqt freq,uchar numchars=5);
    QByteArray encodeTone(quint16 tone, bool tinv, bool rinv);
    QByteArray encodeTone(quint16 tone);

    toneInfo decodeTone(QByteArray eTone);
    //quint16 decodeTone(QByteArray eTone, bool &tinv, bool &rinv);
    uchar makeFilterWidth(ushort width, uchar receiver);

    uchar convertNumberToHex(uchar num);

    quint8 audioLevelRxMean[50];
    quint8 audioLevelRxPeak[50];
    quint8 audioLevelTxMean[50];
    quint8 audioLevelTxPeak[50];

    modeInfo parseMode(uchar mode, uchar data, uchar filter, uchar receiver=0,uchar vfo=0);
    bool parseSpectrum(scopeData& d, uchar receiver);
    funcType getCommand(funcs func, QByteArray& payload, int value=INT_MIN, uchar receiver=0, bool isGet=false);

    QByteArray getLANAddr();
    QByteArray getUSBAddr();
    QByteArray getACCAddr(quint8 ab);
    void sendDataOut();
    void prepDataAndSend(QByteArray data);
    funcs lookupExternalCommand(const QByteArray &data, QByteArray *commandData = nullptr,
                                QByteArray *lookupData = nullptr, int *matchedLength = nullptr) const;
    bool isExternalReadCommand(funcs func, const QByteArray &lookupData, int matchedLength, uchar *receiver = nullptr) const;
    QVector<QByteArray> takeCompleteExternalFrames(QByteArray &buffer, const QByteArray &data);
    void processExternalFrame(const QByteArray &data, bool fromVsp);
    bool queueParsedExternalCommand(funcs func, const QByteArray &commandData, const QByteArray &lookupData, int matchedLength, uchar receiver, const QByteArray &rawFrame);
    bool queueExternalCommand(QByteArray data);
    bool isExternalCacheFresh(const cacheItem &cache) const;
    bool sendExternalCacheReply(const PendingExternalRead &pending, const cacheItem &cache, const QString &action);
    bool sendExternalAck(const QByteArray &requestFrame, funcs func, uchar receiver, const QString &action);
    bool queueExternalActionCommand(funcs func, uchar receiver, const QByteArray &rawFrame);
    void receiveExternalCacheUpdate(cacheItem item);
    void logExternalFrame(const char *direction, const QByteArray &data, funcs func, uchar receiver,
                          const QString &action, const cacheItem &cache = cacheItem()) const;
    void recordLastExternalCommand(const QByteArray &data);
    bool detectExternalTransmitStatus(const QByteArray &data, bool *transmit) const;
    void debugMe();
    void closeWfShare();

    centerSpanData createScopeCenter(uchar s, QString name);

    commHandler* comm = nullptr;
    vspHandler* vspPort = nullptr;
    tcpServer* tcp = nullptr;
    icomUdpHandler* udp=nullptr;
    RadioTransport* wfShareTransport = nullptr;
    audioHandlerBase* wfShareRxAudio = nullptr;
    QThread* wfShareRxAudioThread = nullptr;
    audioSetup wfShareRxSetup;
    audioSetup wfShareTxSetup;
    quint32 wfShareAudioRxFrames = 0;
    quint32 wfShareAudioTxFrames = 0;
#ifdef WFSHARE_SUPPORT
    IaxStats wfShareStats;
#endif
    networkStatus wfShareStatus;
    QThread* udpHandlerThread = nullptr;

    QByteArray payloadIn;
    QByteArray echoPerfix;
    QByteArray replyPrefix;
    QByteArray genericReplyPrefix;

    QByteArray payloadPrefix;
    QByteArray payloadSuffix;

    QByteArray rigData;
    QByteArray vspInputBuffer;
    QByteArray tcpInputBuffer;
    QVector<PendingExternalRead> pendingExternalReads;

    QByteArray spectrumLine;
    //double spectrumStartFreq;
    //double spectrumEndFreq;

    quint16 model = 0; // Was model_kind but that makes no sense when users can create their own rigs!
    quint8 spectSeqMax;
    quint16 spectAmpMax;
    quint16 spectLenMax;
    uchar oldScopeMode;

    bool lookingForRig;
    bool foundRig;

    bool warnedAboutFA=false;
    double frequencyMhz;
    quint16 civAddr;
    quint16 incomingCIVAddr; // place to store the incoming CIV.
    bool pttAllowed;
    pttType_t pttType = pttCIV;
    bool pttFromRadio = true;     // the radio reports its PTT state over CI-V
    bool pttReplySeen = false;    // ... and has done so on this connection
    int pttQueriesRefused = 0;
    bool pttRefusalShown = false;
    void adjustRigCaps() override;
    void setPttFromRadio(bool fromRadio);
    void handlePttRefused();
    bool vspQueueEnabled = false;
    bool vspTransceiveDisabled = false;

    scopeData mainScopeData;
    scopeData subScopeData;
    quint8 mainScopeNextSequence = 0;
    quint8 subScopeNextSequence = 0;

    QString rigSerialPort;
    quint32 rigBaudRate;

    QString ip;
    int cport;
    int sport;
    int aport;
    QString username;
    QString password;

    QString serialPortError;
    quint8 localVolume=0;

    quint64 pow10[12] = {
        1, 10, 100, 1000, 10000, 100000, 1000000, 10000000, 100000000, 1000000000, 10000000000, 100000000000
    };

#ifdef DEBUG_PARSE
    quint64 averageParseTime=0;
    int numParseSamples = 0;
    int lowParse=9999;
    int highParse=0;
    QTime lastParseReport = QTime::currentTime();
#endif
};

#endif // ICOMCOMMANDER_H
