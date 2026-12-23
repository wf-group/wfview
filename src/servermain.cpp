#include "servermain.h"

#include "audiohandler.h"
#include "lancodecs.h"
#include "commhandler.h"
#include "rigidentities.h"
#include "logcategories.h"
#include <iostream>

namespace {
QString decodedServerPassword(const QString &stored)
{
    static const quint8 sequence[] =
    {
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0x47,0x5d,0x4c,0x42,0x66,0x20,0x23,0x46,0x4e,0x57,0x45,0x3d,0x67,0x76,0x60,0x41,0x62,0x39,0x59,0x2d,0x68,0x7e,
        0x7c,0x65,0x7d,0x49,0x29,0x72,0x73,0x78,0x21,0x6e,0x5a,0x5e,0x4a,0x3e,0x71,0x2c,0x2a,0x54,0x3c,0x3a,0x63,0x4f,
        0x43,0x75,0x27,0x79,0x5b,0x35,0x70,0x48,0x6b,0x56,0x6f,0x34,0x32,0x6c,0x30,0x61,0x6d,0x7b,0x2f,0x4b,0x64,0x38,
        0x2b,0x2e,0x50,0x40,0x3f,0x55,0x33,0x37,0x25,0x77,0x24,0x26,0x74,0x6a,0x28,0x53,0x4d,0x69,0x22,0x5c,0x44,0x31,
        0x36,0x58,0x3b,0x7a,0x51,0x5f,0x52,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0
    };

    QByteArray out;
    const QByteArray encoded = stored.toLocal8Bit();
    for (int i = 0; i < encoded.size() && i < 16; ++i) {
        const int target = quint8(encoded.at(i));
        bool found = false;
        for (int p = 32; p <= 126; ++p) {
            if (sequence[p] == target) {
                int ascii = p - i;
                if (ascii < 32)
                    ascii += 95;
                if (ascii >= 32 && ascii <= 126) {
                    out.append(char(ascii));
                    found = true;
                    break;
                }
            }
        }
        if (!found)
            return stored;
    }
    return QString::fromLocal8Bit(out);
}

// A complete CI-V frame is FE FE <to> <from> <cmd> <subcmd> ... FD. Scope
// waveform data is command 0x27, subcommand 0x00. Look only at those two
// bytes: the pair can also turn up by chance in the data of other replies.
bool isCivScopeFrame(const QByteArray &frame)
{
    return frame.size() > 6 && quint8(frame.at(4)) == 0x27 && quint8(frame.at(5)) == 0x00;
}

// Kenwood and Yaesu commands end in ';'. Everything up to the last ';' goes
// out as one message; a command still arriving waits for its end.
QByteArray takeCompleteCatCommands(QByteArray *pending, const QByteArray &data)
{
    pending->append(data);
    const int end = pending->lastIndexOf(';');
    if (end < 0) {
        if (pending->size() > 65536) {
            pending->clear();   // no terminator in sight: not CAT data
        }
        return QByteArray();
    }
    const QByteArray complete = pending->left(end + 1);
    pending->remove(0, end + 1);
    return complete;
}

QString manufacturerName(manufacturersType_t manufacturer)
{
    switch (manufacturer) {
    case manufIcom:
        return QStringLiteral("Icom");
    case manufKenwood:
        return QStringLiteral("Kenwood");
    case manufYaesu:
        return QStringLiteral("Yaesu");
    default:
        return QString();
    }
}

// A Yaesu scope block is 4 KiB; on a call send at most this many a second.
constexpr qint64 wfShareScopeIntervalMs = 200;

QList<QByteArray> extractCompleteCivFrames(QByteArray *pending, const QByteArray &data)
{
    pending->append(data);

    QList<QByteArray> complete;
    while (!pending->isEmpty()) {
        int start = -1;
        for (int i = 0; i + 1 < pending->size(); ++i) {
            if (quint8(pending->at(i)) == 0xfe && quint8(pending->at(i + 1)) == 0xfe) {
                start = i;
                break;
            }
        }

        if (start < 0) {
            pending->clear();
            break;
        }

        if (start > 0) {
            pending->remove(0, start);
        }

        const int end = pending->indexOf(char(0xfd), 2);
        if (end < 0) {
            break;
        }

        complete.append(pending->left(end + 1));
        pending->remove(0, end + 1);
    }

    return complete;
}

}

// This code is copyright 2017-2020 Elliott H. Liggett
// All rights reserved

servermain::servermain(const QString settingsFile)
{

    qRegisterMetaType <udpPreferences>(); // Needs to be registered early.
    qRegisterMetaType <rigCapabilities>();
    qRegisterMetaType <rigInput>();
    qRegisterMetaType <freqt>();
    qRegisterMetaType <audioPacket>();
    qRegisterMetaType <audioSetup>();
    qRegisterMetaType <SERVERCONFIG>();
    qRegisterMetaType <timekind>();
    qRegisterMetaType <datekind>();
    qRegisterMetaType<rigstate*>();
    qRegisterMetaType<QList<radio_cap_packet>>();
    qRegisterMetaType<networkStatus>();
    qRegisterMetaType<IaxStats>();
    qRegisterMetaType<codecType>();
    qRegisterMetaType<errorType>();

    this->setObjectName("wfserver");
    queue = cachingQueue::getInstance(this);
    // wfserver doesn't use the queue, it will send commands direct to the rig interface
    queue->interval(-1);
    // We need to open rig files

    // Make sure we know about any changes to rigCaps
    connect(queue, SIGNAL(rigCapsUpdated(rigCapabilities*)), this, SLOT(receiveRigCaps(rigCapabilities*)));

    setDefPrefs();

    getSettingsFilePath(settingsFile);

    loadSettings(); // Look for saved preferences

    setManufacturer(prefs.manufacturer);

    audioDev = new audioDevices(prefs.audioSystem, QFontMetrics(QFont()));
    connect(audioDev, SIGNAL(updated()), this, SLOT(updateAudioDevices()));
    audioDev->enumerate();

    setInitialTiming();

    openRig();

    setServerToPrefs();
    startWfShareStation();

    amTransmitting = false;

}

servermain::~servermain()
{
    // End wfshare first, so no more client audio or CI-V arrives while the
    // radios are being shut down.
    if (wfShareStation != Q_NULLPTR) {
        wfShareStation->disconnectFromServer();
        delete wfShareStation;
        wfShareStation = Q_NULLPTR;
    }

    // Then the native server, while the radios it refers to still exist: it
    // disconnects its clients and stops the audio threads it started.
    if (serverThread != Q_NULLPTR) {
        serverThread->quit();
        serverThread->wait();
    }

    for (RIGCONFIG* radio : serverConfig.rigs)
    {
        // Audio threads (wfshare or native server audio) are children of this
        // object: stop them here, or Qt destroys them while still running.
        stopAudioThread(radio->rxaudio, radio->rxAudioThread);
        stopAudioThread(radio->txaudio, radio->txAudioThread);
        if (radio->rigThread != Q_NULLPTR)
        {
            radio->rigThread->quit();
            radio->rigThread->wait();
        }
        delete radio; // This has been created by new in loadSettings();
    }
    serverConfig.rigs.clear();
    wfSharePendingToClient.clear();
    wfShareClientConnected = false;
    wfShareClientHasSentCiv = false;
    wfShareRxFrames = 0;
    wfShareTxFrames = 0;

    if (audioDev != Q_NULLPTR) {
        delete audioDev;
    }

    delete settings;

#if defined(PORTAUDIO)
    Pa_Terminate();
#endif

}

void servermain::stopAudioThread(audioHandlerBase *&handler, QThread *&thread)
{
    if (thread == Q_NULLPTR) {
        handler = Q_NULLPTR;
        return;
    }
    if (handler != Q_NULLPTR && thread->isRunning()) {
        // Close the device in its own thread; deleteLater runs on finished().
        QMetaObject::invokeMethod(handler, &audioHandlerBase::dispose, Qt::BlockingQueuedConnection);
    }
    thread->quit();
    thread->wait();
    handler = Q_NULLPTR;
    thread = Q_NULLPTR;
}

void servermain::openRig()
{
    // This function is intended to handle opening a connection to the rig.
    // the connection can be either serial or network,
    // and this function is also responsible for initiating the search for a rig model and capabilities.
    // Any errors, such as unable to open connection or unable to open port, are to be reported to the user.


    makeRig();

    for (RIGCONFIG* radio : serverConfig.rigs)
    {
        //qInfo(logSystem()) << "Opening rig";
        if (radio->rigThread != Q_NULLPTR)
        {
            //qInfo(logSystem()) << "Got rig";
            const quint8 waterfallFormat = prefs.manufacturer == manufIcom ? quint8(1) : radio->waterfallFormat;
            if (radio->lan) {
                udpPreferences lan = radio->lanPrefs;
                lan.waterfallFormat = waterfallFormat;

                // The radio's audio stream is opened but not played here: the
                // servers and wfshare take it from radioAudioStream (see makeRig).
                const quint16 latency = radio->lanLatency > 0 ? radio->lanLatency : defaultNetworkRadioLatency;
                audioSetup rx = radio->rxAudioSetup;
                rx.playLocally = false;
                rx.isinput = false;
                rx.codec = radio->lanRxCodec;
                rx.sampleRate = networkRadioSampleRate;
                rx.latency = latency;
                memcpy(rx.guid, radio->guid, GUIDLEN);
                audioSetup tx = radio->txAudioSetup;
                tx.isinput = true;
                tx.codec = radio->lanTxCodec;
                tx.sampleRate = networkRadioSampleRate;
                tx.latency = latency;
                memcpy(tx.guid, radio->guid, GUIDLEN);

                qInfo(logSystem()).noquote()
                    << QStringLiteral("Connecting to network radio at %1").arg(lan.ipAddress);
                QMetaObject::invokeMethod(radio->rig, [=]() {
                    radio->rig->networkCommSetup(rigList, radio->civAddr, lan, rx, tx, QString("none"), false, 0);
                }, Qt::QueuedConnection);
            } else {
                QMetaObject::invokeMethod(radio->rig, [=]() {
                    radio->rig->setPTTType(radio->pttType); // before the port is opened
                    radio->rig->serialCommSetup(rigList, radio->civAddr, radio->serialPort, radio->baudRate, QString("none"), false, 0, waterfallFormat);
                }, Qt::QueuedConnection);
            }
        }
    }
}

