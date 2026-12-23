#include "kenwoodcommander.h"
#ifdef WFSHARE_SUPPORT
#include "wfshareclient.h"
#include "wfshareprotocol.h"
#endif
#include <QDebug>
#include <QTcpSocket>
#include <QTimer>

#include "rigidentities.h"
#include "lancodecs.h"
#include "logcategories.h"
#include "printhex.h"
#include "mcphooks.h"
#include "commhandler.h"

// Copyright 2017-2024 Elliott H. Liggett W6EL and Phil E. Taylor M0VSE

// This file parses data from the radio and also forms commands to the radio.

namespace {
// Operating mode (OM) values are one hex digit: the TS-890S uses A-F for PSK, PSK-R
// and the data modes LSB-D, USB-D, FM-D and AM-D. The rig file gives them in decimal.
uchar kenwoodModeRegister(QChar digit)
{
    bool ok = false;
    const uint reg = QString(digit).toUInt(&ok, 16);
    return ok ? uchar(reg) : uchar(0xff);
}

QByteArray kenwoodModeDigit(uchar reg)
{
    return QByteArray::number(reg & 0x0f, 16).toUpper();
}
}

kenwoodCommander::kenwoodCommander(rigCommander* parent) : rigCommander(parent)
{

    qInfo(logRig()) << "creating instance of kenwoodCommander()";

}

kenwoodCommander::kenwoodCommander(quint8 guid[GUIDLEN], rigCommander* parent) : rigCommander(parent)
{
    qInfo(logRig()) << "creating instance of kenwoodCommander() with GUID";
    memcpy(this->guid, guid, GUIDLEN);
    // Add some commands that is a minimum for rig detection
}

kenwoodCommander::~kenwoodCommander()
{
    qInfo(logRig()) << "closing instance of kenwoodCommander()";

    stopRtpAudio();
    closeWfShareClient();

    emit requestRadioSelection(QList<radio_cap_packet>()); // Remove radio list.

    queue->setRigCaps(nullptr); // Remove access to rigCaps

    if (port != nullptr) {
        if (port->isOpen())
        {
            port->close();
        }
        delete port;
        port = nullptr;
    }
    qDebug(logRig()) << "Closing rig comms";
}


void kenwoodCommander::serialCommSetup(QHash<quint16,rigInfo> rigList, quint16 rigCivAddr, QString rigSerialPort, quint32 rigBaudRate, QString vsp, bool vspUseQueue, quint16 tcpPort, quint8 wf)
{
    // constructor for serial connected rigs
    // As the serial connection is quite simple, no need to use a dedicated class.
    this->rigList = rigList;
    this->rigCivAddr = rigCivAddr;
    this->rigSerialPort = rigSerialPort;
    this->rigBaudRate = rigBaudRate;
    rigCaps.baudRate = rigBaudRate;   // for the Radio Status window
    this->vsp = vsp;
    this->vspQueueEnabled = vspUseQueue;
    this->tcpPort = tcpPort;
    this->wf = wf;
    this->connType = connectionUSB;

    usingNativeLAN = false;

    if (port != nullptr) {
        if (port->isOpen())
            port->close();
        delete port;
        port = nullptr;
    }

    port = new QSerialPort();

    qobject_cast<QSerialPort*>(port)->setPortName(rigSerialPort);
    qobject_cast<QSerialPort*>(port)->setBaudRate(rigBaudRate);
    qobject_cast<QSerialPort*>(port)->setStopBits(QSerialPort::OneStop);
    qobject_cast<QSerialPort*>(port)->setFlowControl(QSerialPort::HardwareControl);
    qobject_cast<QSerialPort*>(port)->setParity(QSerialPort::NoParity);
#if (QT_VERSION < QT_VERSION_CHECK(6,0,0))
    connect(port, SIGNAL(error(QSerialPort::SerialPortError)), this, SLOT(serialPortError(QSerialPort::SerialPortError)));
#else
    connect(port, SIGNAL(errorOccurred(QSerialPort::SerialPortError)), this, SLOT(serialPortError(QSerialPort::SerialPortError)));
#endif

    network = false;
    // Run setup common to all rig type
    commonSetup();
}

void kenwoodCommander::networkCommSetup(QHash<quint16,rigInfo> rigList, quint16 rigCivAddr, udpPreferences prefs, audioSetup rxSetup, audioSetup txSetup, QString vsp, bool vspUseQueue, quint16 tcpPort)
{
    // constructor for network (LAN) connected rigs
    this->rigList = rigList;
    this->rigCivAddr = rigCivAddr;
    this->prefs = prefs;
    this->rxSetup = rxSetup;
    this->txSetup = txSetup;
    this->vsp = vsp;
    this->vspQueueEnabled = vspUseQueue;
    this->tcpPort = tcpPort;
    this->connType = prefs.connectionType;

    usingNativeLAN = true;

    port = new QTcpSocket(this);

    connect(qobject_cast<QTcpSocket*>(port), &QTcpSocket::connected, this, &kenwoodCommander::lanConnected);
    connect(qobject_cast<QTcpSocket*>(port), &QTcpSocket::disconnected, this, &kenwoodCommander::lanDisconnected);
    qobject_cast<QTcpSocket*>(port)->connectToHost(prefs.ipAddress,prefs.controlLANPort);

    startRtpAudio(false);

    // Run setup common to all rig types    
    commonSetup();

    // Opening the socket is not reaching the radio: nothing is sent until it
    // answers (lanConnected), rather than written to an unconnected socket.
    portConnected = false;
    // A radio that is off or unreachable never connects, so it never reports
    // a disconnect: retry on a failed attempt as well (wfserver only).
    connect(qobject_cast<QTcpSocket*>(port), &QAbstractSocket::errorOccurred, this, [this]() {
        auto *socket = qobject_cast<QTcpSocket*>(port);
        if (socket != nullptr && socket->state() == QAbstractSocket::UnconnectedState)
            startReconnecting();
    });
}

void kenwoodCommander::wfShareCommSetup(QHash<quint16,rigInfo> rigList, quint16 rigCivAddr, QString host,
                                        quint16 hostPort, QString username, QString password, QString calledNumber,
                                        QString audioFormats, audioSetup rxSetup, audioSetup txSetup)
{
#ifndef WFSHARE_SUPPORT
    rigCommander::wfShareCommSetup(rigList, rigCivAddr, host, hostPort, username, password,
                                   calledNumber, audioFormats, rxSetup, txSetup);
#else
    // A wfshare station drives its radio over USB, so this end behaves as
    // if the radio were on a serial port: the call stands in for the port.
    Q_UNUSED(txSetup) // the microphone is opened by MainController
    this->rigList = rigList;
    this->rigCivAddr = rigCivAddr;
    this->vsp = QStringLiteral("none");
    this->vspQueueEnabled = false;
    this->tcpPort = 0;
    this->connType = connectionUSB;
    network = false;
    usingNativeLAN = false;

    if (port != nullptr) {
        if (port->isOpen())
            port->close();
        delete port;
        port = nullptr;
    }

    WfShareClient *client = createWfShareClient(RadioTransportChannel::Cat, rxSetup);
    WfShareRigPort *rigPort = new WfShareRigPort(client, this);
    port = rigPort;
    // Commands that differ by connection (the scope output, today) follow the
    // station's own connection to its radio, as if this were that connection.
    connect(client, &WfShareClient::stationRadioLink, this, [this](connectionType_t link) {
        qInfo(logRig()).noquote() << "wfshare station reaches its radio over"
                                  << wfShareProtocol::radioLinkName(link) << "- sending commands to suit";
        connType = link;
    });
    connect(client, &WfShareClient::rigDataReceived, rigPort, &WfShareRigPort::receive);
    // commonSetup opens the port and starts the queue once the call is up.
    connect(client, &WfShareClient::callConnected, this, [this]() {
        if (port != nullptr && !port->isOpen())
            commonSetup();
    }, Qt::QueuedConnection);

    WfShareClient::Settings settings;
    settings.host = host;
    settings.port = hostPort;
    settings.username = username;
    settings.password = password;
    settings.calledNumber = calledNumber;
    settings.audioFormats = audioFormats;
    settings.manufacturer = QStringLiteral("Kenwood");
    client->connectToStation(settings);
#endif
}

void kenwoodCommander::startRtpAudio(bool localInputEnabled)
{
    if (rtpThread != nullptr)
        return;

    if (rxSetup.sampleRate == 0 && txSetup.sampleRate == 0) {
        qDebug(logAudio()) << "Kenwood RTP audio not started because no RX/TX audio setup is configured";
        return;
    }

    rtp = new rtpAudio(prefs.ipAddress, quint16(prefs.audioLANPort),
                       this->rxSetup, this->txSetup, localInputEnabled);
    rtpThread = new QThread(this);
    rtpThread->setObjectName("RTP()");
    rtp->moveToThread(rtpThread);
    connect(this, SIGNAL(initRtpAudio()), rtp, SLOT(init()));
    connect(rtpThread, SIGNAL(finished()), rtp, SLOT(deleteLater()));
    connect(this, SIGNAL(haveChangeLatency(quint16)), rtp, SLOT(changeLatency(quint16)));
    connect(this, SIGNAL(haveSetVolume(quint8)), rtp, SLOT(setVolume(quint8)));
    connect(rtp, SIGNAL(haveAudioData(audioPacket)), this, SLOT(receiveAudioData(audioPacket)));
    QObject::connect(rtp, SIGNAL(haveOutLevels(quint16, quint16, quint16, quint16, bool, bool)), this, SLOT(getRxLevels(quint16, quint16, quint16, quint16, bool, bool)));
    QObject::connect(rtp, SIGNAL(haveInLevels(quint16, quint16, quint16, quint16, bool, bool)), this, SLOT(getTxLevels(quint16, quint16, quint16, quint16, bool, bool)));
    rtpThread->start(QThread::TimeCriticalPriority);
    emit initRtpAudio();
}

// A Kenwood radio rejects ##VP3 (Opus), which only a wfview server offers.
// Fall back to LPCM 16 bit like the Icom client does.
void kenwoodCommander::voipRejected()
{
    if (kenwoodVoipModeForCodec(rxSetup.codec) != kenwoodVoipModeForCodec(lanCodecOpus1ch))
        return;

    qWarning(logRig()) << "Radio rejected Opus audio, using LPCM 16bit";
    emit havePortError(errorType(prefs.ipAddress, QStringLiteral("Opus codec not supported, forcing LPCM16")));

    rxSetup.codec = lanCodecPcm16Bit1ch;
    txSetup.codec = lanCodecPcm16Bit1ch;
    stopRtpAudio();
    startRtpAudio(false);
    receiveCommand(funcVOIP, QVariant::fromValue<uchar>(kenwoodVoipModeForCodec(rxSetup.codec)), 0);
}

