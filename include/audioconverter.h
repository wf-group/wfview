#ifndef AUDIOCONVERTER_H
#define AUDIOCONVERTER_H

#include <QObject>
#include <atomic>
#include <QByteArray>
#include <QTime>
#include <QElapsedTimer>
#include <QMap>
#include <QDebug>
#include <QAudioFormat>

#if (QT_VERSION < QT_VERSION_CHECK(6,0,0))
#include <QAudioDeviceInfo>
#include <QAudioInput>
#include <QAudioOutput>
#else
#include <QMediaDevices>
#include <QAudioDevice>
#include <QAudioSource>
#include <QAudioSink>
#endif

/* Opus and Eigen */
#ifndef Q_OS_LINUX
#include "opus.h"
#include <Eigen/Eigen>
#include <Eigen/Dense>
#else
#include "opus/opus.h"
#include <eigen3/Eigen/Eigen>
#include <eigen3/Eigen/Dense>
#endif

#include "wfviewtypes.h"

#include "resampler/speex_resampler.h"

#include "packettypes.h"

#include <functional>

using MapFUn   = Eigen::Map<Eigen::VectorXf,   Eigen::Unaligned>;
using MapI16Un = Eigen::Map<Eigen::Matrix<qint16, Eigen::Dynamic, 1>, Eigen::Unaligned>;
using MapI32Un = Eigen::Map<Eigen::Matrix<qint32, Eigen::Dynamic, 1>, Eigen::Unaligned>;
using MapU8Un  = Eigen::Map<Eigen::Matrix<quint8, Eigen::Dynamic, 1>, Eigen::Unaligned>;

struct audioPacket {
    quint32 seq;
    QTime time;
    quint16 sent;
    QByteArray data;
    quint8 guid[GUIDLEN];
    float amplitudePeak = 0.0f;
    float amplitudeRMS = 0.0f;
    qreal volume = 1.0;
    quint32 sampleRate = 0;
    quint8 channels = 0;
    quint8 codec = 0;
};

// Forward declarations
class TxAudioProcessor;   // defined in txaudioprocessor.h
class RxAudioProcessor;   // defined in rxaudioprocessor.h

// Which configured device an audioSetup describes, so failures can be
// reported to the user with a meaningful description.
enum class audioDeviceRole : quint8 {
    Unknown = 0,
    LocalOutput,     // computer speakers/headphones (RX audio)
    LocalInput,      // computer microphone (TX audio)
    RadioUsbInput,   // radio's USB audio codec, receive audio from the radio
    RadioUsbOutput   // radio's USB audio codec, transmit audio to the radio
};

// How audioConverter turns a 2-channel input into mono.
//   Left: keep the left channel and drop the right. wfview's long-standing
//         behaviour, and the default everywhere.
//   Sum:  average both channels ((L + R) / 2, so two full-scale channels
//         cannot clip). Used for wfshare station audio, which is mono end to
//         end (Asterisk media is mono), so an Icom dual-watch radio's main
//         (left) and sub (right) receivers are both heard, unless the
//         client picks one (the wfshare "audioMix" session message).
//   Right: keep the right channel (an Icom dual-watch radio's sub receiver).
enum class stereoToMonoMode : quint8 {
    Left,
    Sum,
    Right
};

inline QString stereoToMonoName(stereoToMonoMode mode)
{
    switch (mode) {
    case stereoToMonoMode::Sum:
        return QStringLiteral("sum");
    case stereoToMonoMode::Right:
        return QStringLiteral("right");
    case stereoToMonoMode::Left:
        break;
    }
    return QStringLiteral("left");
}

struct audioSetup {
    audioType type;
    QString name;
    // Device name as saved in settings, before it was matched against the
    // available devices. name is cleared when no match is found; this is not.
    QString configuredName;
    audioDeviceRole role = audioDeviceRole::Unknown;
    quint16 latency;
    quint8 codec;
    bool ulaw = false;
    bool isinput;
    quint32 sampleRate;
#if (QT_VERSION < QT_VERSION_CHECK(6,0,0))
    QAudioDeviceInfo port;
#else
    QAudioDevice port;
#endif
    int portInt;
    quint8 resampleQuality;
    quint8 localAFgain;
    quint16 blockSize = 20; // Each 'block' of audio is 20ms long by default.
    // False when a network radio's receive audio is only passed on (for example
    // by wfserver re-serving a LAN radio) and must not be played on this machine.
    bool playLocally = true;
    // Only used when the device has two channels and the codec has one.
    stereoToMonoMode stereoToMono = stereoToMonoMode::Left;
    quint8 guid[GUIDLEN];
    void* tci = Q_NULLPTR;
    // Optional TX processing engine; non-null only for TX input handlers.
    TxAudioProcessor* txProc = nullptr;
    // Optional RX processing engine; non-null only for RX output handlers.
    RxAudioProcessor* rxProc = nullptr;
};

// True when the setup refers to a device that was found on this system.
// name alone is not enough: it keeps the configured name when the device
// is missing, so the settings UI can show what was configured.
inline bool audioSetupHasDevice(const audioSetup& setup)
{
    if (setup.type == qtAudio)
        return !setup.port.isNull();
    return setup.portInt >= 0;
}

Q_DECLARE_METATYPE(audioPacket)
Q_DECLARE_METATYPE(audioSetup)