void servermain::makeRig()
{
    for (RIGCONFIG* radio : serverConfig.rigs)
    {
        if (radio->rigThread == Q_NULLPTR)
        {
            qInfo(logSystem()) << "Creating new rigThread()";
            // We can't currently mix different manufacturers
            switch (prefs.manufacturer){
            case manufIcom:
                radio->rig = new icomCommander(radio->guid);
                break;
            case manufKenwood:
                radio->rig = new kenwoodCommander(radio->guid);
                break;
            case manufYaesu:
                radio->rig = new yaesuCommander(radio->guid);
                break;
            default:
                qCritical() << "Unknown Manufacturer, aborting...";
                break;
            }

            radio->rigThread = new QThread(this);
            radio->rigThread->setObjectName("rigCommander()");

            // Thread:
            radio->rig->moveToThread(radio->rigThread);
            connect(radio->rigThread, SIGNAL(started()), radio->rig, SLOT(process()));
            connect(radio->rigThread, SIGNAL(finished()), radio->rig, SLOT(deleteLater()));
            radio->rigThread->start();
            if (radio->lan) {
                connectNetworkRadioAudio(radio);
                // No one is there to press Connect, so reconnect by itself
                // if the radio drops the session.
                rigCommander *rig = radio->rig;
                QMetaObject::invokeMethod(rig, [rig]() { rig->setNetworkAutoReconnect(true); },
                                          Qt::QueuedConnection);
            }

            // Rig status and Errors:
            connect(radio->rig, SIGNAL(havePortError(errorType)), this, SLOT(receivePortError(errorType)));
            connect(radio->rig, SIGNAL(haveStatusUpdate(networkStatus)), this, SLOT(receiveStatusUpdate(networkStatus)));

            // Rig comm setup:
            connect(this, SIGNAL(setPTTType(pttType_t)), radio->rig, SLOT(setPTTType(pttType_t)));

            connect(radio->rig, SIGNAL(haveBaudRate(quint32)), this, SLOT(receiveBaudRate(quint32)));

            connect(this, SIGNAL(sendCloseComm()), radio->rig, SLOT(closeComm()));
            connect(this, SIGNAL(sendChangeLatency(quint16)), radio->rig, SLOT(changeLatency(quint16)));
            //connect(this, SIGNAL(getRigCIV()), radio->rig, SLOT(findRigs()));
            //connect(this, SIGNAL(setRigID(quint16)), radio->rig, SLOT(setRigID(quint16)));
            connect(radio->rig, SIGNAL(commReady()), this, SLOT(receiveCommReady()));

            //connect(this, SIGNAL(requestRigState()), radio->rig, SLOT(sendState()));
            //connect(this, SIGNAL(stateUpdated()), radio->rig, SLOT(stateUpdated()));
            //connect(radio->rig, SIGNAL(stateInfo(rigstate*)), this, SLOT(receiveStateInfo(rigstate*)));

            //Other connections
            connect(this, SIGNAL(setCIVAddr(quint16)), radio->rig, SLOT(setCIVAddr(quint16)));

            //connect(radio->rig, SIGNAL(havePTTStatus(bool)), this, SLOT(receivePTTstatus(bool)));
            //connect(this, SIGNAL(setPTT(bool)), radio->rig, SLOT(setPTT(bool)));
            //connect(this, SIGNAL(getPTT()), radio->rig, SLOT(getPTT()));
            connect(this, SIGNAL(getDebug()), radio->rig, SLOT(getDebug()));
            if (radio->rigThread->isRunning()) {
                qInfo(logSystem()) << "Rig thread is running";
            }
            else {
                qInfo(logSystem()) << "Rig thread is not running";
            }

        }

    }

}

void servermain::removeRig()
{
    for (RIGCONFIG* radio : serverConfig.rigs)
    {
        if (radio->rigThread != Q_NULLPTR)
        {
            radio->rigThread->disconnect();
            radio->rig->disconnect();
            delete radio->rigThread;
            delete radio->rig;
            radio->rig = Q_NULLPTR;
        }
    }
}

void servermain::receiveStatusUpdate(networkStatus status)
{
    if (status.message == lastMessage) {
        return;
    }
    lastMessage = status.message;

    // The link statistics change with every ping, so print only a sample.
    // Anything else, such as a lost radio, is printed at once.
    static constexpr qint64 statisticsIntervalMs = 30000;
    if (status.message.contains(QStringLiteral("rx latency:"))) {
        if (statisticsPrintClock.isValid() && statisticsPrintClock.elapsed() < statisticsIntervalMs) {
            return;
        }
        statisticsPrintClock.start();
    }
    std::cout << status.message.toLocal8Bit().toStdString() << std::endl;
}

void servermain::receiveCommReady()
{
    rigCommander* sender = qobject_cast<rigCommander*>(QObject::sender());

    // Use the GUID to determine which radio the response is from

    for (RIGCONFIG* radio : serverConfig.rigs)
    {
        if (sender != Q_NULLPTR && radio->rig != Q_NULLPTR && !radio->rigAvailable && !memcmp(sender->getGUID(), radio->guid, GUIDLEN))
        {

            qInfo(logSystem()) << "Received CommReady!! ";
            if (radio->civAddr == 0)
            {
                // tell rigCommander to broadcast a request for all rig IDs.
                // qInfo(logSystem()) << "Beginning search from wfview for rigCIV (auto-detection broadcast)";
                if (!radio->rigAvailable) {
                    if (radio->connectTimer == Q_NULLPTR) {
                        radio->connectTimer = new QTimer();
                        connect(radio->connectTimer, &QTimer::timeout, this, std::bind(&servermain::connectToRig, this, radio));
                    }
                    radio->connectTimer->start(500);
                }
            }
            else {
                // don't bother, they told us the CIV they want, stick with it.
                // We still query the rigID to find the model, but at least we know the CIV.
                qInfo(logSystem()) << "Skipping automatic CIV, using user-supplied value of " << radio->civAddr;
                QMetaObject::invokeMethod(radio->rig, [=]() {
                    radio->rig->setRigID(radio->civAddr);
                    }, Qt::QueuedConnection);
            }
        }
    }
}

void servermain::connectToRig(RIGCONFIG* rig)
{
    if (!rig->rigAvailable) {
        qDebug(logSystem()) << "Searching for rig on" << rig->serialPort;
        QMetaObject::invokeMethod(rig->rig, [=]() {
            rig->rig->receiveCommand(funcTransceiverId,QVariant(),0);
        }, Qt::QueuedConnection);

    }
    else {
        rig->connectTimer->stop();
    }
}

void servermain::receiveRigCaps(rigCapabilities* rigCaps)
{

    // Entry point for unknown rig being identified at the start of the program.
    //now we know what the rig ID is:

    if (rigCaps == Q_NULLPTR) {
        return;
    }

    // The caps come from the command queue, not from a rig commander, so the
    // radio is found by the GUID they carry (as rigServer does).
    for (RIGCONFIG* radio : serverConfig.rigs)
    {

        if (radio->rig != Q_NULLPTR &&
            (!memcmp(rigCaps->guid, radio->guid, GUIDLEN) || serverConfig.rigs.size() == 1))
        {

            qDebug(logSystem()) << "Rig name: " << rigCaps->modelName;
            qDebug(logSystem()) << "Has LAN capabilities: " << rigCaps->hasLan;
            qDebug(logSystem()) << "Rig ID received into servermain: spectLenMax: " << rigCaps->spectLenMax;
            qDebug(logSystem()) << "Rig ID received into servermain: spectAmpMax: " << rigCaps->spectAmpMax;
            qDebug(logSystem()) << "Rig ID received into servermain: spectSeqMax: " << rigCaps->spectSeqMax;
            qDebug(logSystem()) << "Rig ID received into servermain: hasSpectrum: " << rigCaps->hasSpectrum;
            qDebug(logSystem()).noquote() << QString("Rig ID received into servermain: GUID: {%1%2%3%4-%5%6-%7%8-%9%10-%11%12%13%14%15%16}")
                                                 .arg(rigCaps->guid[0], 2, 16, QLatin1Char('0'))
                .arg(rigCaps->guid[1], 2, 16, QLatin1Char('0'))
                .arg(rigCaps->guid[2], 2, 16, QLatin1Char('0'))
                .arg(rigCaps->guid[3], 2, 16, QLatin1Char('0'))
                .arg(rigCaps->guid[4], 2, 16, QLatin1Char('0'))
                .arg(rigCaps->guid[5], 2, 16, QLatin1Char('0'))
                .arg(rigCaps->guid[6], 2, 16, QLatin1Char('0'))
                .arg(rigCaps->guid[7], 2, 16, QLatin1Char('0'))
                .arg(rigCaps->guid[8], 2, 16, QLatin1Char('0'))
                .arg(rigCaps->guid[9], 2, 16, QLatin1Char('0'))
                .arg(rigCaps->guid[10], 2, 16, QLatin1Char('0'))
                .arg(rigCaps->guid[11], 2, 16, QLatin1Char('0'))
                .arg(rigCaps->guid[12], 2, 16, QLatin1Char('0'))
                .arg(rigCaps->guid[13], 2, 16, QLatin1Char('0'))
                .arg(rigCaps->guid[14], 2, 16, QLatin1Char('0'))
                .arg(rigCaps->guid[15], 2, 16, QLatin1Char('0'))
                ;
            radio->rigCaps = rigCaps;
            // Added so that server receives rig capabilities.
            //emit sendRigCaps(rigCaps);

            setKenwoodJitterBuffer(radio);

            // A network Kenwood sends audio only once asked (wfview's
            // MainController does the same for its own connection).
            if (radio->lan && rigCaps->commands.contains(funcVOIP)) {
                const uchar mode = kenwoodVoipModeForCodec(radio->lanRxCodec);
                qInfo(logSystem()) << "Asking the network radio for its audio stream, VOIP mode" << mode;
                rigCommander *rig = radio->rig;
                QMetaObject::invokeMethod(rig, [rig, mode]() {
                    rig->receiveCommand(funcVOIP, QVariant::fromValue<uchar>(mode), 0);
                }, Qt::QueuedConnection);
            }

            ensureWfShareRxAudio(radio);
        }
    }
    return;
}

void servermain::setKenwoodJitterBuffer(RIGCONFIG *radio)
{
    // Icom and Yaesu are told the latency when their audio stream is opened.
    // A Kenwood keeps it as a setting of its own, so it is left alone unless
    // LanLatency asks for a change.
    if (!radio->lan || radio->lanLatency == 0 || prefs.manufacturer != manufKenwood) {
        return;
    }
    if (!radio->rigCaps->commands.contains(funcVOIPBuffer)) {
        qWarning(logSystem()) << "LanLatency is not used: the rig file has no VOIP Buffer command";
        return;
    }
    if (!radio->lanPrefs.adminLogin) {
        qWarning(logSystem()) << "LanLatency is not used: a Kenwood only lets an administrator change its"
                              << "VoIP jitter buffer (see LanAdminLogin)";
        return;
    }
    const uchar buffer = kenwoodJitterBufferForLatency(radio->lanLatency);
    qInfo(logSystem()) << "Setting the radio's VoIP jitter buffer to" << buffer * 20 << "ms";
    rigCommander *rig = radio->rig;
    QMetaObject::invokeMethod(rig, [rig, buffer]() {
        rig->receiveCommand(funcVOIPBuffer, QVariant::fromValue<uchar>(buffer), 0);
    }, Qt::QueuedConnection);
}