void kenwoodCommander::stopRtpAudio()
{
    if (rtpThread == nullptr)
        return;

    if (rtp != nullptr) {
        QMetaObject::invokeMethod(rtp, &rtpAudio::shutdown,
                                  rtpThread->isRunning()
                                      ? Qt::BlockingQueuedConnection
                                      : Qt::DirectConnection);
    }

    qInfo(logUdp()) << "Stopping RTP thread";
    rtpThread->quit();
    if (!rtpThread->wait(3000)) {
        qWarning(logUdp()) << "RTP thread did not stop cleanly, terminating";
        rtpThread->terminate();
        rtpThread->wait(2000);
    }
    rtpThread = nullptr;
    rtp = nullptr;
}

void kenwoodCommander::lanConnected()
{
    qInfo() << QString("Connected to: %0:%1").arg(prefs.ipAddress).arg(prefs.controlLANPort);
    qInfo() << "Sending initial connection request";
    portConnected = true;
    lastSentClock.start();
    if (keepAliveTimer == nullptr) {
        keepAliveTimer = new QTimer(this);
        keepAliveTimer->setInterval(2500);
        connect(keepAliveTimer, &QTimer::timeout, this, &kenwoodCommander::sendKeepAlive);
    }
    keepAliveTimer->start();
    if (reconnecting) {
        if (reconnectTimer != nullptr)
            reconnectTimer->stop();
        startRtpAudio(false);   // stopped when the session dropped
    }
    loginRequired=true;
    partial.clear();   // a reply cut short by the last session must not garble this one's
    pendingNetworkCommands.clear();
    networkRttBaseline = -1;
    networkResponseCount = 0;
    status = networkStatus();
    MCP_RADIO_TX(this, QByteArray("##CN;\n"));
    port->write("##CN;\n");
}

void kenwoodCommander::lanDisconnected()
{
    qInfo() << QString("Disconnected from: %0:%1").arg(prefs.ipAddress).arg(prefs.controlLANPort);
    portConnected=false;
    if (keepAliveTimer != nullptr)
        keepAliveTimer->stop();

    // The radio has dropped the session, so close the audio streams rather
    // than leaving them running against a dead connection.
    stopRtpAudio();
    emit havePortError(errorType(prefs.ipAddress, "Got radio disconnected."));
    emit connectionLost();

    startReconnecting();
}

void kenwoodCommander::startReconnecting()
{
    if (!autoReconnect || port == nullptr)
        return;
    reconnecting = true;
    if (reconnectTimer == nullptr) {
        reconnectTimer = new QTimer(this);
        reconnectTimer->setInterval(5000);
        connect(reconnectTimer, &QTimer::timeout, this, [this]() {
            auto *socket = qobject_cast<QTcpSocket*>(port);
            if (socket == nullptr || socket->state() != QAbstractSocket::UnconnectedState)
                return;
            qInfo() << QString("Reconnecting to: %0:%1").arg(prefs.ipAddress).arg(prefs.controlLANPort);
            socket->connectToHost(prefs.ipAddress, prefs.controlLANPort);
        });
    }
    if (!reconnectTimer->isActive()) {
        qInfo() << "Will try the radio again every" << reconnectTimer->interval() / 1000 << "seconds until it answers";
        reconnectTimer->start();
    }
}

void kenwoodCommander::sendKeepAlive()
{
    if (!usingNativeLAN || port == nullptr || !portConnected || loginRequired)
        return;
    if (lastSentClock.isValid() && lastSentClock.elapsed() < keepAliveIdleMs)
        return;
    // Power status: a read every Kenwood answers, harmless to repeat.
    const QByteArray keepAlive("PS;");
    QMutexLocker locker(&serialMutex);
    MCP_RADIO_TX(this, keepAlive);
    if (port->write(keepAlive) != keepAlive.size())
        qInfo(logSerial()) << "Error writing to port";
    noteCommandsSent(keepAlive);
}

void kenwoodCommander::setNetworkAutoReconnect(bool enable)
{
    autoReconnect = enable;
    if (!enable) {
        if (reconnectTimer != nullptr)
            reconnectTimer->stop();
        return;
    }
    // Set before or after the connection is made; if the first attempt has
    // already failed, start retrying now.
    auto *socket = qobject_cast<QTcpSocket*>(port);
    if (usingNativeLAN && socket != nullptr && socket->state() == QAbstractSocket::UnconnectedState)
        startReconnecting();
}


void kenwoodCommander::closeComm()
{
    qInfo(logRig()) << "Closing rig comms";
    autoReconnect = false;
    if (keepAliveTimer != nullptr)
        keepAliveTimer->stop();
    if (reconnectTimer != nullptr)
        reconnectTimer->stop();
    stopRtpAudio();
    closeWfShareClient();
    if (port != nullptr)
    {
        // This is a deliberate close, so don't report it as a lost connection.
        disconnect(port, nullptr, this, nullptr);
        if (port->isOpen())
            port->close();
        delete port;
        port = nullptr;
    }
    portConnected=false;
}

void kenwoodCommander::commonSetup()
{
    // common elements between the two constructors go here:
    connect(port, &QIODevice::readyRead, this, &kenwoodCommander::receiveDataFromRig);

    if(port->open(QIODevice::ReadWrite))
    {
        portConnected = true;
    } else
    {
        if (network)
            emit havePortError(errorType(true, prefs.ipAddress, "Could not open port.\nPlease check Radio Access under Settings."));
        else
        {
            const QString reason = serialOpenFailureReason(qobject_cast<QSerialPort*>(port));
            qWarning(logSerial()) << "Could not open serial port" << rigSerialPort << ":" << reason;
            emit havePortError(errorType(true, rigSerialPort, QStringLiteral("Could not open serial port: %1").arg(reason)));
        }
        portConnected=false;
    }


    if (vsp.toLower() != "none") {
        qInfo(logRig()) << "Attempting to connect to VSP:" << vsp;
        vspPort = new vspHandler(vsp,this);
        // data from the VSP to the rig:
        connect(vspPort, SIGNAL(haveDataFromPort(QByteArray)), this, SLOT(dataFromVspClient(QByteArray)));
        // data from the rig to the VSP:
        connect(this, SIGNAL(haveDataFromRig(QByteArray)), vspPort, SLOT(receiveDataFromRigToVsp(QByteArray)));
    }

    if (tcpPort > 0) {
        tcp = new tcpServer(this);
        tcp->startServer(tcpPort);
        // data from the tcp port to the rig:
        connect(tcp, SIGNAL(receiveData(QByteArray)), this, SLOT(dataFromExternalClient(QByteArray)));
        connect(this, SIGNAL(haveDataFromRig(QByteArray)), tcp, SLOT(sendData(QByteArray)));
    }

    // This contains data FROM the server hopefully!
    connect(this, SIGNAL(dataForComm(QByteArray)), this, SLOT(handleNewData(QByteArray)));


    // Is this a network connection?



    // Minimum commands we need to find rig model and login
    rigCaps.commands.clear();
    rigCaps.commandsReverse.clear();
    rigCaps.commands.insert(funcTransceiverId,funcType(funcTransceiverId, QString("Transceiver ID"),"ID",0,999,false,false,true,false,3,false));
    rigCaps.commandsReverse.insert(QByteArray("ID"),funcTransceiverId);

    rigCaps.commands.insert(funcConnectionRequest,funcType(funcConnectionRequest, QString("Connection Request"),"##CN",0,1,false,false,true,true,1,false));
    rigCaps.commandsReverse.insert(QByteArray("##CN"),funcConnectionRequest);

    rigCaps.commands.insert(funcLogin,funcType(funcLogin, QString("Network Login"),"##ID",0,0,false,false,false,true,0,false));
    rigCaps.commandsReverse.insert(QByteArray("##ID"),funcLogin);

    rigCaps.commands.insert(funcLoginEnableDisable,funcType(funcLoginEnableDisable, QString("Enable/Disable Login"),"##UE",0,1,false,false,false,true,1,false));
    rigCaps.commandsReverse.insert(QByteArray("##UE"),funcLoginEnableDisable);

    rigCaps.commands.insert(funcTXInhibit,funcType(funcTXInhibit, QString("Transmit Inhibit"),"##TI",0,1,false,false,false,true,1,false));
    rigCaps.commandsReverse.insert(QByteArray("##TI"),funcTXInhibit);

    rigCaps.commands.insert(funcPowerControl,funcType(funcPowerControl, QString("Power Control"),"PS",0,1,false,false,false,true,1,false));
    rigCaps.commandsReverse.insert(QByteArray("PS"),funcPowerControl);

    connect(queue,SIGNAL(haveCommand(funcs,QVariant,uchar)),this,SLOT(receiveCommand(funcs,QVariant,uchar)));
    connect(queue,SIGNAL(haveRawCommand(QByteArray,uchar)),this,SLOT(receiveRawExternalCommand(QByteArray,uchar)));

    emit commReady();
}