class audioConverter : public QObject
{
    Q_OBJECT

public:
    explicit audioConverter(QObject* parent = nullptr);;
    ~audioConverter();

public slots:
    bool init(QAudioFormat inFormat, codecType inCodec, QAudioFormat outFormat, codecType outCodec, quint8 opusComplexity, quint8 resampleQuality);
    bool convert(audioPacket audio);
    // Install (or clear) a synchronous audio processing hook.
    // The hook is called after resampling and before encoding, in the converter thread.
    // Used for TX processing (mic→codec path, post-resample at codec rate).
    void setProcessingHook(std::function<Eigen::VectorXf(Eigen::VectorXf)> hook);

    // Install (or clear) a pre-resample processing hook.
    // Called BEFORE channel conversion and resampling, at the codec's native rate.
    // Used for RX processing (codec→device path, pre-resample at codec rate).
    void setPreResampleHook(std::function<Eigen::VectorXf(Eigen::VectorXf)> hook);
    // How 2 channels become mono. Safe to call from any thread while running.
    void setStereoToMono(stereoToMonoMode mode) { stereoToMono.store(mode, std::memory_order_relaxed); }

signals:
    void converted(audioPacket audio);
    void floatAudio(Eigen::VectorXf audio);

protected:
    QAudioFormat inFormat;
    QAudioFormat outFormat;
    OpusEncoder* opusEncoder = Q_NULLPTR;
    OpusDecoder* opusDecoder = Q_NULLPTR;
    SpeexResamplerState* resampler = Q_NULLPTR;
    quint8 opusComplexity;
    quint8 resampleQuality = 4;
    std::atomic<stereoToMonoMode> stereoToMono{stereoToMonoMode::Left};
    double resampleRatio=1.0; // Default resample ratio is 1:1
    quint32 lastAudioSequence;
    codecType       inCodec;
    codecType       outCodec;
    void * adpcmContext = Q_NULLPTR;
    QElapsedTimer adpcmErrorLog;
    QByteArray scratchIn;
    QByteArray scratchOut;
    Eigen::VectorXf scratchF;

    // TX processing hook — called after resample (post-resample, at codec rate for TX)
    std::function<Eigen::VectorXf(Eigen::VectorXf)> processingHook;
    // RX processing hook — called before channel conversion and resample (at codec rate)
    std::function<Eigen::VectorXf(Eigen::VectorXf)> preResampleHook;
};


// Various audio handling functions declared inline

typedef Eigen::Matrix<quint8, Eigen::Dynamic, 1> VectorXuint8;
typedef Eigen::Matrix<qint8, Eigen::Dynamic, 1> VectorXint8;
typedef Eigen::Matrix<qint16, Eigen::Dynamic, 1> VectorXint16;
typedef Eigen::Matrix<qint32, Eigen::Dynamic, 1> VectorXint32;

// Register VectorXf for queued cross-thread signal delivery
Q_DECLARE_METATYPE(Eigen::VectorXf)

static inline QAudioFormat toQAudioFormat(quint8 codec, quint32 sampleRate)
{
    QAudioFormat format;

	/*
	0x01 uLaw 1ch 8bit
	0x02 PCM 1ch 8bit
	0x04 PCM 1ch 16bit
	0x08 PCM 2ch 8bit
	0x10 PCM 2ch 16bit
	0x20 uLaw 2ch 8bit
	0x40 Opus 1ch
    0x41 Opus 2ch
    0x80 ADPCM
	*/
#if (QT_VERSION < QT_VERSION_CHECK(6,0,0))
    format.setByteOrder(QAudioFormat::LittleEndian);
    format.setCodec("audio/pcm");
#endif

    format.setSampleRate(sampleRate);

    if (codec == 0x01 || codec == 0x20) {
        /* Set sample to be what is expected by the encoder and the output of the decoder */
#if (QT_VERSION < QT_VERSION_CHECK(6,0,0))
        format.setSampleSize(32);
        format.setSampleType(QAudioFormat::Float);
        format.setCodec("audio/PCMU");
#else
        format.setSampleFormat(QAudioFormat::Float);
#endif
    }

    if (codec == 0x02 || codec == 0x08) {
#if (QT_VERSION < QT_VERSION_CHECK(6,0,0))
        format.setSampleSize(8);
        format.setSampleType(QAudioFormat::UnSignedInt);
#else
        format.setSampleFormat(QAudioFormat::UInt8);
#endif
    }
    if (codec == 0x08 || codec == 0x10 || codec == 0x20 || codec == 0x80) {
        format.setChannelCount(2);
    } else {
        format.setChannelCount(1);
    }

    if (codec == 0x04 || codec == 0x10) {
#if (QT_VERSION < QT_VERSION_CHECK(6,0,0))
        format.setSampleSize(16);
        format.setSampleType(QAudioFormat::SignedInt);
#else
        format.setSampleFormat(QAudioFormat::Int16);
#endif
	}

    if (codec == 0x40 || codec == 0x41) {
#if (QT_VERSION < QT_VERSION_CHECK(6,0,0))
        format.setSampleSize(32);
        format.setSampleType(QAudioFormat::Float);
        format.setCodec("audio/opus");
#else
        format.setSampleFormat(QAudioFormat::Float);
#endif
	}

    if (codec == 0x80) {
        /* Set sample to be what is expected by the encoder and the output of the decoder */
#if (QT_VERSION < QT_VERSION_CHECK(6,0,0))
        format.setSampleSize(16);
        format.setSampleType(QAudioFormat::SignedInt);
        format.setCodec("audio/ADPCM");
#else
        format.setSampleFormat(QAudioFormat::Int16);
#endif
        format.setChannelCount(1);
    }

	return format;
}

#endif