void servermain::connectNetworkRadioAudio(RIGCONFIG *radio)
{
    // The servers and wfshare open the radio's audio with radioStreamAudio
    // handlers, which talk to the radio through radioAudioStream.
    memcpy(radio->rxAudioSetup.guid, radio->guid, GUIDLEN);
    memcpy(radio->txAudioSetup.guid, radio->guid, GUIDLEN);
    radioAudioStream *stream = radioAudioStream::instance();
    stream->setFormats(radio->guid, {radio->lanRxCodec, networkRadioSampleRate},
                       {radio->lanTxCodec, networkRadioSampleRate});

    const QByteArray guid = radioAudioStream::key(radio->guid);
    rigCommander *rig = radio->rig;
    connect(rig, &rigCommander::haveAudioData, stream, [stream, guid](const audioPacket &packet) {
        stream->publishReceived(reinterpret_cast<const quint8 *>(guid.constData()), packet);
    }, Qt::DirectConnection);
    connect(stream, &radioAudioStream::transmit, rig, [rig, guid](const QByteArray &to, const audioPacket &packet) {
        if (to == guid) {
            rig->receiveTxAudioData(packet);
        }
    });
}

void servermain::receivePortError(errorType err)
{
    qInfo(logSystem()) << "servermain: received error for device: " << err.device << " with message: " << err.message;
}


void servermain::getSettingsFilePath(QString settingsFile)
{
    if (settingsFile.isNull()) {
        settings = new QSettings();
    }
    else
    {
        QString file = settingsFile;
        QFile info(settingsFile);
        QString path="";
        if (!QFileInfo(info).isAbsolute())
        {
            path = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
            if (path.isEmpty())
            {
                path = QDir::homePath();
            }
            path = path + "/";
            file = info.fileName();
        }

        qInfo(logSystem()) << "Loading settings from:" << path + file;
        settings = new QSettings(path + file, QSettings::Format::IniFormat);
#if (QT_VERSION < QT_VERSION_CHECK(6,0,0))
        settings->setIniCodec("UTF-8");
#endif
    }
}


void servermain::setInitialTiming()
{
    loopTickCounter = 0;
    pttTimer = new QTimer(this);
    pttTimer->setInterval(180*1000); // 3 minute max transmit time in ms
    pttTimer->setSingleShot(true);
    connect(pttTimer, SIGNAL(timeout()), this, SLOT(handlePttLimit()));
}

void servermain::setServerToPrefs()
{
    if (serverThread != Q_NULLPTR) {
        serverThread->quit();
        serverThread->wait();
        serverThread = Q_NULLPTR;
        server = Q_NULLPTR;
    }

    if (servesWfShare()) {
        return; // the native ports stay closed (see startWfShareStation)
    }

    serverThread = new QThread(this);

    switch (prefs.manufacturer)
    {
    case manufIcom:
        server = new icomServer(&serverConfig);
        serverThread->setObjectName("icomServer()");
        break;
    case manufKenwood:
        server = new kenwoodServer(&serverConfig);
        serverThread->setObjectName("kenwoodServer()");
        break;
    case manufYaesu:
        server = new yaesuServer(&serverConfig);
        serverThread->setObjectName("yaesuServer()");
        break;
    default:
        return;

    }


    server->moveToThread(serverThread);


    connect(this, SIGNAL(initServer()), server, SLOT(init()));
    connect(serverThread, SIGNAL(finished()), server, SLOT(deleteLater()));

    // Step through all radios and connect them to the server, 
    // server will then use GUID to determine which actual radio it belongs to.

    for (RIGCONFIG* radio : serverConfig.rigs)
    {
        if (radio->rigThread != Q_NULLPTR)
        {

            if (radio->rig != Q_NULLPTR) {
                connect(radio->rig, SIGNAL(haveDataForServer(QByteArray)), server, SLOT(dataForServer(QByteArray)));
                connect(radio->rig, SIGNAL(haveScopeDataForServer(QByteArray)), server, SLOT(receiveScopeData(QByteArray)));
                connect(server, SIGNAL(haveDataFromServer(QByteArray)), radio->rig, SLOT(dataFromServer(QByteArray)));
                //connect(this, SIGNAL(sendRigCaps(rigCapabilities)), server, SLOT(receiveRigCaps(rigCapabilities)));
            }
        }
    }

    connect(server, SIGNAL(haveNetworkStatus(networkStatus)), this, SLOT(receiveStatusUpdate(networkStatus)));
    connect(server, &rigServer::requestRxAudioForGuid, this, [this](const QByteArray &guid, quint8 codec, quint32 sampleRate) {
        for (RIGCONFIG *radio : serverConfig.rigs) {
            if (radio == Q_NULLPTR) {
                continue;
            }

            const bool guidMatches = guid.size() == GUIDLEN && !memcmp(guid.constData(), radio->guid, GUIDLEN);
            if (guidMatches || serverConfig.rigs.size() == 1) {
                ensureNativeServerRxAudio(radio, codec, sampleRate);
                ensureNativeServerTxAudio(radio, codec, sampleRate);
            }
        }
    }, Qt::QueuedConnection);
    connect(server, &rigServer::releaseRxAudioForGuid, this, [this](const QByteArray &guid) {
        for (RIGCONFIG *radio : serverConfig.rigs) {
            if (radio == Q_NULLPTR) {
                continue;
            }

            const bool guidMatches = guid.size() == GUIDLEN && !memcmp(guid.constData(), radio->guid, GUIDLEN);
            if (guidMatches || serverConfig.rigs.size() == 1) {
                stopNativeServerRxAudio(radio);
                stopNativeServerTxAudio(radio);
            }
        }
    }, Qt::QueuedConnection);
    connect(server, &rigServer::haveAudioData, this, [this](audioPacket packet) {
        if (!serverConfig.enabled || prefs.manufacturer != manufYaesu) {
            return;
        }

        RIGCONFIG *radio = serverConfig.rigs.isEmpty() ? Q_NULLPTR : serverConfig.rigs.first();
        for (RIGCONFIG *candidate : serverConfig.rigs) {
            if (candidate != Q_NULLPTR && !memcmp(candidate->guid, packet.guid, GUIDLEN)) {
                radio = candidate;
                break;
            }
        }

        if (radio == Q_NULLPTR) {
            qWarning(logAudio()) << "Yaesu server received TX audio but no rig is available";
            return;
        }

        ensureNativeServerTxAudio(radio, packet.codec, packet.sampleRate);
        if (radio->txaudio != Q_NULLPTR) {
            QMetaObject::invokeMethod(radio->txaudio, "incomingAudio",
                                      Qt::QueuedConnection, Q_ARG(audioPacket, packet));
        }
    }, Qt::QueuedConnection);

    serverThread->start();

    emit initServer();
}

void servermain::ensureNativeServerRxAudio(RIGCONFIG *radio, quint8 codec, quint32 sampleRate)
{
    if (!serverConfig.enabled || prefs.manufacturer != manufYaesu || radio == Q_NULLPTR) {
        return;
    }

    if (codec == 0) {
        codec = 4;
    }
    if (sampleRate == 0) {
        sampleRate = 16000;
    }

    if (radio->rxaudio == Q_NULLPTR) {
        radio->rxAudioSetup.codec = codec;
        radio->rxAudioSetup.sampleRate = sampleRate;
        radio->rxAudioSetup.latency = 150;
        radio->rxAudioSetup.blockSize = 10;
        radio->rxAudioSetup.isinput = true;
        // Native clients may ask for 2-channel codecs; a mono one keeps the
        // left channel, as always (wfshare sets Sum on the same setup).
        radio->rxAudioSetup.stereoToMono = stereoToMonoMode::Left;
        memcpy(radio->rxAudioSetup.guid, radio->guid, GUIDLEN);

        qInfo(logAudio()) << "Starting server RX audio input"
                          << "device" << radio->rxAudioSetup.name
                          << "codec" << radio->rxAudioSetup.codec
                          << "sampleRate" << radio->rxAudioSetup.sampleRate;
    } else if (radio->rxAudioSetup.codec != codec || radio->rxAudioSetup.sampleRate != sampleRate) {
        qWarning(logAudio()) << "Ignoring Yaesu server RX audio format change while audio is active"
                             << "active codec" << radio->rxAudioSetup.codec
                             << "active sampleRate" << radio->rxAudioSetup.sampleRate
                             << "requested codec" << codec
                             << "requested sampleRate" << sampleRate;
    }

    if (radio->rxaudio == Q_NULLPTR) {
        radio->rxaudio = newAudioHandler(radio->rxAudioSetup.type, true);
        if (radio->rxaudio == Q_NULLPTR) {
            qCritical(logAudio()) << "Unsupported native server receive audio handler selected" << radio->rxAudioSetup.type;
            return;
        }

        radio->rxAudioThread = new QThread(this);
        radio->rxAudioThread->setObjectName(QStringLiteral("nativeServerRxAudio()"));
        radio->rxaudio->moveToThread(radio->rxAudioThread);
        radio->rxAudioThread->start(QThread::TimeCriticalPriority);
        connect(radio->rxAudioThread, SIGNAL(finished()), radio->rxaudio, SLOT(deleteLater()));

#if (QT_VERSION >= QT_VERSION_CHECK(5,10,0))
        QMetaObject::invokeMethod(radio->rxaudio, [radio]() {
            radio->rxaudio->init(radio->rxAudioSetup);
        }, Qt::QueuedConnection);
#else
        QMetaObject::invokeMethod(radio->rxaudio, "init", Qt::QueuedConnection, Q_ARG(audioSetup, radio->rxAudioSetup));
#endif
    }

    if (server != Q_NULLPTR) {
        connect(radio->rxaudio, SIGNAL(haveAudioData(audioPacket)), server, SLOT(receiveAudioData(audioPacket)), Qt::UniqueConnection);
    }
}