namespace {

QList<QByteArray> takeCompleteTerminatedCommands(QByteArray &buffer, const QByteArray &data)
{
    QList<QByteArray> commands;
    buffer.append(data);

    int terminator = buffer.indexOf(';');
    while (terminator >= 0) {
        const QByteArray command = buffer.left(terminator).trimmed();
        if (!command.isEmpty())
            commands.append(command);
        buffer.remove(0, terminator + 1);
        terminator = buffer.indexOf(';');
    }

    if (buffer.size() > 4096) {
        qWarning(logSerial()) << "Dropping unterminated external CAT data";
        buffer.clear();
    }

    return commands;
}

// The AC (tuner) command is P1 P2 P3: P1 is the RX ATU, P2 the TX ATU and P3
// tuning, mapped to tunerOff (TX ATU off), tunerOn (on, not tuning) and
// tunerTuning. The rig file's Bytes gives the number of digits; P2 and P3 are
// always the last two.
bool tunerValueFromDigits(const QByteArray &digits, uchar *value)
{
    if (digits.size() < 2)
        return false;
    for (const char c : digits) {
        if (c < '0' || c > '9')
            return false;
    }

    if (digits.at(digits.size() - 1) != '0')
        *value = tunerTuning;
    else
        *value = (digits.at(digits.size() - 2) != '0') ? tunerOn : tunerOff;
    return true;
}

QByteArray tunerDigitsFromValue(uchar value, int width)
{
    // The radio ignores P1 when setting and the manuals say to send 1; the
    // RX ATU is set with the EX menu instead.
    QByteArray digits(width, '1');
    digits[width - 2] = (value != tunerOff) ? '1' : '0';
    digits[width - 1] = (value == tunerTuning) ? '1' : '0';
    return digits;
}

// The CW pitch command counts 5 Hz steps up from 300 Hz (000 is 300 Hz, 160 is
// 1100 Hz). wfview carries the pitch in Hz.
constexpr int cwPitchBaseHz = 300;
constexpr int cwPitchStepHz = 5;

ushort cwPitchHzFromSteps(int steps)
{
    return ushort(cwPitchBaseHz + qMax(0, steps) * cwPitchStepHz);
}

int cwPitchStepsFromHz(int hz)
{
    return qMax(0, qRound(double(hz - cwPitchBaseHz) / cwPitchStepHz));
}

// SL (Filter Width) IDs are mode-dependent; the rig file's Widths table maps
// each mode register's IDs to a passband width in Hz.
bool filterWidthHzFromId(const std::vector<widthsType> &widths, uchar modeReg, int id, ushort *hz)
{
    for (const auto &w : widths) {
        if (((w.bands >> modeReg) & 0x01) && w.num == id) {
            *hz = w.hz;
            return true;
        }
    }
    return false;
}

// Nearest table ID for a width in Hz, or -1 if the mode has no table entries.
int filterWidthIdFromHz(const std::vector<widthsType> &widths, uchar modeReg, int hz)
{
    int bestId = -1;
    int bestDiff = 0;
    for (const auto &w : widths) {
        if (!((w.bands >> modeReg) & 0x01))
            continue;
        const int diff = qAbs(int(w.hz) - hz);
        if (bestId < 0 || diff < bestDiff) {
            bestId = w.num;
            bestDiff = diff;
        }
    }
    return bestId;
}

bool isAmOrFmMode(rigMode_t mk)
{
    return mk == modeAM || mk == modeAM_D || mk == modeFM || mk == modeDATAFM;
}

// In AM/FM the SH command sets the receive high-cut frequency rather than an IF
// shift (TS-890 PC command reference, SH). Returns the high cut in Hz for an
// SH ID, or 0 if the ID or mode has no high cut.
int amFmHighCutHzFromId(rigMode_t mk, int id)
{
    if (mk == modeAM || mk == modeAM_D) {
        // 000-010: 2.0-3.0 kHz in 100 Hz steps, then 3.5, 4.0, 5.0 kHz.
        static const int amHigh[] = { 3500, 4000, 5000 };
        if (id >= 0 && id <= 10)
            return 2000 + (id * 100);
        if (id >= 11 && id <= 13)
            return amHigh[id - 11];
    } else if (mk == modeFM || mk == modeDATAFM) {
        // 000-020: 1000-3000 Hz in 100 Hz steps, then 3400, 4000, 5000 Hz.
        static const int fmHigh[] = { 3400, 4000, 5000 };
        if (id >= 0 && id <= 20)
            return 1000 + (id * 100);
        if (id >= 21 && id <= 23)
            return fmHigh[id - 21];
    }
    return 0;
}

QByteArray joinTerminatedCommands(const QList<QByteArray> &commands)
{
    QByteArray data;
    for (const QByteArray &command : commands) {
        data.append(command);
        data.append(';');
    }
    return data;
}

}

void kenwoodCommander::dataFromVspClient(QByteArray data)
{
    const QList<QByteArray> commands = takeCompleteTerminatedCommands(vspInputBuffer, data);
    processExternalCommands(commands);
}

void kenwoodCommander::dataFromExternalClient(QByteArray data)
{
    const QList<QByteArray> commands = takeCompleteTerminatedCommands(tcpInputBuffer, data);
    processExternalCommands(commands);
}

void kenwoodCommander::processExternalCommands(const QList<QByteArray> &commands)
{
    if (commands.isEmpty())
        return;

    if (vspQueueEnabled && queue != nullptr) {
        bool queuedAny = false;

        for (int commandIndex = commands.size() - 1; commandIndex >= 0; --commandIndex) {
            const QByteArray d = commands.at(commandIndex);

            funcs func = funcNone;
            int matchedLength = 0;
            for (int i = d.length(); i > 0; --i) {
                auto it = rigCaps.commandsReverse.constFind(d.left(i));
                if (it != rigCaps.commandsReverse.constEnd()) {
                    func = it.value();
                    matchedLength = i;
                    break;
                }
            }

            if (func != funcNone && matchedLength == d.size()) {
                queue->add(externalCommandPriority(func), func, false, 0);
            } else if (func != funcNone && rigCaps.commands.contains(func)) {
                const funcType type = rigCaps.commands.value(func);
                const QByteArray payload = d.mid(matchedLength);
                if (!queueParsedExternalCommand(func, type, payload, 0, d + ';'))
                    queue->add(externalCommandPriority(func), queueItem(d + ';', 0));
            } else {
                queue->add(externalCommandPriority(func), queueItem(d + ';', 0));
            }
            queuedAny = true;
        }

        if (queuedAny)
            return;
    }

    receiveRawExternalCommand(joinTerminatedCommands(commands), 0);
}

bool kenwoodCommander::queueParsedExternalCommand(funcs func, const funcType &type, const QByteArray &payload, uchar receiver, const QByteArray &rawCommand)
{
    Q_UNUSED(rawCommand)
    if (queue == nullptr || payload.isEmpty())
        return false;

    QByteArray d = payload;
    QVariant value;
    funcs queueFunc = func;
    bool ok = false;

    switch (func) {
    case funcUnselectedFreq:
    case funcSelectedFreq:
    {
        freqt f;
        f.Hz = d.toULongLong(&ok);
        if (ok) {
            f.MHzDouble = f.Hz / 1000000.0;
            value.setValue(f);
        }
        break;
    }
    case funcUnselectedMode:
    case funcSelectedMode:
    {
        if (!d.isEmpty()) {
            const uchar reg = kenwoodModeRegister(QChar(d.at(0)));
            for (auto &m : rigCaps.modes) {
                if (m.reg == reg) {
                    value.setValue(m);
                    ok = true;
                    break;
                }
            }
        }
        break;
    }
    case funcDataMode:
    {
        queueFunc = funcSelectedMode;
        modeInfo mi = queue->getCache(queueFunc, receiver).value.value<modeInfo>();
        if (!d.isEmpty()) {
            mi.data = uchar(d.at(0) - NUMTOASCII);
            value.setValue(mi);
            ok = true;
        }
        break;
    }
    case funcIFFilter:
    {
        queueFunc = funcSelectedMode;
        modeInfo mi = queue->getCache(queueFunc, receiver).value.value<modeInfo>();
        if (!d.isEmpty()) {
            mi.filter = uchar(d.at(0) - NUMTOASCII);
            value.setValue(mi);
            ok = true;
        }
        break;
    }
    case funcAntenna:
    {
        if (d.size() >= 2) {
            antennaInfo ant;
            ant.antenna = uchar(d.at(0) - NUMTOASCII);
            ant.rx = bool(d.at(1) - NUMTOASCII);
            value.setValue(ant);
            ok = true;
        }
        break;
    }
    case funcDATAOffMod:
    case funcDATA1Mod:
    {
        const int reg = d.toInt(&ok);
        if (ok) {
            ok = false;
            for (auto &input : rigCaps.inputs) {
                if (input.reg == reg) {
                    value.setValue(input);
                    ok = true;
                    break;
                }
            }
        }
        break;
    }
    case funcSetTransmit:
        queueFunc = funcTransceiverStatus;
        value.setValue(true);
        ok = true;
        break;
    case funcSetReceive:
        queueFunc = funcTransceiverStatus;
        value.setValue(false);
        ok = true;
        break;
    case funcMonitor:
    case funcRitStatus:
    case funcCompressor:
    case funcVox:
    case funcRepeaterTSQL:
    case funcScopeOnOff:
    case funcScopeHold:
    case funcOverflowStatus:
    case funcSMeterSqlStatus:
    case funcSplitStatus:
        value.setValue(d.mid(0, 1).toUShort(&ok) != 0);
        break;
    case funcRepeaterTone:
        // TS-590 is 0/1, TS-890 is 0=off, 1=tone, 2=CTCSS
        value.setValue<uchar>(d.mid(0, 1).toUShort(&ok));
        break;
    case funcIFShift:
    case funcPBTInner:
    case funcPBTOuter:
    case funcFilterWidth:
        value.setValue<ushort>(d.mid(0, type.bytes).toUShort(&ok));
        break;
    case funcAGCTimeConstant:
    case funcMemorySelect:
    case funcRfGain:
    case funcMicGain:
    case funcRFPower:
    case funcSquelch:
    case funcMonitorGain:
    case funcKeySpeed:
    case funcScopeRef:
    case funcScopeEdge:
    case funcAttenuator:
    case funcPreamp:
    case funcNoiseBlanker:
    case funcNoiseReduction:
    case funcAGC:
    case funcPowerControl:
    case funcLANModLevel:
    case funcUSBModLevel:
    case funcACCAModLevel:
    case funcACCBModLevel:
    case funcFilterShape:
    case funcRoofingFilter:
    case funcAfGain:
    case funcBreakIn:
        value.setValue<uchar>(d.mid(0, type.bytes).toUShort(&ok));
        break;
    case funcTunerStatus:
    {
        uchar tuner = 0;
        ok = tunerValueFromDigits(d.mid(0, type.bytes), &tuner);
        if (ok)
            value = QVariant::fromValue<uchar>(tuner);
        break;
    }
    case funcCwPitch:
    {
        const int steps = d.mid(0, type.bytes).toInt(&ok);
        if (ok)
            value.setValue<ushort>(cwPitchHzFromSteps(steps));
        break;
    }
    default:
        return false;
    }

    if (!ok || !value.isValid())
        return false;

    queue->add(externalCommandPriority(queueFunc), queueItem(queueFunc, value, false, receiver));
    return true;
}

void kenwoodCommander::receiveRawExternalCommand(QByteArray data, uchar receiver)
{
    Q_UNUSED(receiver)
    if (!portConnected || port == nullptr)
        return;

    QMutexLocker locker(&serialMutex);
    MCP_RADIO_TX(this, data);
    port->write(data);
    noteCommandsSent(data);
}



void kenwoodCommander::process()
{
    // new thread enters here. Do nothing but do check for errors.
}


void kenwoodCommander::receiveBaudRate(quint32 baudrate)
{
    Q_UNUSED(baudrate)
}

void kenwoodCommander::setPTTType(pttType_t ptt)
{
    Q_UNUSED(ptt)
}

void kenwoodCommander::setRigID(quint16 rigID)
{
    Q_UNUSED(rigID)
}

void kenwoodCommander::setCIVAddr(quint16 civAddr)
{
    Q_UNUSED(civAddr)
}

void kenwoodCommander::powerOn()
{
    if (!loginRequired) {
        qDebug(logRig()) << "Power ON command in kenwoodCommander to be sent to rig: ";
        QByteArray d;
        quint8 cmd = 1;

        if (getCommand(funcPowerControl,d,cmd,0).cmd == funcNone)
        {
            d.append("PS");
        }

        d.append(QString("%0;").arg(cmd).toLatin1());
        QMutexLocker locker(&serialMutex);
        if (portConnected) {
            MCP_RADIO_TX(this, d);
            port->write(d);
            lastCommand.data = d;
        }
    }
}

