#ifndef AUDIOHANDLERRADIOSTREAM_H
#define AUDIOHANDLERRADIOSTREAM_H

// Audio handlers whose "device" is a network radio's audio stream, for
// wfserver serving a radio it reaches over the radio's own network interface.
//
// A serial radio's audio is a USB sound device, and the servers (native
// Icom/Kenwood/Yaesu clients, wfshare) each open it with an audio handler that
// converts between the device and the format their client asked for. A
// network radio has no device: its rig commander receives the audio as
// packets and sends transmit audio as packets. These handlers stand in for the
// device (audioType radioStreamAudio), so every server path works the same
// way for both kinds of radio.
//
// radioAudioStream carries the packets between the rig commander and the
// handlers, per radio GUID: wfserver publishes what the radio sends and
// passes on what the handlers want transmitted.

#include "audiohandlerbase.h"

#include <QHash>
#include <QMutex>

class radioAudioStream : public QObject
{
    Q_OBJECT

public:
    static radioAudioStream *instance();

    // A stream's format: a PCM or uLaw codec byte (see lancodecs.h) and rate.
    struct Format {
        quint8 codec = 0;
        quint32 sampleRate = 0;
    };
    void setFormats(const quint8 *guid, const Format &receive, const Format &transmit);
    Format receiveFormat(const quint8 *guid) const;
    Format transmitFormat(const quint8 *guid) const;

    static QByteArray key(const quint8 *guid) { return QByteArray(reinterpret_cast<const char *>(guid), GUIDLEN); }

    // From the rig commander: audio the radio sent.
    void publishReceived(const quint8 *guid, const audioPacket &packet) { emit received(key(guid), packet); }
    // From an output handler: audio for the radio to transmit.
    void publishTransmit(const quint8 *guid, const audioPacket &packet) { emit transmit(key(guid), packet); }

signals:
    void received(QByteArray guid, audioPacket packet);
    void transmit(QByteArray guid, audioPacket packet);

private:
    explicit radioAudioStream(QObject *parent = nullptr) : QObject(parent) {}
    mutable QMutex mutex;
    QHash<QByteArray, Format> receiveFormats;
    QHash<QByteArray, Format> transmitFormats;
};

// The radio's receive audio, as an input device.
class audioHandlerRadioStreamInput : public audioHandlerBase
{
    Q_OBJECT

public:
    explicit audioHandlerRadioStreamInput(QObject *parent = nullptr) : audioHandlerBase(parent) {}
    ~audioHandlerRadioStreamInput() override { dispose(); }
    QString role() const override { return QStringLiteral("Input"); }

protected:
    bool needsDevice() const override { return false; }
    bool openDevice() noexcept override;
    void closeDevice() noexcept override;
    QAudioFormat getNativeFormat() override;
    bool isFormatSupported(QAudioFormat f) override;

private slots:
    void radioAudio(QByteArray guid, audioPacket packet);
    void onConverted(audioPacket packet);

private:
    QMetaObject::Connection streamConnection;
};

// The radio's transmit audio, as an output device.
class audioHandlerRadioStreamOutput : public audioHandlerBase
{
    Q_OBJECT

public:
    explicit audioHandlerRadioStreamOutput(QObject *parent = nullptr) : audioHandlerBase(parent) {}
    ~audioHandlerRadioStreamOutput() override { dispose(); }
    QString role() const override { return QStringLiteral("Output"); }

public slots:
    void incomingAudio(audioPacket packet);

protected:
    bool needsDevice() const override { return false; }
    bool openDevice() noexcept override;
    void closeDevice() noexcept override;
    QAudioFormat getNativeFormat() override;
    bool isFormatSupported(QAudioFormat f) override;

private slots:
    void onConverted(audioPacket packet);

private:
    bool open = false;
};

#endif // AUDIOHANDLERRADIOSTREAM_H