void servermain::stopNativeServerRxAudio(RIGCONFIG *radio)
{
    if (radio == Q_NULLPTR || radio->rxaudio == Q_NULLPTR || radio->rxAudioThread == Q_NULLPTR) {
        return;
    }

    qInfo(logAudio()) << "Stopping server RX audio input";
    radio->rxaudio->dispose();
    radio->rxAudioThread->quit();
    radio->rxAudioThread->wait();
    radio->rxaudio = Q_NULLPTR;
    radio->rxAudioThread = Q_NULLPTR;
}

void servermain::ensureNativeServerTxAudio(RIGCONFIG *radio, quint8 codec, quint32 sampleRate)
{
    if (!serverConfig.enabled || prefs.manufacturer != manufYaesu || radio == Q_NULLPTR) {
        return;
    }

    if (codec == 0) {
        codec = 4;
    }
    if (sampleRate == 0) {
        sampleRate = 16000;
    }

    if (radio->txaudio != Q_NULLPTR) {
        if (radio->txAudioSetup.codec != codec || radio->txAudioSetup.sampleRate != sampleRate) {
            qWarning(logAudio()) << "Ignoring Yaesu server TX audio format change while audio is active"
                                 << "active codec" << radio->txAudioSetup.codec
                                 << "active sampleRate" << radio->txAudioSetup.sampleRate
                                 << "requested codec" << codec
                                 << "requested sampleRate" << sampleRate;
        }
        return;
    }

    radio->txAudioSetup.codec = codec;
    radio->txAudioSetup.sampleRate = sampleRate;
    radio->txAudioSetup.latency = radio->txAudioSetup.latency == 0 ? quint16(150) : radio->txAudioSetup.latency;
    radio->txAudioSetup.isinput = false;
    memcpy(radio->txAudioSetup.guid, radio->guid, GUIDLEN);

    qInfo(logAudio()) << "Starting server TX audio output"
                      << "device" << radio->txAudioSetup.name
                      << "codec" << radio->txAudioSetup.codec
                      << "sampleRate" << radio->txAudioSetup.sampleRate;

    radio->txaudio = newAudioHandler(radio->txAudioSetup.type, false);
    if (radio->txaudio == Q_NULLPTR) {
        qCritical(logAudio()) << "Unsupported native server transmit audio handler selected" << radio->txAudioSetup.type;
        return;
    }

    radio->txAudioThread = new QThread(this);
    radio->txAudioThread->setObjectName(QStringLiteral("nativeServerTxAudio()"));
    radio->txaudio->moveToThread(radio->txAudioThread);
    radio->txAudioThread->start(QThread::TimeCriticalPriority);
    connect(radio->txAudioThread, SIGNAL(finished()), radio->txaudio, SLOT(deleteLater()));

#if (QT_VERSION >= QT_VERSION_CHECK(5,10,0))
    QMetaObject::invokeMethod(radio->txaudio, [radio]() {
        radio->txaudio->init(radio->txAudioSetup);
    }, Qt::QueuedConnection);
#else
    QMetaObject::invokeMethod(radio->txaudio, "init", Qt::QueuedConnection, Q_ARG(audioSetup, radio->txAudioSetup));
#endif
}

void servermain::stopNativeServerTxAudio(RIGCONFIG *radio)
{
    if (radio == Q_NULLPTR || radio->txaudio == Q_NULLPTR || radio->txAudioThread == Q_NULLPTR) {
        return;
    }

    qInfo(logAudio()) << "Stopping server TX audio output";
    radio->txaudio->dispose();
    radio->txAudioThread->quit();
    radio->txAudioThread->wait();
    radio->txaudio = Q_NULLPTR;
    radio->txAudioThread = Q_NULLPTR;
}

void servermain::ensureWfShareRxAudio(RIGCONFIG *radio)
{
    if (!servesWfShare() || radio == Q_NULLPTR) {
        return;
    }

    quint8 codec = 0;
    quint32 sampleRate = 0;
    wfShareAudioCodec(&codec, &sampleRate);
    if (radio->rxaudio != Q_NULLPTR &&
        (radio->rxAudioSetup.codec != codec || radio->rxAudioSetup.sampleRate != sampleRate ||
         radio->rxAudioSetup.stereoToMono != wfShareRxMix)) {
        qInfo(logAudio()) << "Restarting wfshare RX audio input for the call's audio format";
        stopAudioThread(radio->rxaudio, radio->rxAudioThread);
    }

    if (radio->rxaudio == Q_NULLPTR) {
        radio->rxAudioSetup.codec = codec;
        radio->rxAudioSetup.sampleRate = sampleRate;
        radio->rxAudioSetup.latency = 150;
        radio->rxAudioSetup.isinput = true;
        // wfshare audio is mono end to end: both receivers of a dual-watch
        // radio unless the client asked for one (audioMix).
        radio->rxAudioSetup.stereoToMono = wfShareRxMix;
        memcpy(radio->rxAudioSetup.guid, radio->guid, GUIDLEN);

        qInfo(logAudio()) << "Starting wfshare RX audio input"
                          << "device" << radio->rxAudioSetup.name
                          << "codec" << radio->rxAudioSetup.codec
                          << "sampleRate" << radio->rxAudioSetup.sampleRate;

        radio->rxaudio = newAudioHandler(radio->rxAudioSetup.type, true);
        if (radio->rxaudio == Q_NULLPTR) {
            qCritical(logAudio()) << "Unsupported wfshare receive audio handler selected" << radio->rxAudioSetup.type;
            return;
        }

        radio->rxAudioThread = new QThread(this);
        radio->rxAudioThread->setObjectName(QStringLiteral("wfshareRxAudio()"));
        radio->rxaudio->moveToThread(radio->rxAudioThread);
        radio->rxAudioThread->start(QThread::TimeCriticalPriority);
        connect(radio->rxAudioThread, SIGNAL(finished()), radio->rxaudio, SLOT(deleteLater()));

#if (QT_VERSION >= QT_VERSION_CHECK(5,10,0))
        QMetaObject::invokeMethod(radio->rxaudio, [radio]() {
            radio->rxaudio->init(radio->rxAudioSetup);
        }, Qt::QueuedConnection);
#else
        QMetaObject::invokeMethod(radio->rxaudio, "init", Qt::QueuedConnection, Q_ARG(audioSetup, radio->rxAudioSetup));
#endif
    }

    connect(radio->rxaudio, &audioHandlerBase::haveAudioData, this, &servermain::sendWfShareAudio, Qt::UniqueConnection);
}

void servermain::sendWfShareAudio(const audioPacket &packet)
{
    if (!wfShareClientConnected || !wfShareClientHasSentCiv || wfShareStation == Q_NULLPTR) {
        return;
    }

    if (wfShareVoiceFormat == 0) {
        return;
    }
    wfShareTxFrames++;
    if (wfShareTxFrames <= 10 || wfShareTxFrames % 250 == 0) {
        qDebug(logSystem()).noquote()
            << QStringLiteral("wfshare station sent RX audio frame %1 bytes %2")
                   .arg(wfShareTxFrames)
                   .arg(packet.data.size());
    }
    wfShareStation->sendVoice(packet.data, iax::voicePayloadDurationMs(wfShareVoiceFormat, packet.data.size()));
}

void servermain::wfShareAudioCodec(quint8 *codec, quint32 *sampleRate) const
{
    // Before a call agrees a format, prepare for the preferred one.
    const quint64 preferred = prefs.wfShareAudioFormats.isEmpty() ? iax::FormatOpus
                                                                  : prefs.wfShareAudioFormats.first();
    if (!iax::voiceFormatToAudioCodec(wfShareVoiceFormat == 0 ? preferred : wfShareVoiceFormat,
                                      codec, sampleRate)) {
        *codec = 0x40;
        *sampleRate = 16000;
    }
}

void servermain::handleWfShareVoiceFormat(quint64 format)
{
    wfShareVoiceFormat = format;
    wfShareVoiceRxSeq = 0;
    if (format == 0 || serverConfig.rigs.isEmpty()) {
        return;
    }
    qInfo(logSystem()).noquote() << QStringLiteral("wfshare station audio format: %1").arg(iax::voiceFormatName(format));
    RIGCONFIG *radio = serverConfig.rigs.first();
    if (radio->rxaudio != Q_NULLPTR) {
        ensureWfShareRxAudio(radio); // reopens the radio's audio input if the format differs
    }
    quint8 codec = 0;
    quint32 sampleRate = 0;
    wfShareAudioCodec(&codec, &sampleRate);
    if (radio->txaudio != Q_NULLPTR &&
        (radio->txAudioSetup.codec != codec || radio->txAudioSetup.sampleRate != sampleRate)) {
        stopAudioThread(radio->txaudio, radio->txAudioThread); // reopened on the first TX audio
    }
}

void servermain::receiveWfShareVoice(const QByteArray &payload, quint64 format)
{
    if (serverConfig.rigs.isEmpty() || format != wfShareVoiceFormat) {
        return;
    }
    RIGCONFIG *radio = serverConfig.rigs.first();
    ensureWfShareTxAudio(radio);
    if (radio->txaudio == Q_NULLPTR) {
        return;
    }

    quint8 codec = 0;
    quint32 sampleRate = 0;
    wfShareAudioCodec(&codec, &sampleRate);
    audioPacket packet;
    packet.seq = ++wfShareVoiceRxSeq;
    packet.time = QTime::currentTime();
    packet.sent = 0;
    packet.data = payload;
    memcpy(packet.guid, radio->guid, GUIDLEN);
    packet.codec = codec;
    packet.sampleRate = sampleRate;
    packet.channels = 1;
    QMetaObject::invokeMethod(radio->txaudio, "incomingAudio",
                              Qt::QueuedConnection, Q_ARG(audioPacket, packet));
}

