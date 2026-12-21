#ifndef WFSHARECLIENT_H
#define WFSHARECLIENT_H

#include <QIODevice>
#include <QObject>
#include <QPointer>
#include <QThread>
#include <QVariantMap>
#include <functional>

#include "audioconverter.h"
#include "iaxclientsession.h"
#include "icomudpbase.h"
#include "radiotransport.h"

class IaxRadioTransport;
class audioHandlerBase;

// The client end of a wfshare call, shared by the rig commanders: the IAX
// call, the radio's data in both directions on one channel (CI-V for Icom,
// CAT for Kenwood and Yaesu, plus scope), the receive audio output, transmit
// audio, and the call's statistics and status line. It knows nothing of the
// radio's own protocol. It lives in the commander's thread.
//
// rigCommander::createWfShareClient() makes one and connects what every
// commander has in common; the commander connects rigDataReceived and
// callConnected itself, then calls connectToStation().
class WfShareClient : public QObject
{
    Q_OBJECT

public:
    struct Settings {
        QString host;
        quint16 port = 0;
        QString username;
        QString password;
        QString calledNumber;   // empty in direct mode
        QString audioFormats;   // iax::parseVoiceFormatList() text; empty = all
        QString manufacturer;   // the make this commander drives: "Icom", "Kenwood", "Yaesu"
    };

    // rxSetup: the local output device for receive audio.
    WfShareClient(RadioTransportChannel rigChannel, const audioSetup &rxSetup, QObject *parent = nullptr);
    ~WfShareClient() override;

    void connectToStation(const Settings &settings);
    void close();
    bool isConnected() const;

    // Receive audio is played and passed on only while this returns true;
    // the commanders hold it back until they know the radio.
    void setRxAudioGate(std::function<bool()> gate) { rxAudioGate = std::move(gate); }

    // The radio's data, on the channel given at construction.
    void sendRigData(const QByteArray &data);
    // Microphone audio, already encoded in the call's format.
    void sendTxAudio(const audioPacket &packet);
    void setLocalVolume(quint8 level);
    // Which channel of a 2-channel station radio to hear. Sent to the
    // station once its hello arrives and again whenever it changes.
    void setRxMix(stereoToMonoMode mode);

signals:
    void callConnected();
    // How the station reaches its radio, from its hello. Not sent by a
    // station that does not say; the client then keeps treating it as serial.
    void stationRadioLink(connectionType_t type);
    void rigDataReceived(RadioTransportChannel channel, QByteArray data);
    void errorOccurred(QString message);
    void statusUpdate(networkStatus status);
    void callStats(QVariantMap stats);
    // The call's audio format, for the microphone (MainController).
    void audioFormatChanged(quint8 codec, quint32 sampleRate);
    // Each receive audio packet, as played; for TCI and other listeners.
    void rxAudio(audioPacket packet);

private:
    void handleVoiceFormat(quint64 format);
    void handleVoice(const QByteArray &payload, quint64 format);
    void startRxAudio();
    void stopRxAudio();
    void updateStatus();

    RadioTransportChannel rigChannel;
    IaxRadioTransport *transport = nullptr;
    audioHandlerBase *rxAudioHandler = nullptr;
    QThread *rxAudioThread = nullptr;
    audioSetup rxSetup;
    std::function<bool()> rxAudioGate;
    quint64 voiceFormat = 0;
    stereoToMonoMode rxMix = stereoToMonoMode::Sum;
    void sendRxMix();
    quint32 rxSeq = 0;
    quint32 audioRxFrames = 0;
    quint32 audioTxFrames = 0;
    IaxStats stats;
    networkStatus status;
};

// The radio's CAT stream of a wfshare call, as a QIODevice. Kenwood and
// Yaesu commanders talk to their radio through a QIODevice (a serial port or
// a TCP socket), so with this as their port their command code is unchanged.
// Writes go to the call; data from the station is read with readAll() after
// readyRead().
class WfShareRigPort : public QIODevice
{
    Q_OBJECT

public:
    explicit WfShareRigPort(WfShareClient *client, QObject *parent = nullptr);

    bool isSequential() const override { return true; }
    qint64 bytesAvailable() const override { return received.size() + QIODevice::bytesAvailable(); }

public slots:
    void receive(RadioTransportChannel channel, const QByteArray &data);

protected:
    qint64 readData(char *data, qint64 maxSize) override;
    qint64 writeData(const char *data, qint64 size) override;

private:
    QPointer<WfShareClient> client;
    QByteArray received;
};

#endif // WFSHARECLIENT_H
