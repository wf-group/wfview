#ifndef KENWOODCOMMANDER_H
#define KENWOODCOMMANDER_H
#include "rigcommander.h"
#include "rtpaudio.h"
#include <QDateTime>
#include <QElapsedTimer>
#include <QSerialPort>

#define audioLevelBufferSize (4)

// This file figures out what to send to the comm and also
// parses returns into useful things.

#define NUMTOASCII  48

class kenwoodCommander : public rigCommander
{
    Q_OBJECT

public:
    explicit kenwoodCommander(rigCommander* parent=nullptr);
    explicit kenwoodCommander(quint8 guid[GUIDLEN], rigCommander* parent = nullptr);
    ~kenwoodCommander();

public slots:
    void process() override;
    void serialCommSetup(rigTypedef rigList, quint16 rigCivAddr, QString rigSerialPort, quint32 rigBaudRate, QString vsp, bool vspUseQueue, quint16 tcp, quint8 wf) override;
    void networkCommSetup(rigTypedef rigList, quint16 rigCivAddr, udpPreferences prefs, audioSetup rxSetup, audioSetup txSetup, QString vsp, bool vspUseQueue, quint16 tcp) override;
    void wfShareCommSetup(rigTypedef rigList, quint16 rigCivAddr, QString host, quint16 hostPort,
                          QString username, QString password, QString calledNumber, QString audioFormats,
                          audioSetup rxSetup, audioSetup txSetup) override;

    void lanConnected();
    void lanDisconnected();
    void setNetworkAutoReconnect(bool enable) override;

    void closeComm() override;
    void setPTTType(pttType_t) override;

    // Power:
    void powerOn() override;
    void powerOff() override;


    // Rig ID and CIV:
    void setRigID(quint16 rigID) override;
    void setCIVAddr(quint16 civAddr) override;

    // UDP:
    void handleNewData(const QByteArray& data) override;
    void receiveBaudRate(quint32 baudrate) override;
    void receiveTxAudioData(const audioPacket &packet) override;

    // Housekeeping:
    void receiveCommand(funcs func, QVariant value, uchar receiver) override;

    // Serial:
    void serialPortError(QSerialPort::SerialPortError err);
    void receiveDataFromRig();
    void dataFromVspClient(QByteArray data);
    void dataFromExternalClient(QByteArray data);
    void receiveRawExternalCommand(QByteArray data, uchar receiver);

    void parseData(QByteArray dataInput);

    void getTxLevels(quint16 amplitudePeak, quint16 amplitudeRMS ,quint16 latency, quint16 current, bool under, bool over);
    void getRxLevels(quint16 amplitudePeak, quint16 amplitudeRMS,quint16 latency,quint16 current, bool under, bool over);


signals:
    // All signals are defined in rigcommander.h as they should be common for all rig types.
    void initRtpAudio();

private:
    void commonSetup();
    void startRtpAudio(bool localInputEnabled);
    void stopRtpAudio();
    void voipRejected();
    void processExternalCommands(const QList<QByteArray> &commands);
    bool queueParsedExternalCommand(funcs func, const funcType &type, const QByteArray &payload, uchar receiver, const QByteArray &rawCommand);
    funcType getCommand(funcs func, QByteArray &payload, int value, uchar receiver=0);
    void recordNetworkCommand(const QByteArray& command);
    void updateNetworkTiming(const QByteArray& command);
    // Centre-mode scope range, worked out from the VFOs because the range reply has no centre.
    void setCenteredScopeRange(uchar receiver);
    void setTransmitting(bool transmitting, uchar receiver);
    bool parseMemory(QByteArray data, QVector<memParserFormat>* memParser, memoryType* mem);

    mutable QMutex serialMutex;
    QIODevice *port=nullptr;
    bool portConnected=false;
    // Commands written to the radio recently, from any source (the queue, a
    // wfshare or network client, rigctld). A "?;" reply names no command, and
    // with several in flight over a network the last one sent is often not
    // the one refused, so an error lists them all.
    struct sentCommand {
        qint64 ms;
        QByteArray data;
    };
    QList<sentCommand> recentCommands;
    void noteCommandsSent(const QByteArray &data);
    QString recentCommandsText() const;
    bool isTransmitting = false;
    QByteArray lastSentCommand;

    vspHandler* vspPort = nullptr;
    tcpServer* tcp = nullptr;
    rtpAudio* rtp = nullptr;
    QThread* rtpThread = nullptr;

    quint8 rigCivAddr;
    QString vsp;
    quint16 tcpPort;
    quint8 wf;

    QString rigSerialPort;
    quint32 rigBaudRate;

    scopeData currentScope;
    bool loginRequired = false;
    // Reconnecting after the radio dropped the session (wfserver only).
    bool autoReconnect = false;
    bool reconnecting = false;
    QTimer *reconnectTimer = nullptr;
    int lastVoipMode = -1;          // resent after a reconnect's login
    bool clientDataDropLogged = false;
    void startReconnecting();
    // A network radio (TS-890: after about 21 s) drops a session that sends
    // no commands. With no client polling (wfserver between calls), a cheap
    // read keeps it open.
    void sendKeepAlive();
    QTimer *keepAliveTimer = nullptr;
    QElapsedTimer lastSentClock;
    static constexpr qint64 keepAliveIdleMs = 10000;
    uchar networkScopeSetting() const;
    bool audioStarted = false;

    bool network = false;
    bool vspQueueEnabled = false;

    QByteArray partial;
    QByteArray vspInputBuffer;
    QByteArray tcpInputBuffer;

    connectionType_t connType = connectionLAN;

    bool aiModeEnabled=false;

    // In memory mode FA still reports VFO A, so the operating frequency comes from IF instead.
    bool memoryModeActive = false;
    freqt memoryModeFreq;
    // Kenwood RIT can only be stepped with RU/RD, so we track the radio's
    // offset to work out the step. Reports from the radio resync it, except
    // just after we sent a step, when they may predate that step.
    short ritOffset = 0;
    QElapsedTimer ritLastStep;
    static constexpr int ritResyncHoldoffMs = 500;
    ushort scopeSplit=0;
    // True while currentScope's range comes from setCenteredScopeRange rather than from the radio.
    bool scopeRangeFromVfo = false;

    networkStatus status;
    QHash<QByteArray, QDateTime> pendingNetworkCommands;
    QDateTime lastNetworkStatusUpdate;
    qint64 networkRttBaseline = -1;
    quint32 networkResponseCount = 0;

    quint8 audioLevelsTxPeak[audioLevelBufferSize];
    quint8 audioLevelsRxPeak[audioLevelBufferSize];

    quint8 audioLevelsTxRMS[audioLevelBufferSize];
    quint8 audioLevelsRxRMS[audioLevelBufferSize];

    quint8 audioLevelsTxPosition = 0;
    quint8 audioLevelsRxPosition = 0;

    quint8 findMean(quint8 *d);
    quint8 findMax(quint8 *d);
};




#endif // KENWOODCOMMANDER_H