void servermain::ensureWfShareTxAudio(RIGCONFIG *radio)
{
    if (!servesWfShare() || radio == Q_NULLPTR) {
        return;
    }

    if (radio->rigCaps == Q_NULLPTR || !radio->rigCaps->hasTransmit) {
        return;
    }

    quint8 codec = 0;
    quint32 sampleRate = 0;
    wfShareAudioCodec(&codec, &sampleRate);
    if (radio->txaudio != Q_NULLPTR) {
        if (radio->txAudioSetup.codec == codec && radio->txAudioSetup.sampleRate == sampleRate) {
            return;
        }
        stopAudioThread(radio->txaudio, radio->txAudioThread);
    }

    radio->txAudioSetup.codec = codec;
    radio->txAudioSetup.sampleRate = sampleRate;
    radio->txAudioSetup.latency = radio->txAudioSetup.latency == 0 ? quint16(150) : radio->txAudioSetup.latency;
    radio->txAudioSetup.isinput = false;
    memcpy(radio->txAudioSetup.guid, radio->guid, GUIDLEN);

    qInfo(logAudio()) << "Starting wfshare TX audio output"
                      << "device" << radio->txAudioSetup.name
                      << "codec" << radio->txAudioSetup.codec
                      << "sampleRate" << radio->txAudioSetup.sampleRate;

    radio->txaudio = newAudioHandler(radio->txAudioSetup.type, false);
    if (radio->txaudio == Q_NULLPTR) {
        qCritical(logAudio()) << "Unsupported wfshare transmit audio handler selected" << radio->txAudioSetup.type;
        return;
    }

    radio->txAudioThread = new QThread(this);
    radio->txAudioThread->setObjectName(QStringLiteral("wfshareTxAudio()"));
    radio->txaudio->moveToThread(radio->txAudioThread);
    radio->txAudioThread->start(QThread::TimeCriticalPriority);
    connect(radio->txAudioThread, SIGNAL(finished()), radio->txaudio, SLOT(deleteLater()));

#if (QT_VERSION >= QT_VERSION_CHECK(5,10,0))
    QMetaObject::invokeMethod(radio->txaudio, [radio]() {
        radio->txaudio->init(radio->txAudioSetup);
    }, Qt::QueuedConnection);
#else
    QMetaObject::invokeMethod(radio->txaudio, "init", Qt::QueuedConnection, Q_ARG(audioSetup, radio->txAudioSetup));
#endif
}

void servermain::startWfShareStation()
{
    if (wfShareStation != Q_NULLPTR) {
        wfShareStation->disconnectFromServer();
        delete wfShareStation;
        wfShareStation = Q_NULLPTR;
    }
    wfSharePendingToClient.clear();
    wfShareClientHasSentCiv = false;

    if (!servesWfShare()) {
        return;
    }

    wfShareStation = new IaxClientSession(this);
    wfShareStation->setVoiceFormatPreference(prefs.wfShareAudioFormats);
    wfShareStats = IaxStats();
    connect(wfShareStation, &IaxClientSession::statsChanged, this, [this](const IaxStats &stats) {
        wfShareStats = stats;
    });
    {
        QStringList names;
        for (const quint64 format : prefs.wfShareAudioFormats) {
            names.append(iax::voiceFormatName(format));
        }
        qInfo(logSystem()).noquote() << QStringLiteral("wfshare station audio formats: %1").arg(names.join(QStringLiteral(", ")));
    }

    connect(wfShareStation, &IaxClientSession::debugMessage, this, [](const QString &message) {
        if (message.contains(QStringLiteral("incoming wfshare call accepted")) ||
            message.contains(QStringLiteral("direct wfshare call accepted")) ||
            message.contains(QStringLiteral("direct listener bound")) ||
            message.contains(QStringLiteral("the station is busy")) ||
            message.contains(QStringLiteral("the caller stopped answering")) ||
            message.contains(QStringLiteral("authentication failed")) ||
            message.startsWith(QStringLiteral("IAX stats:"))) {
            qInfo(logSystem()).noquote() << QStringLiteral("wfshare station: %1").arg(message);
        } else {
            qDebug(logSystem()).noquote() << QStringLiteral("wfshare station: %1").arg(message);
        }
    });
    connect(wfShareStation, &IaxClientSession::errorOccurred, this, [](const QString &message) {
        qWarning(logSystem()).noquote() << QStringLiteral("wfshare station failed: %1").arg(message);
    });
    connect(wfShareStation, &IaxClientSession::registrationChanged, this, [](bool registered) {
        qInfo(logSystem()) << (registered ? "wfshare station registered" : "wfshare station unregistered");
    });
    connect(wfShareStation, &IaxClientSession::connectedChanged, this, [this](bool connected) {
        wfShareClientConnected = connected;
        // Each call starts its frame numbering and hello exchange afresh.
        wfShareEncoder.reset();
        wfShareReassembler.reset();
        wfShareHelloSent = false;
        wfShareVersionErrorLogged = false;
        wfShareClientHello = wfShareProtocol::Hello();
        if (!connected) {
            wfShareClientHasSentCiv = false;
            wfSharePendingToClient.clear();
            wfShareScopeClock.invalidate();
        }
        // Each call hears both channels until its client chooses.
        if (wfShareRxMix != stereoToMonoMode::Sum) {
            wfShareRxMix = stereoToMonoMode::Sum;
            applyWfShareRxMix();
        }
        qInfo(logSystem()) << (connected ? "wfshare station call connected" : "wfshare station call disconnected");
    });
    // Audio travels in IAX voice frames in the format agreed for each call.
    connect(wfShareStation, &IaxClientSession::voiceFormatChanged, this, &servermain::handleWfShareVoiceFormat);
    connect(wfShareStation, &IaxClientSession::voiceReceived, this,
            [this](const QByteArray &payload, quint64 format, quint32 timestamp) {
                Q_UNUSED(timestamp)
                receiveWfShareVoice(payload, format);
            });
    connect(wfShareStation, &IaxClientSession::payloadReceived, this, &servermain::handleWfSharePayload);

    for (RIGCONFIG *radio : serverConfig.rigs) {
        if (radio->rig == Q_NULLPTR) {
            continue;
        }

        connect(radio->rig, &rigCommander::haveDataForServer, wfShareStation, [this](QByteArray data) {
            sendWfShareRigData(data);
        });
        // Yaesu's scope comes from its SPI port, not from CAT replies.
        connect(radio->rig, &rigCommander::haveScopeDataForServer, wfShareStation, [this](QByteArray block) {
            sendWfShareScopeBlock(block);
        });

        ensureWfShareRxAudio(radio);
    }

    if (prefs.serveProtocol == ServeProtocol::WfShareDirect) {
        const quint16 directPort = prefs.wfShareDirectPort == 0 ? quint16(4569) : prefs.wfShareDirectPort;
        qInfo(logSystem()).noquote()
            << QStringLiteral("wfshare direct: listening on UDP %1").arg(directPort);
        wfShareStation->listenForDirectCalls(directPort, [this](const QString &username) -> QStringList {
            for (const SERVERUSER &user : serverConfig.users) {
                if (user.username == username && !user.password.trimmed().isEmpty()) {
                    return { user.password, decodedServerPassword(user.password) };
                }
            }
            return {};
        });
        return;
    }

    const QString host = prefs.wfShareHost.trimmed().isEmpty()
                             ? QStringLiteral("pbx.wfshare.org")
                             : prefs.wfShareHost.trimmed();
    const QString username = prefs.wfShareUsername.trimmed();
    if (username.isEmpty()) {
        qWarning(logSystem()) << "wfshare station disabled: username is empty";
        return;
    }

    const quint16 port = prefs.wfSharePort == 0 ? quint16(4569) : prefs.wfSharePort;
    qInfo(logSystem()).noquote()
        << QStringLiteral("wfshare station: registering %1 at %2:%3")
               .arg(username, host)
               .arg(port);

    wfShareStation->registerWithServer(host, port, username, prefs.wfSharePassword, 60);
}

RadioTransportChannel servermain::wfShareRigChannel() const
{
    return prefs.manufacturer == manufIcom ? RadioTransportChannel::Civ : RadioTransportChannel::Cat;
}

void servermain::sendWfShareRigData(const QByteArray &data)
{
    if (!wfShareClientConnected || !wfShareClientHasSentCiv || wfShareStation == Q_NULLPTR) {
        return;
    }

    auto send = [this](RadioTransportChannel channel, const QByteArray &payload) {
        wfShareTxFrames++;
        if (wfShareTxFrames <= 10 || wfShareTxFrames % 100 == 0) {
            const QString kind = channel == RadioTransportChannel::Scope ? QStringLiteral("scope")
                                 : channel == RadioTransportChannel::Civ ? QStringLiteral("CI-V")
                                                                         : QStringLiteral("CAT");
            qDebug(logSystem()).noquote()
                << QStringLiteral("wfshare station sent %1 frame %2 bytes %3")
                       .arg(kind)
                       .arg(wfShareTxFrames)
                       .arg(payload.size());
        }
        // Meant as: rig replies must all arrive, a lost scope frame is replaced
        // by the next. Over IAX it is not: every message is a sequenced full
        // frame and is retransmitted (IaxClientSession::sendPayload), so a lost
        // scope frame is resent and holds up the frames behind it.
        sendWfShareMessage(channel, payload, channel != RadioTransportChannel::Scope);
    };

    if (wfShareRigChannel() == RadioTransportChannel::Cat) {
        const QByteArray commands = takeCompleteCatCommands(&wfSharePendingToClient, data);
        if (commands.isEmpty()) {
            return;
        }
        // A network Kenwood sends each scope sweep whole (##DD2, ##DD3). Those
        // go on the scope channel, where a client may treat them as
        // replaceable; serial DD2 chunks must arrive together, so they stay on
        // CAT. (Over IAX both channels are retransmitted; see send above.)
        // Not paced: like Icom's scope frames, the radio's own rate (DD0,
        // chosen by the client) sets the speed. A sweep is about 1.3 KB.
        if (!commands.contains("##DD")) {
            send(RadioTransportChannel::Cat, commands);
            return;
        }
        QByteArray replies;
        for (const QByteArray &command : commands.split(';')) {
            const QByteArray trimmed = command.trimmed();
            if (trimmed.isEmpty()) {
                continue;
            }
            if (trimmed.startsWith("##DD2") || trimmed.startsWith("##DD3")) {
                send(RadioTransportChannel::Scope, trimmed + ';');
            } else {
                replies.append(command + ';');
            }
        }
        if (!replies.isEmpty()) {
            send(RadioTransportChannel::Cat, replies);
        }
        return;
    }

    for (const QByteArray &frame : extractCompleteCivFrames(&wfSharePendingToClient, data)) {
        send(isCivScopeFrame(frame) ? RadioTransportChannel::Scope : RadioTransportChannel::Civ, frame);
    }
}

void servermain::sendWfShareScopeBlock(const QByteArray &block)
{
    if (!wfShareClientConnected || !wfShareClientHasSentCiv || wfShareStation == Q_NULLPTR) {
        return;
    }
    if (wfShareScopeClock.isValid() && wfShareScopeClock.elapsed() < wfShareScopeIntervalMs) {
        return;
    }
    wfShareScopeClock.start();
    sendWfShareMessage(RadioTransportChannel::Scope, block, false);
}