void kenwoodCommander::powerOff()
{
    if (!loginRequired) {
        qDebug(logRig()) << "Power OFF command in kenwoodCommander to be sent to rig: ";
        QByteArray d;
        quint8 cmd = 0;
        if (getCommand(funcPowerControl,d,cmd,0).cmd == funcNone)
        {
            d.append("PS");
        }

        d.append(QString("%0;").arg(cmd).toLatin1());
        QMutexLocker locker(&serialMutex);
        if (portConnected) {
            MCP_RADIO_TX(this, d);
            port->write(d);
            lastCommand.data = d;
        }
    }
}




void kenwoodCommander::handleNewData(const QByteArray& data)
{
    QMutexLocker locker(&serialMutex);

    // A network radio that has dropped the session, or is still logging in,
    // refuses commands; drop them rather than write to a dead socket.
    if (port == nullptr || !portConnected || (usingNativeLAN && loginRequired)) {
        if (!clientDataDropLogged) {
            qInfo(logSerial()) << "Radio not connected yet: dropping client commands until it is";
            clientDataDropLogged = true;
        }
        return;
    }
    clientDataDropLogged = false;

    if (port->write(data) != data.size())
    {
        qInfo(logSerial()) << "Error writing to port";
    }
    noteCommandsSent(data);
}

// The bandscope output setting (DD0) for a network connection.
uchar kenwoodCommander::networkScopeSetting() const
{
    if (connType == connectionWAN)
        return 3;
    if (connType == connectionWiFi)
        return 2;
    return 1; // connectionLAN, and the safe default for any unknown type
}


void kenwoodCommander::noteCommandsSent(const QByteArray &data)
{
    lastSentClock.start();
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (const QByteArray &command : data.split(';')) {
        const QByteArray trimmed = command.trimmed();
        if (trimmed.isEmpty())
            continue;
        // The network login carries the password: never keep it for the log.
        if (trimmed.startsWith("##ID"))
            recentCommands.append({now, QByteArrayLiteral("##ID<hidden>;")});
        else
            recentCommands.append({now, command + ';'});
    }
    while (recentCommands.size() > 12)
        recentCommands.removeFirst();
}

QString kenwoodCommander::recentCommandsText() const
{
    const qint64 since = QDateTime::currentMSecsSinceEpoch() - 1000;
    QStringList list;
    for (const sentCommand &sent : recentCommands) {
        if (sent.ms >= since)
            list.append(QString::fromLatin1(sent.data.trimmed()));
    }
    return list.isEmpty() ? QStringLiteral("none") : list.join(QLatin1Char(' '));
}

void kenwoodCommander::setCenteredScopeRange(uchar receiver)
{
    double span = 0.0;
    const uchar spanReg = queue->getCache(funcScopeSpan, receiver).value.value<centerSpanData>().reg;
    for (const auto &s : rigCaps.scopeCenterSpans)
    {
        if (s.reg == spanReg)
            span = double(s.freq) / 1000000.0;
    }

    vfo_t vfo = queue->getCache(funcSelectVFO, receiver).value.value<vfo_t>();
    // Radios such as the TS-890S centre the transmit spectrum on the transmit frequency, which in split
    // is the other VFO. Back on receive, or with split off, the range follows the receive VFO again.
    if (rigCaps.scopeCenterFollowsTx && isTransmitting && queue->getCache(funcSplitStatus, receiver).value.toBool())
        vfo = (vfo == vfoA) ? vfoB : vfoA;

    const double freq
        = queue->getCache(vfo == vfoA ? funcSelectedFreq : funcUnselectedFreq, receiver).value.value<freqt>().MHzDouble;
    currentScope.startFreq = freq - (span / 2);
    currentScope.endFreq = freq + (span / 2);
    scopeRangeFromVfo = true;
}

void kenwoodCommander::setTransmitting(bool transmitting, uchar receiver)
{
    if (isTransmitting == transmitting)
        return;
    isTransmitting = transmitting;

    // Move the range now rather than at the next range poll, which is slowed while transmitting.
    if (rigCaps.scopeCenterFollowsTx && scopeRangeFromVfo)
        setCenteredScopeRange(receiver);
}

void kenwoodCommander::recordNetworkCommand(const QByteArray& command)
{
    if (!usingNativeLAN || command.isEmpty())
        return;

    pendingNetworkCommands.insert(command, QDateTime::currentDateTimeUtc());
}

void kenwoodCommander::updateNetworkTiming(const QByteArray& command)
{
    if (!usingNativeLAN || command.isEmpty())
        return;

    const auto it = pendingNetworkCommands.constFind(command);
    if (it == pendingNetworkCommands.constEnd())
        return;

    const qint64 rtt = it.value().msecsTo(QDateTime::currentDateTimeUtc());
    pendingNetworkCommands.remove(command);
    if (rtt < 0)
        return;

    if (networkRttBaseline < 0)
        networkRttBaseline = rtt;

    status.networkLatency = status.networkLatency == 0
            ? quint32(rtt)
            : quint32((status.networkLatency * 3 + quint32(rtt)) / 4);
    status.timeDifference = rtt - networkRttBaseline;
    status.packetsSent = ++networkResponseCount;
    status.packetsLost = 0;

    const QDateTime now = QDateTime::currentDateTimeUtc();
    if (!lastNetworkStatusUpdate.isValid() || lastNetworkStatusUpdate.msecsTo(now) >= 250) {
        lastNetworkStatusUpdate = now;
        emit haveStatusUpdate(status);
    }
}


funcType kenwoodCommander::getCommand(funcs func, QByteArray &payload, int value, uchar receiver)
{
    funcType cmd;

    // Value is set to INT_MIN by default as this should be outside any "real" values
    auto it = this->rigCaps.commands.find(func);
    if (it != this->rigCaps.commands.end())
    {
        if (value == INT_MIN || (value>=it.value().minVal && value <= it.value().maxVal))
        {
            /*
            if (value == INT_MIN)
                qDebug(logRig()) << QString("%0 with no value (get)").arg(funcString[func]);
            else
                qDebug(logRig()) << QString("%0 with value %1 (Range: %2-%3)").arg(funcString[func]).arg(value).arg(it.value().minVal).arg(it.value().maxVal);
            */
            cmd = it.value();
            payload.append(cmd.data);
        }
        else if (value != INT_MIN)
        {
            qDebug(logRig()) << QString("Value %0 for %1 is outside of allowed range (%2-%3)").arg(value).arg(funcString[func]).arg(it.value().minVal).arg(it.value().maxVal);
        }
    } else {
        // Don't try this command again as the rig doesn't support it!
        qDebug(logRig()) << "Removing unsupported command from queue" << funcString[func] << "VFO" << receiver;
        this->queue->del(func,receiver);

    }
    return cmd;
}

void kenwoodCommander::receiveDataFromRig()
{
    if (portConnected) {
        const QByteArray in = port->readAll();
        parseData(in);
        emit haveDataFromRig(in);
        emit haveDataForServer(in);
    }
}