void servermain::applyWfShareRxMix()
{
    // Changed on the running input, so the call's audio does not stop. A
    // mono input has nothing to choose from; say so if the client asked.
    for (RIGCONFIG *radio : serverConfig.rigs) {
        if (radio == Q_NULLPTR || radio->rxaudio == Q_NULLPTR) {
            continue;
        }
        radio->rxAudioSetup.stereoToMono = wfShareRxMix;
        audioHandlerBase *handler = radio->rxaudio;
        const stereoToMonoMode mode = wfShareRxMix;
        QString mono;   // empty for radios the call does not use
        if (radio == serverConfig.rigs.first()) {
            mono = radio->lan
                ? QStringLiteral("the network radio's receive audio has one channel")
                : QStringLiteral("the audio input \"%1\" has one channel").arg(radio->rxAudioSetup.name);
            if (radio->lan && prefs.manufacturer == manufIcom) {
                mono += QStringLiteral(" (LanRxAudioFormat=%1). For a radio with two receivers, set "
                                       "LanRxAudioFormat=%2 and restart wfserver")
                            .arg(lanCodecKey(radio->lanRxCodec), lanCodecKey(lanCodecPcm16Bit2ch));
            }
        }
        QMetaObject::invokeMethod(handler, [handler, mode, mono]() {
            handler->setStereoToMono(mode);
            // Known only here: the device is opened in the handler's thread.
            if (mode != stereoToMonoMode::Sum && !mono.isEmpty() && handler->deviceChannels() == 1) {
                qWarning(logSystem()).noquote()
                    << QStringLiteral("wfshare client asked for the %1 receive channel, which is not possible: %2")
                           .arg(stereoToMonoName(mode), mono);
            }
        }, Qt::QueuedConnection);
    }
}

void servermain::sendWfShareMessage(RadioTransportChannel channel, const QByteArray &data, bool reliable)
{
    if (wfShareStation == Q_NULLPTR) {
        return;
    }
    const QList<QByteArray> frames = wfShareEncoder.encodeMessage(channel, data);
    for (const QByteArray &frame : frames) {
        wfShareStation->sendPayload(frame, reliable);
    }
}

void servermain::sendWfShareHello()
{
    if (wfShareHelloSent) {
        return;
    }
    wfShareHelloSent = true;
    wfShareProtocol::Hello hello;
    hello.role = QStringLiteral("station");
    hello.manufacturer = manufacturerName(prefs.manufacturer);
    hello.software = QStringLiteral("wfserver %1").arg(QStringLiteral(WFVIEW_VERSION));
    if (!serverConfig.rigs.isEmpty() && serverConfig.rigs.first() != Q_NULLPTR) {
        const RIGCONFIG *radio = serverConfig.rigs.first();
        hello.radio = radio->modelName;
        // The client sends the commands that suit this connection.
        hello.radioLink = wfShareProtocol::radioLinkName(radio->lan ? radio->lanPrefs.connectionType
                                                                    : connectionUSB);
    }
    hello.features = wfShareProtocol::localFeatures();
    hello.maxMessage = radioTransportFrame::defaultMaxMessage;
    sendWfShareMessage(RadioTransportChannel::Session, wfShareProtocol::encodeHello(hello), true);
}

void servermain::handleWfSharePayload(const QByteArray &payload)
{
    radioTransportFrame::Reassembler::Message message;
    switch (wfShareReassembler.push(payload, &message)) {
    case radioTransportFrame::Reassembler::Pending:
        return;
    case radioTransportFrame::Reassembler::Dropped:
        qDebug(logSystem()) << "wfshare station dropped a broken or unsupported message; dropped so far:"
                            << wfShareReassembler.droppedMessages();
        return;
    case radioTransportFrame::Reassembler::Invalid:
        if (wfShareReassembler.lastDecodeResult() == radioTransportFrame::DecodeUnsupportedVersion) {
            if (!wfShareVersionErrorLogged) {
                wfShareVersionErrorLogged = true;
                qWarning(logSystem()).noquote()
                    << QStringLiteral("wfshare station: the client uses transport frame version %1, this wfserver "
                                      "uses version %2; update both to the same wfview release")
                           .arg(wfShareReassembler.lastVersion())
                           .arg(radioTransportFrame::version);
            }
        } else {
            qWarning(logSystem()) << "wfshare station received an invalid transport frame";
        }
        return;
    case radioTransportFrame::Reassembler::Complete:
        break;
    }

    if (message.channel == RadioTransportChannel::Session) {
        handleWfShareSessionMessage(message.payload);
        return;
    }
    if (message.channel != wfShareRigChannel()) {
        qDebug(logSystem()) << "wfshare station ignored a message on channel" << message.channelByte;
        return;
    }

    wfShareRxFrames++;
    if (!wfShareClientHasSentCiv) {
        // A client whose hello was lost: talk anyway.
        wfShareClientHasSentCiv = true;
        sendWfShareHello();
    }
    if (wfShareRxFrames <= 10 || wfShareRxFrames % 100 == 0) {
        qDebug(logSystem()).noquote()
            << QStringLiteral("wfshare station received rig data %1 bytes %2")
                   .arg(wfShareRxFrames)
                   .arg(message.payload.size());
    }

    if (serverConfig.rigs.isEmpty() || serverConfig.rigs.first()->rig == Q_NULLPTR) {
        qWarning(logSystem()) << "wfshare station received rig data but no rig is available";
        return;
    }

    RIGCONFIG *radio = serverConfig.rigs.first();
    QMetaObject::invokeMethod(radio->rig, [radio, data = message.payload]() {
        radio->rig->dataFromServer(data);
    }, Qt::QueuedConnection);
}

void servermain::handleWfShareSessionMessage(const QByteArray &payload)
{
    QString type;
    QCborMap fields;
    if (!wfShareProtocol::decodeMessage(payload, &type, &fields)) {
        qWarning(logSystem()) << "wfshare station received an unreadable session message";
        return;
    }
    if (type == wfShareProtocol::typeHello()) {
        wfShareClientHello = wfShareProtocol::helloFromFields(fields);
        qInfo(logSystem()).noquote() << QStringLiteral("wfshare client: %1")
                                            .arg(wfShareProtocol::describeHello(wfShareClientHello));
        const QString make = manufacturerName(prefs.manufacturer);
        if (!wfShareClientHello.manufacturer.isEmpty() &&
            wfShareClientHello.manufacturer.compare(make, Qt::CaseInsensitive) != 0) {
            // The client sees this station's make in our hello and hangs up.
            qWarning(logSystem()).noquote()
                << QStringLiteral("wfshare client is set up for %1, this station has %2")
                       .arg(wfShareClientHello.manufacturer, make);
        }
        wfShareClientHasSentCiv = true;
        wfShareHelloSent = false;   // answer every hello: a repeat means ours may be lost
        sendWfShareHello();
        return;
    }
    if (type == wfShareProtocol::typeAudioMix()) {
        const QString channel = wfShareProtocol::audioMixFromFields(fields);
        if (channel.isEmpty()) {
            qDebug(logSystem()) << "wfshare station ignored an audioMix it does not understand";
            return;
        }
        wfShareRxMix = channel == QLatin1String("left")    ? stereoToMonoMode::Left
                       : channel == QLatin1String("right") ? stereoToMonoMode::Right
                                                           : stereoToMonoMode::Sum;
        qInfo(logSystem()).noquote() << QStringLiteral("wfshare client asked for %1 receive audio").arg(channel);
        applyWfShareRxMix();
        return;
    }
    // Message types from newer peers are ignored.
    qDebug(logSystem()).noquote() << QStringLiteral("wfshare station ignored session message \"%1\"").arg(type);
}


void servermain::setDefPrefs()
{
    defPrefs.manufacturer = manufIcom;
    defPrefs.radioCIVAddr = 0x00; // previously was 0x94 for 7300.
    defPrefs.CIVisRadioModel = false;
    defPrefs.pttType = pttCIV;
    defPrefs.serialPortRadio = QString("auto");
    defPrefs.serialPortBaud = 115200;
    defPrefs.localAFgain = 255;
    defPrefs.tcpPort = 0;
    defPrefs.audioSystem = qtAudio;
    defPrefs.rxAudio.name = QString("default");
    defPrefs.txAudio.name = QString("default");
    defPrefs.wfShareHost = QStringLiteral("pbx.wfshare.org");
    defPrefs.wfSharePort = 4569;
    defPrefs.wfShareUsername.clear();
    defPrefs.wfSharePassword.clear();
    defPrefs.wfShareDirectPort = 4569;

    udpDefPrefs.ipAddress = QString("");
    udpDefPrefs.controlLANPort = 50001;
    udpDefPrefs.serialLANPort = 50002;
    udpDefPrefs.audioLANPort = 50003;
    udpDefPrefs.scopeLANPort = 50004;
    udpDefPrefs.connectionType = connectionLAN;
    udpDefPrefs.waterfallFormat = 0;
    udpDefPrefs.halfDuplex = false;
    udpDefPrefs.adminLogin = false;
    udpDefPrefs.username = QString("");
    udpDefPrefs.password = QString("");
    udpDefPrefs.clientName = QHostInfo::localHostName();

}

void servermain::loadSettings()
{
    qInfo(logSystem()) << "Loading settings from " << settings->fileName();
    prefs.audioSystem = normalizeAudioType(settings->value("AudioSystem", defPrefs.audioSystem).toInt());
    prefs.manufacturer = static_cast<manufacturersType_t>(settings->value("Manufacturer",defPrefs.manufacturer).toInt());

    int numRadios = settings->beginReadArray("Radios");
    if (numRadios == 0) {
        settings->endArray();

        // We assume that QSettings is empty as there are no radios configured, create new:
        qInfo(logSystem()) << "Creating new settings file " << settings->fileName();
        settings->setValue("AudioSystem", defPrefs.audioSystem);
        settings->setValue("Manufacturer", defPrefs.manufacturer);

        numRadios = 1;
        settings->beginWriteArray("Radios");
        for (int i = 0; i < numRadios; i++)
        {
            settings->setArrayIndex(i);
            settings->setValue("RigCIVuInt", defPrefs.radioCIVAddr);
            settings->setValue("PTTType", defPrefs.pttType);
            settings->setValue("SerialPortRadio", defPrefs.serialPortRadio);
            settings->setValue("RigName", "<NONE>");
            settings->setValue("SerialPortBaud", defPrefs.serialPortBaud);
            settings->setValue("AudioInput", "default");
            settings->setValue("AudioOutput", "default");
            settings->setValue("WaterfallFormat", 0);
        }
        settings->endArray();

        settings->beginGroup("Server");
        settings->setValue("ServerEnabled", true);
        settings->setValue("ServeProtocol", serveProtocol::key(ServeProtocol::Native));
        settings->setValue("ServerControlPort", udpDefPrefs.controlLANPort);
        settings->setValue("ServerCivPort", udpDefPrefs.serialLANPort);
        settings->setValue("ServerAudioPort", udpDefPrefs.audioLANPort);
        settings->setValue("ServerScopePort", udpDefPrefs.scopeLANPort);
        settings->setValue("ServerListenAddress", QString());

        settings->beginWriteArray("Users");
        settings->setArrayIndex(0);
        settings->setValue("Username", "user");
        QByteArray pass;
        passcode("password", pass);
        settings->setValue("Password", QString(pass));
        settings->setValue("UserType", 0);

        settings->endArray();
    
        settings->endGroup();
        settings->sync();

    } else {
        settings->endArray();
    }

    numRadios = settings->beginReadArray("Radios");
    int tempNum = numRadios;
    
    for (int i = 0; i < numRadios; i++) {
        settings->setArrayIndex(i);
        RIGCONFIG* tempPrefs = new RIGCONFIG();
        tempPrefs->civAddr = settings->value("RigCIVuInt", defPrefs.radioCIVAddr).toUInt();

        tempPrefs->pttType = (pttType_t)settings->value("PTTType", defPrefs.pttType).toInt();
        // Workaround for old config option
        if ((bool)settings->value("ForceRTSasPTT", false).toBool())
            tempPrefs->pttType = pttRTS;
        tempPrefs->serialPort = settings->value("SerialPortRadio", defPrefs.serialPortRadio).toString();
        tempPrefs->rigName = settings->value("RigName", "<NONE>").toString();
        tempPrefs->baudRate = (quint32)settings->value("SerialPortBaud", defPrefs.serialPortBaud).toInt();
        tempPrefs->rxAudioSetup.name = settings->value("AudioInput", "default").toString();
        tempPrefs->txAudioSetup.name = settings->value("AudioOutput", "default").toString();
        tempPrefs->waterfallFormat = settings->value("WaterfallFormat", 0).toInt();
        tempPrefs->rxAudioSetup.type = prefs.audioSystem;
        tempPrefs->txAudioSetup.type = prefs.audioSystem;

        // Connection=lan: the radio is reached over its own network interface
        // (for example an IC-705 over Wi-Fi) and re-served from here.
        const QString connection = settings->value("Connection", "serial").toString().trimmed().toLower();
        tempPrefs->lan = connection == QLatin1String("lan");
        if (tempPrefs->lan) {
            // No sound device: the radio's audio arrives over the network.
            tempPrefs->rxAudioSetup.type = radioStreamAudio;
            tempPrefs->txAudioSetup.type = radioStreamAudio;
            udpPreferences &lan = tempPrefs->lanPrefs;
            lan = udpDefPrefs;
            lan.ipAddress = settings->value("LanAddress", QString()).toString().trimmed();
            lan.controlLANPort = quint16(settings->value("LanControlPort", udpDefPrefs.controlLANPort).toUInt());
            lan.serialLANPort = quint16(settings->value("LanSerialPort", udpDefPrefs.serialLANPort).toUInt());
            lan.audioLANPort = quint16(settings->value("LanAudioPort", udpDefPrefs.audioLANPort).toUInt());
            lan.scopeLANPort = quint16(settings->value("LanScopePort", udpDefPrefs.scopeLANPort).toUInt());
            lan.username = settings->value("LanUsername", QString()).toString();
            lan.password = settings->value("LanPassword", QString()).toString();
            // Kenwood: whether LanUsername is an administrator on the radio.
            // The login says which, and the radio refuses a wrong claim.
            lan.adminLogin = settings->value("LanAdminLogin", false).toBool();
            if (settings->contains("LanLatency")) {
                const int latency = settings->value("LanLatency").toInt();
                tempPrefs->lanLatency = quint16(qBound(30, latency, 1000));
                if (latency != tempPrefs->lanLatency) {
                    qWarning(logSystem()) << "Radio" << i << "LanLatency" << latency
                                          << "is outside 30-1000 ms, using" << tempPrefs->lanLatency;
                }
            }
            loadLanAudioFormats(tempPrefs, i);
            lan.connectionType = normalizeConnectionType(
                settings->value("LanConnectionType", int(udpDefPrefs.connectionType)).toInt());
            if (lan.ipAddress.isEmpty()) {
                qCritical(logSystem()) << "Radio" << i << "is set to Connection=lan but LanAddress is empty";
            } else {
                qInfo(logSystem()).noquote()
                    << QStringLiteral("Radio %1 will be reached over the network at %2, control port %3")
                           .arg(i).arg(lan.ipAddress).arg(lan.controlLANPort);
            }
        } else if (connection != QLatin1String("serial")) {
            qWarning(logSystem()) << "Radio" << i << "has unknown Connection" << connection << "- using serial";
        }

        if (!tempPrefs->lan && tempPrefs->serialPort == "auto") {
            // Find the ICOM radio connected, or, if none, fall back to OS default.
            // qInfo(logSystem()) << "Searching for serial port...";
            QString serialPortRig="";
            bool found = false;
            // First try to find first Icom port:
            for(const QSerialPortInfo & serialPortInfo: QSerialPortInfo::availablePorts())
            {
                if (serialPortInfo.serialNumber().left(3) == "IC-") {
                    qInfo(logSystem()) << "Icom Serial Port found: " << serialPortInfo.portName() << "S/N" << serialPortInfo.serialNumber();
#if defined(Q_OS_LINUX) || defined(Q_OS_MAC)
                    tempPrefs->serialPort = (QString("/dev/") + serialPortInfo.portName());
#else
                    tempPrefs->serialPort = serialPortInfo.portName();
#endif
                    tempPrefs->rigName = serialPortInfo.serialNumber();
                    found = true;
                    break;
                }
            }

            if (!found) {
                QDirIterator it73("/dev/serial/by-id", QStringList() << "*IC-7300*", QDir::Files, QDirIterator::Subdirectories);
                QDirIterator it97("/dev/serial", QStringList() << "*IC-9700*A*", QDir::Files, QDirIterator::Subdirectories);
                QDirIterator it785x("/dev/serial", QStringList() << "*IC-785*A*", QDir::Files, QDirIterator::Subdirectories);
                QDirIterator it705("/dev/serial", QStringList() << "*IC-705*A", QDir::Files, QDirIterator::Subdirectories);
                QDirIterator it7610("/dev/serial", QStringList() << "*IC-7610*A", QDir::Files, QDirIterator::Subdirectories);
                QDirIterator itR8600("/dev/serial", QStringList() << "*IC-R8600*A", QDir::Files, QDirIterator::Subdirectories);

                if(!it73.filePath().isEmpty())
                {
                    // IC-7300
                    tempPrefs->serialPort = it73.filePath(); // first
                } else if(!it97.filePath().isEmpty())
                {
                    // IC-9700
                    tempPrefs->serialPort = it97.filePath();
                } else if(!it785x.filePath().isEmpty())
                {
                    // IC-785x
                    tempPrefs->serialPort = it785x.filePath();
                } else if(!it705.filePath().isEmpty())
                {
                    // IC-705
                    tempPrefs->serialPort = it705.filePath();
                } else if(!it7610.filePath().isEmpty())
                {
                    // IC-7610
                    tempPrefs->serialPort = it7610.filePath();
                } else if(!itR8600.filePath().isEmpty())
                {
                    // IC-R8600
                    tempPrefs->serialPort = itR8600.filePath();
                }
                else {
                    //fall back:
                    qInfo(logSystem()) << "Could not find an Icom serial port. Falling back to OS default. Use --port to specify, or modify preferences.";
                    qInfo(logSystem()) << "Found serial ports:";
                    for(const QSerialPortInfo & serialPortInfo: QSerialPortInfo::availablePorts())
                    {
                            qInfo(logSystem()) << serialPortInfo.portName() << "Manufacturer:" << serialPortInfo.manufacturer() << "S/N:" << serialPortInfo.serialNumber();
                    }

#ifdef Q_OS_MAC
                    tempPrefs->serialPort = QString("/dev/tty.SLAB_USBtoUART");
#endif
#ifdef Q_OS_LINUX
                    tempPrefs->serialPort = QString("/dev/ttyUSB0");
#endif
#ifdef Q_OS_WIN
                    tempPrefs->serialPort = QString("COM1");
#endif
                }
            }
        }

        QString guid = settings->value("GUID", "").toString();
        if (guid.isEmpty()) {
            guid = QUuid::createUuid().toString();
            settings->setValue("GUID", guid);
        }
#if (QT_VERSION >= QT_VERSION_CHECK(5,10,0))
        memcpy(tempPrefs->guid, QUuid::fromString(guid).toRfc4122().constData(), GUIDLEN);
#endif
        tempPrefs->rxAudioSetup.isinput = true;
        tempPrefs->txAudioSetup.isinput = false;
        tempPrefs->rxAudioSetup.localAFgain = 255;
        tempPrefs->txAudioSetup.localAFgain = 255;
        tempPrefs->rxAudioSetup.resampleQuality = 4;
        tempPrefs->txAudioSetup.resampleQuality = 4;

        tempPrefs->rig = Q_NULLPTR;
        tempPrefs->rigThread = Q_NULLPTR;

        serverConfig.rigs.append(tempPrefs);
        if (tempNum == 0) {
            settings->endGroup();
        }
    }
    if (tempNum > 0) {
        settings->endArray();
    }


    // The servers treat a network-connected radio as server-wide: its audio
    // comes from the radio connection, not local audio devices.
    int lanRadios = 0;
    for (const RIGCONFIG *radio : serverConfig.rigs) {
        if (radio->lan)
            lanRadios++;
    }
    serverConfig.lan = lanRadios > 0;
    if (lanRadios > 0 && lanRadios < serverConfig.rigs.size()) {
        qWarning(logSystem()) << "Mixing network and serial radios is not supported; treating all as network radios";
    }

    settings->beginGroup("Server");
    bool protocolKnown = false;
    prefs.serveProtocol = serveProtocol::read(*settings, &protocolKnown);
    if (!protocolKnown && settings->contains("ServeProtocol")) {
        qWarning(logSystem()).noquote()
            << QStringLiteral("ServeProtocol=%1 is not valid; use native, wfshare or wfshare-direct")
                   .arg(settings->value("ServeProtocol").toString());
    }
    qInfo(logSystem()).noquote() << QStringLiteral("Clients connect by: %1%2")
                                        .arg(serveProtocol::key(prefs.serveProtocol),
                                             protocolKnown ? QString()
                                                           : QStringLiteral(" (set ServeProtocol to choose)"));
    // wfserver never honoured ServerEnabled=false; ServeProtocol decides.
    serverConfig.enabled = !servesWfShare();
    serverConfig.controlPort = settings->value("ServerControlPort", 50001).toInt();
    serverConfig.civPort = settings->value("ServerCivPort", 50002).toInt();
    serverConfig.audioPort = settings->value("ServerAudioPort", 50003).toInt();
    serverConfig.scopePort = settings->value("ServerScopePort", 50004).toInt();
    serverConfig.listenAddress = settings->value("ServerListenAddress", QString()).toString();
    prefs.wfShareHost = settings->value("WfShareHost", defPrefs.wfShareHost).toString();
    prefs.wfSharePort = settings->value("WfSharePort", defPrefs.wfSharePort).toUInt();
    prefs.wfShareUsername = settings->value("WfShareUsername", defPrefs.wfShareUsername).toString();
    prefs.wfSharePassword = settings->value("WfSharePassword", defPrefs.wfSharePassword).toString();
    prefs.wfShareDirectPort = settings->value("WfShareDirectPort", defPrefs.wfShareDirectPort).toUInt();
    // Which audio formats the station accepts, best first, e.g.
    // "opus,slin16,slin,ulaw". Empty or unrecognised means all of them.
    prefs.wfShareAudioFormats = iax::parseVoiceFormatList(settings->value("WfShareAudioFormats").toString());
    if (prefs.wfShareAudioFormats.isEmpty()) {
        prefs.wfShareAudioFormats = iax::defaultVoicePreference();
    }

    serverConfig.users.clear();

    int numUsers = settings->beginReadArray("Users");
    if (numUsers > 0) {
        {
            for (int f = 0; f < numUsers; f++)
            {
                settings->setArrayIndex(f);
                SERVERUSER user;
                user.username = settings->value("Username", "").toString();
                user.password = settings->value("Password", "").toString();
                user.userType = settings->value("UserType", 0).toInt();
                serverConfig.users.append(user);
            }
        }
        settings->endArray();
    }

    settings->endGroup();
    settings->sync();

#if defined(RTAUDIO)
    delete audio;
#endif

}