void kenwoodCommander::parseData(QByteArray data)
{
    funcs func = funcNone;
    funcType type;

    // Handle partially received command (missing terminating ;), queue it for next run.
    if (!data.endsWith(";"))
    {
        partial.append(data);
        return;
    }

    if (!partial.isEmpty()) {
        data.prepend(partial);
        partial.clear();
    }

    QList<QByteArray> commands = data.split(';');
    QByteArray cmdFull;
    for (auto &d: commands) {
        if (d.isEmpty())
            continue;
        //qInfo(logRig()) << "from rig:" << d;
        uchar receiver = 0; // Used for Dual/RX
        cmdFull = d; // save the complete cmd for debug later.

        // Each command is looked up afresh: one that matches nothing must not
        // be handled as the previous one (often a scope sweep).
        func = funcNone;
        int count = 0;
        for (int i=d.length();i>0;i--)
        {
            auto it = rigCaps.commandsReverse.find(d.left(i));
            if (it != rigCaps.commandsReverse.end())
            {
                func = it.value();
                count = i;
                updateNetworkTiming(d.left(i));
                break;
            }
        }

        if (!rigCaps.commands.contains(func)) {
            // Don't warn if we haven't received rigCaps yet
            if (haveRigCaps)
                qInfo(logRig()) << "Unsupported command received from rig" << d << "Check rig file";
            continue;
        } else {
            type = this->rigCaps.commands.find(func).value();
        }

        d.remove(0,count);

        QVector<memParserFormat> memParser;
        QVariant value;
        switch (func)
        {
        case funcUnselectedFreq:
        case funcSelectedFreq:
        {
            freqt f;
            bool ok=false;
            f.Hz = d.toULongLong(&ok);
            if (ok)
            {
                f.MHzDouble = f.Hz/1000000.0;
                if (func == funcSelectedFreq && memoryModeActive && memoryModeFreq.Hz != 0)
                    value.setValue(memoryModeFreq); // FA is VFO A, not the memory channel.
                else
                    value.setValue(f);
            }
            break;
        }
        case funcUnselectedMode:
        case funcSelectedMode:
        {
            modeInfo mi = queue->getCache(func,receiver).value.value<modeInfo>();
            for (auto& m: rigCaps.modes)
            {
                if (!d.isEmpty() && m.reg == kenwoodModeRegister(QChar(d.at(0))))
                {
                    if (mi.reg != m.reg)
                    {
                        // Mode has changed.
                        mi.reg=m.reg;
                        mi.VFO=m.VFO;
                        mi.bwMax=m.bwMax;
                        mi.mk=m.mk;
                        mi.name=m.name;
                        mi.pass=m.pass;
                    }
                    value.setValue(mi);
                    break;
                }
            }
            break;
        }
        case funcDataMode:
        {
            func = funcSelectedMode;
            modeInfo mi = queue->getCache(func,receiver).value.value<modeInfo>();
            mi.data = uchar(d.at(0) - NUMTOASCII);
            value.setValue(mi);
            break;
        }
        case funcIFFilter:
        {
            func = funcSelectedMode;
            modeInfo mi = queue->getCache(func,receiver).value.value<modeInfo>();
            mi.filter = uchar(d.at(0) - NUMTOASCII);
            value.setValue(mi);
            break;
        }
        case funcAntenna:
            antennaInfo a;
            a.antenna = uchar(d.at(0) - NUMTOASCII);
            a.rx = uchar(d.at(1) - NUMTOASCII);
            value.setValue(a);
            break;
        case funcDATAOffMod:
        case funcDATA1Mod:
        {
            for (auto &r: rigCaps.inputs)
            {
                if (r.reg == d.toInt())
                {
                    value.setValue(r);
                    break;
                }
            }
            break;
        }            
       case funcTransceiverStatus:
        {
            // This is a response to the IF command which contains a wealth of information
            // We could use this for various things if we want.
            // It doesn't work when in data mode though!
            bool ok=false;
            short rit = d.mid(16,5).toShort(&ok);
            if (ok) {
                value.setValue(rit);
                if (!ritLastStep.isValid() || ritLastStep.elapsed() > ritResyncHoldoffMs)
                    ritOffset = rit;
                queue->receiveValue(funcRitFreq,QVariant::fromValue(rit),receiver);
            }

            queue->receiveValue(funcRitStatus,QVariant::fromValue(bool(d.at(21) - NUMTOASCII)),receiver);

            // P10 (index 28) is 0/1 for VFO A/B and 2 for memory. In memory mode FA keeps
            // reporting VFO A, so use the operating frequency in P1 as the selected frequency.
            if (d.length() > 28) {
                const bool memMode = (d.at(28) == '2');
                if (memMode != memoryModeActive) {
                    memoryModeActive = memMode;
                    emit haveMemoryMode(memoryModeActive, receiver);
                }
                bool freqOk = false;
                const quint64 hz = d.mid(0,11).toULongLong(&freqOk);
                if (memoryModeActive && freqOk && hz != 0) {
                    memoryModeFreq.Hz = hz;
                    memoryModeFreq.MHzDouble = hz / 1000000.0;
                    queue->receiveValue(funcSelectedFreq,QVariant::fromValue(memoryModeFreq),receiver);
                }
            }

            // This is PTT status
            value.setValue(bool(d.at(26) - NUMTOASCII));
            setTransmitting(value.toBool(), receiver);
            break;
        }
        case funcSetTransmit:
            func = funcTransceiverStatus;
            value.setValue(bool(true));
            setTransmitting(true, receiver);
            break;
        case funcSetReceive:
            func = funcTransceiverStatus;
            value.setValue(bool(false));
            setTransmitting(false, receiver);
            break;
        case funcIFShift:
        {
            const ushort id = d.mid(0,type.bytes).toUShort();
            const auto m = queue->getCache(funcSelectedMode,receiver).value.value<modeInfo>();
            if (type.data.startsWith("SH") && isAmOrFmMode(m.mk)) {
                // In AM/FM, SH is the receive high cut, not a shift. Report the
                // passband (carrier +/- high cut) as the filter width so it is
                // handled like any other radio's AM/FM filter width.
                // TODO: add low cut support (SL in AM/FM is the low-cut
                // frequency, which notches out carrier +/- low cut).
                const int highCut = amFmHighCutHzFromId(m.mk, id);
                if (highCut > 0) {
                    func = funcFilterWidth;
                    value.setValue<ushort>(ushort(highCut * 2));
                }
                break;
            }
            value = QVariant::fromValue<ushort>(id);
            break;
        }
        case funcPBTInner:
        case funcPBTOuter:
            value.setValue<ushort>(d.mid(0,type.bytes).toUShort());
            break;
        case funcFilterWidth: {
            // SL is a passband width only in SSB/CW/FSK/PSK; the rig file's
            // Widths table has no entries for AM/FM, where SL is the low cut
            // (the AM/FM width comes from SH, above), so nothing is reported.
            const auto m = queue->getCache(funcSelectedMode,receiver).value.value<modeInfo>();
            ushort width = 0;
            if (filterWidthHzFromId(rigCaps.widths, m.reg, d.toInt(), &width))
                value = QVariant::fromValue<ushort>(width);
            break;
        }
        case funcMeterType:
            break;
        case funcXitFreq:
        case funcRitFreq:
            break;
        case funcMonitor:
        case funcRitStatus:
        case funcCompressor:
        case funcVox:
        case funcRepeaterTSQL:
        case funcScopeOnOff:
        case funcScopeHold:
        case funcOverflowStatus:
        case funcSMeterSqlStatus:
        case funcSplitStatus:
        case funcCWDecodeEnable:
        case funcCWDecodeDisplay:
            value.setValue<bool>(d.at(0) - NUMTOASCII);
            break;
        case funcRepeaterTone:
            // TS-590 is 0/1, TS-890 is 0=off, 1=tone, 2=CTCSS
            value.setValue<uchar>(d.at(0) - NUMTOASCII);
            break;
        case funcCWDecodeThreshold:
        case funcCWDecodeFilter:
            value.setValue<uchar>(d.toUShort());
            break;
        case funcCWAutoTune:
            // Momentary; any tuning-in-progress report has no state worth keeping.
            break;
        case funcAfGain:
            value.setValue<uchar>(d.toUShort());
            break;
        case funcBreakIn:
            value.setValue<uchar>(d.toUShort());
            break;
        case funcCwPitch:
            value.setValue<ushort>(cwPitchHzFromSteps(d.mid(0, type.bytes).toInt()));
            break;
        // These are numbers, as they might contain other info, only extract type.bytes len of data.
        case funcTunerStatus:
        {
            uchar tuner = 0;
            if (tunerValueFromDigits(d.mid(0, type.bytes), &tuner))
                value = QVariant::fromValue<uchar>(tuner);
            else
                qWarning(logRig()) << "Cannot decode tuner status" << cmdFull
                                   << "- check Bytes for Tuner/ATU Status in the rig file";
            break;
        }
        case funcAGCTimeConstant:
        case funcMemorySelect:
        case funcRfGain:
        case funcMicGain:
        case funcRFPower:
        case funcSquelch:
        case funcMonitorGain:
        case funcKeySpeed:
        case funcScopeRef:
        case funcScopeEdge:
        case funcAttenuator:
        case funcPreamp:
        case funcNoiseBlanker:
        case funcNoiseReduction:
        case funcAGC:
        case funcPowerControl:
        case funcLANModLevel:
        case funcUSBModLevel:
        case funcACCAModLevel:
        case funcACCBModLevel:
        case funcFilterShape:
        case funcRoofingFilter:
            value.setValue<uchar>(d.mid(0,type.bytes).toUShort());
            break;
        case funcCompressorLevel:
            // We only want the second value.
            value.setValue<uchar>(d.mid(type.bytes,type.bytes).toUShort());
            break;
        case funcScopeSpan:
            for (auto &s: rigCaps.scopeCenterSpans)
            {
                if (s.reg == (d.at(0) - NUMTOASCII) )
                {
                    value.setValue(s);
                }
            }
            break;
#if defined __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#endif
        case funcSMeter:
            if (isTransmitting)
            {
                func = funcPowerMeter;
                value.setValue(getMeterCal(meterPower,d.toUShort()));
            }
            else
            {
                value.setValue(getMeterCal(meterS,d.toUShort()));
            }
            break;
        case funcSWRMeter:
            value.setValue(getMeterCal(meterSWR,d.toUShort()));
            break;
        case funcALCMeter:
            value.setValue(getMeterCal(meterALC,d.toUShort()));
            break;
        case funcCompMeter:
            value.setValue(getMeterCal(meterComp,d.toUShort()));
            break;
        case funcVdMeter:
            value.setValue(getMeterCal(meterVoltage,d.toUShort()));
            break;
        case funcIdMeter:
            value.setValue(getMeterCal(meterCurrent,d.toUShort()));
            break;
            // TS-590 uses 0-30 for meters (TS-890 uses 70), Icom uses 0-255.
            //value.setValue<uchar>(d.toUShort() * (255/(type.maxVal-type.minVal)));
            //qDebug(logRig()) << "Meter value received: value: " << value << "raw: " << d.toUShort() << "Meter type: " << func;
            //break;
#if defined __GNUC__
#pragma GCC diagnostic pop
#endif
        case funcMemoryContents:
        // Contains the contents of the rig memory
        {
            qDebug() << "Received mem:" << d;
            memoryType mem;
            if (parseMemory(d,&rigCaps.memParser,&mem)) {
                value.setValue(mem);
            }
            break;
        }
        case funcToneFreq:
        case funcTSQLFreq:
        {
            for (const auto &t: rigCaps.ctcss)
            if (d.toUShort() == t.tone) {
                value.setValue(t);
            }
            break;
        }
        case funcTransceiverId:
        {
            quint8 model = uchar(d.toUShort());
            value.setValue(model);
            if (!this->rigCaps.modelID || model != this->rigCaps.modelID)
            {
                if (this->rigList.contains(model))
                {
                    this->rigCaps.modelID = this->rigList.find(model).key();
                }
                qInfo(logRig()) << QString("Have new rig ID: %0").arg(this->rigCaps.modelID);
                determineRigCaps();
            }
            break;
        }
        // These contain freq/mode/data information, might be useful?
        case funcRXFreqAndMode:
        case funcTXFreqAndMode:
            break;
        case funcVFOASelect:
        case funcVFOBSelect:
        case funcMemoryMode:
            // Track memory mode so FA (VFO A) isn't shown as the operating frequency.
            // The frequency itself comes from the next IF reply.
            memoryModeActive = (func == funcMemoryMode);
            memoryModeFreq = freqt();
            emit haveMemoryMode(memoryModeActive, receiver);
            break;
        case funcConnectionRequest:
            qInfo() << "Received connection request command";
            // Send the login now rather than through the queue: wfserver
            // keeps its queue stopped and talks to the commander directly, so
            // a queued login never went out and every command waited for it.
            receiveCommand(funcLogin, QVariant::fromValue(prefs), 0);
            break;
        case funcLogin:
        {
            if (d.at(0) - NUMTOASCII == 0) {
                emit havePortError(errorType(true, prefs.ipAddress, "Invalid Username/Password"));
            }
            loginRequired = false;
            qInfo(logRig()) << "Received login reply with command:" <<funcString[func] << "data" << d << (d.toInt()?"Successful":"Failure");
            if (reconnecting) {
                reconnecting = false;
                if (lastVoipMode >= 0) {
                    qInfo(logRig()) << "Reconnected: asking the radio for its audio stream again";
                    receiveCommand(funcVOIP, QVariant::fromValue<uchar>(uchar(lastVoipMode)), 0);
                }
            }
            break;
        }
        case funcTXInhibit:
            qInfo(logRig()) << "Received" << funcString[func] << "with value" << d << (d.toInt()?"TX Authorized":"TX Inhibited");
            if (d.toInt()==0)
            {
                this->txSetup.sampleRate=0; // Disable TX audio.
            }
            break;
        case funcLoginEnableDisable:
            qInfo(logRig()) << "Received" << funcString[func] << "with value" << d << (d.toInt()?"Enabled":"Disabled");
            break;
#if defined __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#endif
        case funcScopeFixedEdgeFreq:
            currentScope.fixedEdge = d.at(0) - NUMTOASCII;
        case funcScopeRange:
        {
            int start=0;

            if (func == funcScopeFixedEdgeFreq)
                start=1;
            else
                currentScope.fixedEdge = 0;

            currentScope.valid=false;
            currentScope.oor = 0;   // No easy way to get OOR unless we calculate it.
            currentScope.receiver = 0;
            if (queue->getCache(funcScopeMode,receiver).value.value<uchar>() == 0x0)
            {
                // We are in center mode so the scope range doesn't tell us anything!
                setCenteredScopeRange(receiver);
            } else {
                scopeRangeFromVfo = false;
                currentScope.startFreq = double(d.mid(start,8).toULongLong())/1000000.0;
                currentScope.endFreq = double(d.mid(start+8,8).toULongLong())/1000000.0;
            }
            //qInfo() << "Range:" << d << "is" << currentScope.startFreq << "/" << currentScope.endFreq;
            break;
        }
#if defined __GNUC__
#pragma GCC diagnostic pop
#endif
        case funcScopeMode:
            value.setValue<uchar>(d.at(0) - NUMTOASCII);
            currentScope.mode = uchar(d.at(0) - NUMTOASCII);
            break;
        case funcScopeWaveData:
        {
            currentScope.data.clear();
            for (int i=0;i<d.length();i=i+2)
            {
                bool ok;
                currentScope.data.append(uchar(rigCaps.spectAmpMax-(d.mid(i,2).toShort(&ok,16))));
            }
            currentScope.valid=true;
            value.setValue(currentScope);
            break;
        }
        case funcUSBScope:
        case funcScopeInfo:
        {
            short s = d.mid(0,2).toShort();
            if (s == 0)
            {
                scopeSplit=0;
                currentScope.data.clear();
                if (func == funcScopeInfo)
                {
                    // The LAN scope header carries the radio's own range.
                    scopeRangeFromVfo = false;
                    currentScope.valid=false;
                    currentScope.receiver = 0;
                    currentScope.mode=uchar(d.at(2) - NUMTOASCII);
                    currentScope.oor = bool(d.at(25) - NUMTOASCII);
                    if (currentScope.mode == 0) {
                        quint32 span = double(d.mid(3,11).toULongLong());
                        quint32 center = double(d.mid(14,11).toULongLong());
                        currentScope.startFreq = double(center - (span/2))/1000000.0;
                        currentScope.endFreq = double(center + (span/2))/1000000.0;
                    } else {
                        currentScope.startFreq = double(d.mid(3,11).toULongLong())/1000000.0;
                        currentScope.endFreq = double(d.mid(14,11).toULongLong())/1000000.0;
                    }
                    return;
                }
            }

            for (int i=2;i<d.length();i=i+2)
            {
                bool ok;
                currentScope.data.append(uchar(rigCaps.spectAmpMax-(d.mid(i,2).toShort(&ok,16))));
            }

            scopeSplit++;

            if (scopeSplit == rigCaps.spectSeqMax) {
                currentScope.valid=true;
                value.setValue(currentScope);
                func = funcScopeWaveData;
            }
            break;
        }
        case funcScopeClear:
            currentScope.data.clear();
            currentScope.valid=false;
            break;
        case funcCWDecode:
            value.setValue<QString>(d);
            break;
        case funcRXEqualizer:
        case funcTXEqualizer:
            qInfo(logRig()) << "Received" << funcString[func] << "values" << d;
            // M0VSE deal with these in some way when we add a rig EQ panel?
            break;
        case funcVOIP:
            qInfo(logRig()) << "Recieved VOIP response:" << d.toInt();
            if (d.toInt())
                startRtpAudio(false);
            break;
        case funcVOIPBuffer:
            qInfo(logRig()) << "The radio's VoIP jitter buffer is" << d.toInt() * 20 << "ms";
            break;
        case funcFilterControlSSB:
        case funcFilterControlData:
            value.setValue<bool>(d.right(type.bytes).toUShort() != 0);
            break;
        case funcFA:
            qInfo(logRig()).noquote() << "Rig refused a command (?;). Sent in the last second, newest last:"
                                      << recentCommandsText();
            if (lastCommand.func == funcVOIP && usingNativeLAN)
                voipRejected();
            break;
        default:
            qWarning(logRig()).noquote() << "Unhandled command received from rig:" << funcString[func] << "value:" << d.mid(0,10);
            break;
        }

        if(func != funcScopeWaveData
            && func != funcScopeInfo
            && func != funcSMeter
            && func != funcAbsoluteMeter
            && func != funcCenterMeter
            && func != funcPowerMeter
            && func != funcSWRMeter
            && func != funcALCMeter
            && func != funcCompMeter
            && func != funcVdMeter
            && func != funcIdMeter)
        {
            // We do not log spectrum and meter data,
            // as they tend to clog up any useful logging.
            qDebug(logRigTraffic()) << QString("Received from radio: cmd: %0, data: %1").arg(funcString[func]).arg(d.toStdString().c_str());
            //printHexNow(d, logRigTraffic());
#ifdef QT_DEBUG
            qDebug(logRigTraffic()) << QString("Full command string: [%0]").arg(cmdFull.toStdString().c_str());
#endif
        }

        if (value.isValid() && queue != nullptr) {
            queue->receiveValue(func,value,receiver);
        }
    }
}

bool kenwoodCommander::parseMemory(QByteArray d,QVector<memParserFormat>* memParser, memoryType* mem)
{
    // Parse the memory entry into a memoryType, set some defaults so we don't get an unitialized warning.
    mem->frequency.Hz=0;
    mem->frequency.VFO=activeVFO;
    mem->frequency.MHzDouble=0.0;
    mem->frequencyB = mem->frequency;
    mem->duplexOffset = mem->frequency;
    mem->duplexOffsetB = mem->frequency;
    mem->scan = 0x0;
    memset(mem->UR, 0x0, sizeof(mem->UR));
    memset(mem->URB, 0x0, sizeof(mem->UR));
    memset(mem->R1, 0x0, sizeof(mem->R1));
    memset(mem->R1B, 0x0, sizeof(mem->R1B));
    memset(mem->R2, 0x0, sizeof(mem->R2));
    memset(mem->R2B, 0x0, sizeof(mem->R2B));
    memset(mem->name, 0x0, sizeof(mem->name));

    // We need to add 2 characters so that the parser works!
    d.insert(0,"**");
    for (auto &parse: *memParser) {
        // non-existant memory is short so send what we have so far.
        if (d.size() < (parse.pos+1+parse.len) && parse.spec != 'Z' && parse.spec != 'z') {
            return true;
        }
        QByteArray data = d.mid(parse.pos+1,parse.len);

        switch (parse.spec)
        {
        case 'a':
            mem->group = data.left(parse.len).toInt();
            break;
        case 'b':
            mem->channel = data.left(parse.len).toInt();
            break;
        case 'c':
            mem->scan = data.left(parse.len).toInt();
            break;
        case 'd':
            mem->split = data.left(parse.len).toInt();
            break;
        case 'e':
            mem->vfo=data.left(parse.len).toInt();
            break;
        case 'E':
            mem->vfoB=data.left(parse.len).toInt();
            break;
        case 'f':
            mem->frequency.Hz = data.left(parse.len).toLongLong();
            break;
        case 'F':
            mem->frequencyB.Hz =data.left(parse.len).toLongLong();
            break;
        case 'g':
            mem->mode=data.left(parse.len).toInt(nullptr, 16); // OM digit, can be A-F
            if (mem->mode == 0) mem->mode = 1;
            break;
        case 'G':
            mem->modeB=data.left(parse.len).toInt(nullptr, 16);
            if (mem->modeB == 0) mem->modeB = mem->mode;
            break;
        case 'h':
            mem->filter=data.left(parse.len).toInt();
            break;
        case 'H':
            mem->filterB=data.left(parse.len).toInt();
            break;
        case 'i': // single datamode
            mem->datamode=data.left(parse.len).toInt();
            break;
        case 'I': // single datamode
            mem->datamodeB=data.left(parse.len).toInt();
            break;
        case 'l': // tonemode
            mem->tonemode=data.left(parse.len).toInt();
            break;
        case 'L': // tonemode
            mem->tonemodeB=data.left(parse.len).toInt();
            break;
        case 'm':
            mem->dsql = data.left(parse.len).toInt();
            break;
        case 'M':
            mem->dsqlB = data.left(parse.len).toInt();
            break;
        case 'n':
            for (const auto &tn: rigCaps.ctcss)
                if (tn.tone == data.left(parse.len).toInt())
                    mem->tone = tn.name;
            break;
        case 'N':
            for (const auto &tn: rigCaps.ctcss)
                if (tn.tone == data.left(parse.len).toInt())
                    mem->toneB = tn.name;
            break;
        case 'o':
            for (const auto &tn: rigCaps.ctcss)
                if (tn.tone == data.left(parse.len).toInt())
                    mem->tsql = tn.name;
            break;
        case 'O':
            for (const auto &tn: rigCaps.ctcss)
                if (tn.tone == data.left(parse.len).toInt())
                    mem->tsqlB = tn.name;
            break;
        case 'p':
            mem->dtcsp = data.left(parse.len).toInt();
            break;
        case 'P':
            mem->dtcspB = data.left(parse.len).toInt();
            break;
        case 'q':
            mem->dtcs = data.left(parse.len).toInt();
            break;
        case 'Q':
            mem->dtcsB = data.left(parse.len).toInt();
            break;
        case 'r':
            mem->dvsql = data.left(parse.len).toInt();
            break;
        case 'R':
            mem->dvsqlB = data.left(parse.len).toInt();
            break;
        case 's':
            mem->duplexOffset.Hz = data.left(parse.len).toLong();
            break;
        case 'S':
            mem->duplexOffsetB.Hz = data.left(parse.len).toLong();
            break;
        case 't':
            memcpy(mem->UR,data.data(),qMin(int(sizeof mem->UR),data.size()));
            break;
        case 'u':
            memcpy(mem->R1,data.data(),qMin(int(sizeof mem->R1),data.size()));
            break;
        case 'U':
            memcpy(mem->R1B,data.data(),qMin(int(sizeof mem->R1B),data.size()));
            break;
        case 'v':
            memcpy(mem->R2,data.data(),qMin(int(sizeof mem->R2),data.size()));
            break;
        case 'V':
            memcpy(mem->R2B,data.data(),qMin(int(sizeof mem->R2B),data.size()));
            break;
        case 'z':
            memcpy(mem->name,data.data(),qMin(int(sizeof mem->name),data.size()));
            break;
        default:
            qInfo() << "Parser didn't match!" << "spec:" << parse.spec << "pos:" << parse.pos << "len" << parse.len;
            break;
        }
    }

    return true;
}