void servermain::loadLanAudioFormats(RIGCONFIG *radio, int index)
{
    // Called with the radio's settings group open.
    const auto read = [&](const QString &setting, bool tx, quint8 *codec) {
        const QString key = settings->value(setting).toString().trimmed();
        if (key.isEmpty()) {
            return; // keep the default
        }
        if (prefs.manufacturer != manufIcom) {
            qWarning(logSystem()).noquote() << QStringLiteral("Radio %1: %2 is only used for Icom radios").arg(index).arg(setting);
            return;
        }
        QStringList names;
        const quint8 wanted = lanCodecFromKey(key);
        for (const lanCodecInfo &info : lanRadioCodecs(prefs.manufacturer, tx)) {
            if (info.codec == wanted) {
                *codec = wanted;
                return;
            }
            names.append(lanCodecKey(info.codec));
        }
        qWarning(logSystem()).noquote()
            << QStringLiteral("Radio %1: %2=%3 is not valid, using %4; use one of %5")
                   .arg(QString::number(index), setting, key, lanCodecKey(*codec), names.join(QStringLiteral(", ")));
    };
    read(QStringLiteral("LanRxAudioFormat"), false, &radio->lanRxCodec);
    read(QStringLiteral("LanTxAudioFormat"), true, &radio->lanTxCodec);
    qInfo(logSystem()).noquote() << QStringLiteral("Radio %1 network audio formats: receive %2, transmit %3")
                                        .arg(QString::number(index), lanCodecKey(radio->lanRxCodec),
                                             lanCodecKey(radio->lanTxCodec));
}

void servermain::updateAudioDevices()
{

    for (RIGCONFIG* rig : serverConfig.rigs)
    {
        if (rig->lan) {
            // Its audio is the radio's network stream, not a sound device.
            rig->rxAudioSetup.name = QStringLiteral("network radio stream");
            rig->txAudioSetup.name = QStringLiteral("network radio stream");
            continue;
        }
        qDebug(logAudio()) << "Rig" << rig->rigName << "configured rxAudio device:" << rig->rxAudioSetup.name;
        qDebug(logAudio()) << "Rig" << rig->rigName << "configured txAudio device:" << rig->txAudioSetup.name;

        int inputNum = audioDev->findInput(rig->rigName, rig->rxAudioSetup.name);
        int outputNum = audioDev->findOutput(rig->rigName, rig->txAudioSetup.name);

        if (prefs.audioSystem == qtAudio) {
            rig->rxAudioSetup.port = audioDev->getInputDeviceInfo(inputNum);
            rig->txAudioSetup.port = audioDev->getOutputDeviceInfo(outputNum);
        }
        else {
            rig->rxAudioSetup.portInt = audioDev->getInputDeviceInt(inputNum);
            rig->txAudioSetup.portInt = audioDev->getOutputDeviceInt(outputNum);
        }
        rig->rxAudioSetup.name = audioDev->getInputName(inputNum);
        rig->txAudioSetup.name = audioDev->getOutputName(outputNum);
    }

}

void servermain::receivePTTstatus(bool pttOn)
{
    // This is the only place where amTransmitting and the transmit button text should be changed:
    //qInfo(logSystem()) << "PTT status: " << pttOn;
    amTransmitting = pttOn;
}

void servermain::handlePttLimit()
{
    // ptt time exceeded!
    std::cout << "Transmit timeout at 3 minutes. Sending PTT OFF command now.\n";
    emit setPTT(false);
    emit getPTT();
}

void servermain::receiveBaudRate(quint32 baud)
{
    qInfo() << "Received serial port baud rate from remote server:" << baud;
    prefs.serialPortBaud = baud;
}

void servermain::powerRigOn()
{
    emit sendPowerOn();
}

void servermain::powerRigOff()
{
    emit sendPowerOff();
}

void servermain::receiveStateInfo(rigstate* state)
{
    qInfo("Received rig state for wfmain");
    Q_UNUSED(state);
    //rigState = state;
}

void servermain::setManufacturer(manufacturersType_t man)
{

    this->rigList.clear();
    qInfo() << "Searching for radios with Manufacturer =" << man;

#if defined(Q_OS_MACOS) || defined(Q_OS_MAC)
    QString systemRigLocation = QCoreApplication::applicationDirPath() + "/../Resources/rigs";
#elif defined(Q_OS_LINUX)
    QString systemRigLocation = PREFIX "/share/wfview/rigs";
#else
    QString systemRigLocation = QCoreApplication::applicationDirPath() + "/rigs";
#endif

    QDir systemRigDir(systemRigLocation);
    // Rig description files found for any manufacturer.
    int rigFilesFound = 0;

    if (!systemRigDir.exists()) {
        qWarning() << "********* Rig directory does not exist ********";
    } else {
        QStringList rigs = systemRigDir.entryList(QStringList() << "*.rig" << "*.RIG", QDir::Files);
        for (QString &rig: rigs) {
            QSettings* rigSettings = new QSettings(systemRigDir.absoluteFilePath(rig), QSettings::Format::IniFormat);

#if (QT_VERSION < QT_VERSION_CHECK(6,0,0))
            rigSettings->setIniCodec("UTF-8");
#endif

            if (!rigSettings->childGroups().contains("Rig"))
            {
                qWarning() << rig << "Does not seem to be a rig description file";
                delete rigSettings;
                continue;
            }
            rigFilesFound++;

            const QVersionNumber ver = parseRigFileVersion(rigSettings->value("Version").toString());

            rigSettings->beginGroup("Rig");
            manufacturersType_t manuf = static_cast<manufacturersType_t>(rigSettings->value("Manufacturer", manufIcom).toInt());
            if (manuf == man) {
                quint16 civ = rigSettings->value("CIVAddress",0).toUInt();
                QString model = rigSettings->value("Model","").toString();
                QString path = systemRigDir.absoluteFilePath(rig);

                qDebug() << QString("Found Rig %0 with CI-V address of %1 and version %2").arg(model).arg(civ,4,10,QChar('0')).arg(ver.toString());
                // Any user modified rig files will override system provided ones.
                this->rigList.insert(civ,rigInfo(civ,model,path,ver));
            }
            rigSettings->endGroup();
            delete rigSettings;
        }
    }

    QString userRigLocation = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)+"/rigs";
    QDir userRigDir(userRigLocation);
    if (userRigDir.exists()){
        QStringList rigs = userRigDir.entryList(QStringList() << "*.rig" << "*.RIG", QDir::Files);
        for (QString& rig: rigs) {
            QSettings* rigSettings = new QSettings(userRigDir.absoluteFilePath(rig), QSettings::Format::IniFormat);

#if (QT_VERSION < QT_VERSION_CHECK(6,0,0))
            rigSettings->setIniCodec("UTF-8");
#endif

            if (!rigSettings->childGroups().contains("Rig"))
            {
                qWarning() << rig << "Does not seem to be a rig description file";
                delete rigSettings;
                continue;
            }
            rigFilesFound++;

            const QVersionNumber ver = parseRigFileVersion(rigSettings->value("Version").toString());

            rigSettings->beginGroup("Rig");

            manufacturersType_t manuf = static_cast<manufacturersType_t>(rigSettings->value("Manufacturer", manufIcom).toInt());
            if (manuf == man) {
                quint16 civ = rigSettings->value("CIVAddress",0).toUInt();
                QString model = rigSettings->value("Model","").toString();
                QString path = userRigDir.absoluteFilePath(rig);

                auto it = this->rigList.find(civ);

                if (it != this->rigList.end())
                {
                    if (ver.normalized() >= it.value().version.normalized()) {
                        qInfo() << QString("Found User Rig %0 with CI-V address of %1 and newer or same version than system one (%2>=%3)").arg(model).arg(civ,4,10,QChar('0')).arg(ver.toString()).arg(it.value().version.toString());
                        this->rigList.insert(civ,rigInfo(civ,model,path,ver));
                    }
                } else {
                    qInfo() << QString("Found New User Rig %0 with CI-V address of %1 version %2").arg(model).arg(civ,4,10,QChar('0')).arg(ver.toString());
                    this->rigList.insert(civ,rigInfo(civ,model,path,ver));
                }
                // Any user modified rig files will override system provided ones.
            }
            rigSettings->endGroup();
            delete rigSettings;
        }
    }

    if (rigFilesFound == 0) {
        const auto describe = [](const QDir& dir) {
            return QDir::toNativeSeparators(dir.absolutePath())
                   + (dir.exists() ? " (no rig files)" : " (folder not found)");
        };
        qCritical(logRig()).noquote() << "No rig files were found. Locations searched:"
                                      << describe(systemRigDir) << "and" << describe(userRigDir);
    }
}