void kenwoodCommander::receiveCommand(funcs func, QVariant value, uchar receiver)
{
    QByteArray payload;
    int val=INT_MIN;

    if (loginRequired && func != funcLogin && func != funcConnectionRequest)
    {
        qInfo() << "Command received before login, requeing";
        queue->add(priorityHigh,queueItem(func,value,false,receiver));
        return;
    }

    // The network session's own commands (login, audio stream) mean nothing
    // over serial, and through a wfshare station they would reach the
    // station's radio and change the audio it streams to the station.
    if (!usingNativeLAN && (func == funcVOIP || func == funcLogin || func == funcConnectionRequest))
    {
        qDebug(logRig()) << "Not sending" << funcString[func] << "- not a network connection to the radio";
        queue->del(func, receiver);
        return;
    }

    if (func == funcSelectVFO) {
        vfo_t v = value.value<vfo_t>();
        func = (v == vfoA)?funcVFOASelect:(v == vfoB)?funcVFOBSelect:(v == vfoMain)?funcNone:(v == vfoSub)?funcNone:funcNone;
        value.clear();
        val = INT_MIN;
    }

    if (value.isValid() && (func == funcRitFreq || func == funcXitFreq))
    {
        // There is no command to directly set the RIT, only up or down commands.
        short rit = value.value<short>();
        short diff = rit - ritOffset;

        //qInfo() << "Updating RIT with" << diff << "old" << ritOffset << "new" << rit;
        if (diff == 0)
        {
            return;
        }
        func = (diff < 0) ? funcRITDown : funcRITUp;
        value.setValue<short>(abs(diff));
        ritOffset = rit;
        ritLastStep.start();
    }

    // The transceiverStatus command cannot be used to set PTT, this is handled by TX/RX commands.
    if (value.isValid() && func==funcTransceiverStatus)
    {
        if (value.value<bool>())
        {
            func = funcSetTransmit;
        }
        else
        {
            func = funcSetReceive;
        }

        value.clear();
    }

    //qInfo() << "requested command:" << funcString[func];

    funcType cmd = getCommand(func,payload,val,receiver);


    if (cmd.cmd != funcNone) {
        if (value.isValid())
        {

            // This is a SET command
            if (!prefs.adminLogin && cmd.admin) {
                qWarning(logRig()) << "Admin permission required for set command" << funcString[func] << "access denied";
                return;
            }

            if (!cmd.setCmd) {
                qDebug(logRig()) << "Removing unsupported set command from queue" << funcString[func] << "VFO" << receiver;
                queue->del(func,receiver);
                return;
            }

            if (cmd.cmd == funcScopeOnOff && value.toBool() == true)
            {
                if (connType == connectionUSB)
                    if (aiModeEnabled) // Scope is VERY slow, 1fps.
                        value.setValue(uchar(4));
                    else
                        value.setValue(uchar(5));
                else
                    value.setValue(networkScopeSetting());
                qInfo() << "Setting scope type to:" << value.toInt() << "for connection type:" << connType;
            } else if (cmd.cmd == funcAutoInformation)
            {
                aiModeEnabled = value.toBool();
            }

            if (!strcmp(value.typeName(),"centerSpanData"))
            {
                centerSpanData d = value.value<centerSpanData>();
                payload.append(QString::number(d.reg).rightJustified(cmd.bytes, QChar('0')).toLatin1());
            }
            else if (!strcmp(value.typeName(),"QString"))
            {
                QString text = value.value<QString>();
                if (func == funcSendCW)
                {
                    QByteArray textData = text.toLocal8Bit();
                    quint8 p=0;
                    qDebug(logRig()) << "CW input:" << textData ;
                    for(int c=0; c < textData.length(); c++)
                    {
                        p = textData.at(c);
                        if( ( (p >= 0x30) && (p <= 0x39) ) ||
                            ( (p >= 0x41) && (p <= 0x5A) ) ||
                            ( (p >= 0x61) && (p <= 0x7A) ) ||
                            (p==0x2F) || (p==0x3F) || (p==0x2E) ||
                            (p==0x2D) || (p==0x2C) || (p==0x3A) ||
                            (p==0x27) || (p==0x28) || (p==0x29) ||
                            (p==0x3D) || (p==0x2B) || (p==0x22) ||
                            (p==0x40) || (p==0x20))
                        {
                            // Allowed character, continue
                        } else {
                            qWarning(logRig()) << "Invalid character detected in CW message at position " << c << ", the character is " << text.at(c);
                            textData[c] = 0x3F; // "?"
                        }
                    }
                    if (textData.isEmpty())
                    {
                        emit stopsidetone();
                        payload.append(QString("0").leftJustified(cmd.bytes, QChar(' ')).toLatin1());
                    } else {
                        emit sidetone(QString(textData));
                        payload.append(" ");
                        payload.append(textData.leftJustified(cmd.bytes, QChar(' ').toLatin1()));
                        qDebug(logRig()) << "CW output::" << textData ;
                    }
                    qDebug(logRig()) << "Sending CW: payload:" << payload.toStdString().c_str();
                }
            }
            else if(!strcmp(value.typeName(),"freqt"))
            {
                payload.append(QString::number(value.value<freqt>().Hz).rightJustified(cmd.bytes, QChar('0')).toLatin1());
            }
            else if(!strcmp(value.typeName(),"bool") || !strcmp(value.typeName(),"uchar") || !strcmp(value.typeName(),"int"))
            {
                // This is a simple number
                if (func == funcVOIP) {
                    qInfo(logRig()) << "Sending VOIP command:" << value.value<uchar>();
                    lastVoipMode = value.value<uchar>();
                    // We have logged-in so start audio
                }
                if(func==funcTunerStatus) {
                    const uchar tuner = value.value<uchar>();
                    if (cmd.bytes < 2 || tuner > cmd.maxVal) {
                        qWarning(logRig()) << "Not sending tuner value" << tuner << "- the rig file allows up to"
                                           << cmd.maxVal << "with" << cmd.bytes << "digits";
                        return;
                    }
                    payload.append(tunerDigitsFromValue(tuner, cmd.bytes));
                } else if ( (func==funcALCMeter) || (func==funcSWRMeter) ||
                            (func==funcCompMeter) || (func==funcIdMeter) || (func==funcVdMeter) ) {
                    // The cmd.bytes is set to four for receiving these values, but when sending values, exactly one byte is required.
                    payload.append(QString::number(value.value<uchar>()).rightJustified(1, QChar('0')).toLatin1());
                } else {
                    payload.append(QString::number(value.value<uchar>()).rightJustified(cmd.bytes, QChar('0')).toLatin1());
                }
            }
            else if(!strcmp(value.typeName(),"duplexMode_t"))
            {
                // Repeater/Split window sends a duplex mode; Kenwood split (TB) only knows off/on.
                const int dm = int(value.value<duplexMode_t>());
                if (dm > cmd.maxVal) {
                    qWarning(logRig()) << "Not sending duplex mode" << dm << "- the rig file allows up to" << cmd.maxVal;
                    return;
                }
                payload.append(QString::number(dm).rightJustified(cmd.bytes, QChar('0')).toLatin1());
            }
            else if(!strcmp(value.typeName(),"short"))
            {
                // RIT/XIT step size for RU/RD, already made positive above.
                payload.append(QString::number(value.value<short>()).rightJustified(cmd.bytes, QChar('0')).toLatin1());
            }
            else if(!strcmp(value.typeName(),"uint"))
            {
                if (func == funcMemoryContents || func == funcMemorySelect) {
                    // Memory number is in the low 16 bits; the group (unused on Kenwood) is in the high 16 bits.
                    payload.append(QString::number(quint16(value.value<uint>() & 0xffff)).rightJustified(cmd.bytes, QChar('0')).toLatin1());
                } else {
                    payload.append(QString::number(value.value<uint>()).rightJustified(cmd.bytes, QChar('0')).toLatin1());
                }
            }
            else if(!strcmp(value.typeName(),"ushort") )
            {
                if (func == funcFilterWidth)
                {
                    const ushort width = value.value<ushort>();
                    const auto m = queue->getCache(funcSelectedMode,receiver).value.value<modeInfo>();
                    const int id = filterWidthIdFromHz(rigCaps.widths, m.reg, width);
                    if (id < 0) {
                        // No width table for this mode (e.g. AM/FM, where SL is the low cut).
                        qInfo(logRig()) << "Not sending filter width" << width << "- no width table for mode" << m.name;
                        return;
                    }
                    payload.append(QString::number(id).rightJustified(cmd.bytes, QChar('0')).toLatin1());
                }
                else if (func == funcCwPitch)
                {
                    const int hz = qBound(int(cmd.minVal), int(value.value<ushort>()), int(cmd.maxVal));
                    payload.append(QString::number(cwPitchStepsFromHz(hz)).rightJustified(cmd.bytes, QChar('0')).toLatin1());
                }
                else
                {
                    payload.append(QString::number(value.value<ushort>()).rightJustified(cmd.bytes, QChar('0')).toLatin1());
                }
            }
            else if(!strcmp(value.typeName(),"udpPreferences"))
            {
                udpPreferences p = value.value<udpPreferences>();
                qInfo(logRig()) << "Sending login for user:" << p.username;
                payload.append(QString("%0%1%2%3%4").arg(p.adminLogin?0:1)
                    .arg(QString::number(p.username.length()).rightJustified(2, QChar('0')))
                    .arg(QString::number(p.password.length()).rightJustified(2, QChar('0')))
                    .arg(p.username).arg(p.password).toLatin1());
                // qDebug(logRig()) << "Sending login for user:" << p.username << "raw" << payload;
            }
            else if(!strcmp(value.typeName(),"toneInfo"))
            {
                payload.append(QString::number(value.value<toneInfo>().tone).rightJustified(cmd.bytes, QChar('0')).toLatin1());
            }
            else if(!strcmp(value.typeName(),"modeInfo"))
            {
                if (cmd.cmd == funcSelectedMode)
                {
                    modeInfo m = value.value<modeInfo>();
                    payload.append(kenwoodModeDigit(m.reg));
                    if (m.data != 0xff && m.mk != modeCW &&  value.value<modeInfo>().mk != modeCW_R)
                        queue->add(priorityImmediate,queueItem(funcDataMode,value,false,receiver));
                    if (m.filter != 0xff)
                        queue->add(priorityImmediate,queueItem(funcIFFilter,value,false,receiver));
                }
                else if (cmd.cmd == funcDataMode)
                {
                    payload.append(QString::number(value.value<modeInfo>().data).toLatin1());
                }
                else if (cmd.cmd == funcIFFilter)
                {
                    payload.append(QString::number(value.value<modeInfo>().filter).toLatin1());
                }
            }
            else if(!strcmp(value.typeName(),"bandStackType"))
            {
                bandStackType b = value.value<bandStackType>();
                payload.append(QString::number(b.band).rightJustified(cmd.bytes,'0').toLatin1());
            }
            else if(!strcmp(value.typeName(),"antennaInfo"))
            {
                antennaInfo a = value.value<antennaInfo>();
                payload.append(QString("%0%1").arg(uchar(a.antenna)).arg(uchar(a.rx)).leftJustified(cmd.bytes,'9').toLatin1());
            }
            else if(!strcmp(value.typeName(),"rigInput"))
            {
                payload.append(QString::number(value.value<rigInput>().reg).rightJustified(cmd.bytes,'0').toLatin1());
            }
            else if (!strcmp(value.typeName(),"spectrumBounds"))
            {
                spectrumBounds s = value.value<spectrumBounds>();
                payload.append(QString("%0%1%2").arg(s.edge).arg(quint64(s.start*1000000.0),8,10,QChar('0')).arg(quint64(s.end*1000000.0),8,10,QChar('0')).toLatin1());
                qInfo() << "Fixed Edge Bounds edge:" << s.edge << "start:" << s.start << "end:" << s.end << payload;

            }
            else if (!strcmp(value.typeName(),"memoryType")) {

                // We need to iterate through memParser to build the correct format
                bool finished=false;
                QVector<memParserFormat> parser;
                memoryType mem = value.value<memoryType>();

                if (mem.sat)
                {
                    parser = rigCaps.satParser;
                }
                else
                {
                    parser = rigCaps.memParser;
                }

                int end=1;
                for (auto &parse: parser) {
                    if (parse.pos > end)
                    {
                        // Insert padding
                        payload.append(QString().leftJustified(parse.pos-end, '0').toLatin1());
                    }
                    end = parse.pos+parse.len;
                    switch (parse.spec)
                    {
                    case 'a':
                        payload.append(QString::number(mem.group).rightJustified(parse.len, QChar('0'),true).toLatin1());
                        break;
                    case 'b':
                        payload.append(QString::number(mem.channel).rightJustified(parse.len, QChar('0'),true).toLatin1());
                        break;
                    case 'c':
                        payload.append(QString::number(mem.scan).rightJustified(parse.len, QChar('0'),true).toLatin1());
                        break;
                    case 'C':
                        payload.append(QString::number(mem.scan).rightJustified(parse.len, QChar('0'),true).toLatin1());
                        break;
                    case 'd':
                        payload.append(QString::number(mem.split).rightJustified(parse.len, QChar('0'),true).toLatin1());
                        break;
                    case 'e':
                        payload.append(QString::number(mem.vfo).rightJustified(parse.len, QChar('0'),true).toLatin1());
                        break;
                    case 'E':
                        payload.append(QString::number(mem.vfoB).rightJustified(parse.len, QChar('0'),true).toLatin1());
                        break;
                    case 'f':
                        payload.append(QString::number(mem.frequency.Hz).rightJustified(parse.len, QChar('0'),true).toLatin1());
                        break;
                    case 'F':
                        payload.append(QString::number(mem.frequencyB.Hz).rightJustified(parse.len, QChar('0'),true).toLatin1());
                        break;
                    case 'g':
                        payload.append(QString::number(mem.mode, 16).toUpper().rightJustified(parse.len, QChar('0'),true).toLatin1());
                        break;
                    case 'G':
                        payload.append(QString::number(mem.modeB, 16).toUpper().rightJustified(parse.len, QChar('0'),true).toLatin1());
                        break;
                    case 'h':
                        payload.append(QString::number(mem.filter).rightJustified(parse.len, QChar('0'),true).toLatin1());
                        break;
                    case 'H':
                        payload.append(QString::number(mem.filterB).rightJustified(parse.len, QChar('0'),true).toLatin1());
                        break;
                    case 'i': // single datamode
                        payload.append(QString::number(mem.datamode).rightJustified(parse.len, QChar('0'),true).toLatin1());
                        break;
                    case 'I':
                        payload.append(QString::number(mem.datamode).rightJustified(parse.len, QChar('0'),true).toLatin1());
                        break;
                    case 'l': // tonemode
                        payload.append(QString::number(mem.tonemode).rightJustified(parse.len, QChar('0'),true).toLatin1());
                        break;
                    case 'L':
                        payload.append(QString::number(mem.tonemodeB).rightJustified(parse.len, QChar('0'),true).toLatin1());
                        break;
                    case 'm':
                        payload.append(QString::number(mem.dsql).rightJustified(parse.len, QChar('0'),true).toLatin1());
                        break;
                    case 'M':
                        payload.append(QString::number(mem.dsqlB).rightJustified(parse.len, QChar('0'),true).toLatin1());
                        break;
                    case 'n':
                    {
                        for (const auto &tn: rigCaps.ctcss)
                            if (tn.name == mem.tone)
                                payload.append(QString::number(tn.tone).rightJustified(parse.len, QChar('0'),true).toLatin1());
                        break;
                    }
                    case 'N':
                        for (const auto &tn: rigCaps.ctcss)
                            if (tn.name == mem.toneB)
                                payload.append(QString::number(tn.tone).rightJustified(parse.len, QChar('0'),true).toLatin1());
                        break;
                    case 'o':
                        for (const auto &tn: rigCaps.ctcss)
                            if (tn.name == mem.tsql)
                                payload.append(QString::number(tn.tone).rightJustified(parse.len, QChar('0'),true).toLatin1());
                        break;
                    case 'O':
                        for (const auto &tn: rigCaps.ctcss)
                            if (tn.name == mem.tsqlB)
                                payload.append(QString::number(tn.tone).rightJustified(parse.len, QChar('0'),true).toLatin1());
                        break;
                    case 'q':
                        payload.append(QString::number(mem.dtcs).rightJustified(parse.len, QChar('0'),true).toLatin1());
                        break;
                    case 'Q':
                        payload.append(QString::number(mem.dtcsB).rightJustified(parse.len, QChar('0'),true).toLatin1());
                        break;
                    case 'r':
                        payload.append(QString::number(mem.dvsql).rightJustified(parse.len, QChar('0'),true).toLatin1());
                        break;
                    case 'R':
                        payload.append(QString::number(mem.dvsqlB).rightJustified(parse.len, QChar('0'),true).toLatin1());
                        break;
                    case 's':
                        payload.append(QString::number(mem.duplexOffset.Hz).rightJustified(parse.len, QChar('0'),true).toLatin1());
                        break;
                    case 'S':
                        payload.append(QString::number(mem.duplexOffsetB.Hz).rightJustified(parse.len, QChar('0'),true).toLatin1());
                        break;
                    case 't':
                        payload.append(QByteArray(mem.UR).leftJustified(parse.len,' ',true));
                        break;
                    case 'T':
                        payload.append(QByteArray(mem.URB).leftJustified(parse.len,' ',true));
                        break;
                    case 'u':
                        payload.append(QByteArray(mem.R1).leftJustified(parse.len,' ',true));
                        break;
                    case 'U':
                        payload.append(QByteArray(mem.R1B).leftJustified(parse.len,' ',true));
                        break;
                    case 'v':
                        payload.append(QByteArray(mem.R2).leftJustified(parse.len,' ',true));
                        break;
                    case 'V':
                        payload.append(QByteArray(mem.R2B).leftJustified(parse.len,' ',true));
                        break;
                    case 'z':
                        payload.append(QByteArray(mem.name).leftJustified(parse.len,' ',true));
                        break;
                    default:
                        break;
                    }
                    if (finished)
                        break;
                }
                qDebug(logRig()) << "Writing memory location:" << payload.toHex(' ');
            }
            //qInfo() << "Sending set:" << funcString[cmd.cmd] << "Payload:" << payload;

        } else
        {
            // This is a GET command
            if (!cmd.getCmd)
            {
                // Get command not supported
                qDebug(logRig()) << "Removing unsupported get command from queue" << funcString[func] << "VFO" << receiver;
                queue->delReads(func,receiver);
                return;
            }
            // A menu command's string ends in the space that separates the
            // menu number from a value ("EX00706 " for EX00706 050;). A read
            // has no value, and the radio refuses "EX00706 ;".
            while (payload.endsWith(' '))
                payload.chop(1);
            if (cmd.cmd == funcSelectedMode)
            {
                // As the mode command doesn't provide filter/data settings, query for those as well
                queue->add(priorityImmediate,funcIFFilter,false,0);
                queue->add(priorityImmediate,funcDataMode,false,0);
            }
        }

        // Send the command
        if (network)
        {
            payload.prepend(";");
            payload.append(";\n");
        } else {
            payload.append(";");
        }

        if (portConnected)
        {
            QMutexLocker locker(&serialMutex);

            qDebug(logRigTraffic()).noquote() << "Send to rig: " << funcString[cmd.cmd] << payload.toStdString().c_str();

            recordNetworkCommand(cmd.data);
            MCP_RADIO_TX(this, payload);
            if (port->write(payload) != payload.size())
            {
                qInfo(logSerial()) << "Error writing to port";
            }
            noteCommandsSent(payload);

            lastCommand.func = func;
            lastCommand.data = payload;
            lastCommand.minValue = cmd.minVal;
            lastCommand.maxValue = cmd.maxVal;
            lastCommand.bytes = cmd.bytes;
        }
    }
}

void kenwoodCommander::serialPortError(QSerialPort::SerialPortError err)
{
    switch (err) {
    case QSerialPort::NoError:
        break;
    default:
    {
        auto* serial = qobject_cast<QSerialPort*>(port);
        qWarning(logSerial()) << "Serial port error" << err << "on" << rigSerialPort
                              << ":" << (serial ? serial->errorString() : QString());
        break;
    }
    }
}


void kenwoodCommander::getRxLevels(quint16 amplitudePeak, quint16 amplitudeRMS,quint16 latency,quint16 current, bool under, bool over) {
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

void kenwoodCommander::getTxLevels(quint16 amplitudePeak, quint16 amplitudeRMS ,quint16 latency, quint16 current, bool under, bool over) {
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

void kenwoodCommander::receiveTxAudioData(const audioPacket &packet)
{
    if (rtp == nullptr) {
        sendWfShareTxAudio(packet);
        return;
    }

    QMetaObject::invokeMethod(rtp, "receiveAudioData",
                              Qt::QueuedConnection,
                              Q_ARG(audioPacket, packet));
}

quint8 kenwoodCommander::findMean(quint8 *data)
{
    unsigned int sum=0;
    for(int p=0; p < audioLevelBufferSize; p++)
    {
        sum += data[p];
    }
    return sum / audioLevelBufferSize;
}

quint8 kenwoodCommander::findMax(quint8 *data)
{
    unsigned int max=0;
    for(int p=0; p < audioLevelBufferSize; p++)
    {
        if(data[p] > max)
            max = data[p];
    }
    return max;
}
