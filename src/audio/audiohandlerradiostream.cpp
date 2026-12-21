#include "audiohandlerradiostream.h"

#include <QMutexLocker>

namespace {

// The stream is passed through the standard converter as LPCM, so only 16-bit
// PCM streams are accepted (wfserver opens network radios with 0x04).
bool isPcm16Codec(quint8 codec)
{
    return codec == 0x04 || codec == 0x10;
}

bool sameFormat(const QAudioFormat &a, const QAudioFormat &b)
{
    return a.sampleRate() == b.sampleRate() && a.channelCount() == b.channelCount()
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
           && a.sampleFormat() == b.sampleFormat();
#else
           && a.sampleSize() == b.sampleSize() && a.sampleType() == b.sampleType();
#endif
}

QAudioFormat streamFormat(const quint8 *guid)
{
    const radioAudioStream::Format f = radioAudioStream::instance()->format(guid);
    if (!isPcm16Codec(f.codec) || f.sampleRate == 0) {
        return QAudioFormat();
    }
    return toQAudioFormat(f.codec, f.sampleRate);
}

}

radioAudioStream *radioAudioStream::instance()
{
    static radioAudioStream *stream = new radioAudioStream();
    return stream;
}

void radioAudioStream::setFormat(const quint8 *guid, quint8 codec, quint32 sampleRate)
{
    QMutexLocker locker(&mutex);
    formats.insert(key(guid), Format{codec, sampleRate});
}

radioAudioStream::Format radioAudioStream::format(const quint8 *guid) const
{
    QMutexLocker locker(&mutex);
    return formats.value(key(guid));
}

// ---- Input: the radio's receive audio ---------------------------------------

QAudioFormat audioHandlerRadioStreamInput::getNativeFormat()
{
    return streamFormat(setupData.guid);
}

bool audioHandlerRadioStreamInput::isFormatSupported(QAudioFormat f)
{
    return sameFormat(f, streamFormat(setupData.guid));
}

bool audioHandlerRadioStreamInput::openDevice() noexcept
{
    if (nativeFormat.sampleRate() <= 0) {
        lastError = QStringLiteral("the network radio's audio stream is not 16-bit PCM");
        return false;
    }

    emit setupConverter(nativeFormat, codecType::LPCM,
                        radioFormat, codec,
                        7, setupData.resampleQuality);
    connect(this, &audioHandlerBase::sendToConverter, converter, &audioConverter::convert);
    connect(converter, SIGNAL(converted(audioPacket)), this, SLOT(onConverted(audioPacket)));

    streamConnection = connect(radioAudioStream::instance(), &radioAudioStream::received,
                               this, &audioHandlerRadioStreamInput::radioAudio);
    qDebug(logAudio()) << "Receive audio from the network radio's stream:" << nativeFormat.sampleRate()
                       << "Hz," << nativeFormat.channelCount() << "channel(s)";
    return true;
}

void audioHandlerRadioStreamInput::closeDevice() noexcept
{
    disconnect(streamConnection);
    tempBuf.data.clear();
}

void audioHandlerRadioStreamInput::radioAudio(QByteArray guid, audioPacket packet)
{
    if (guid != radioAudioStream::key(setupData.guid) || packet.data.isEmpty()) {
        return;
    }

    // Like a sound card input: pass on whole blocks (a codec such as Opus
    // needs 20 ms frames), whatever size the radio's packets are.
    tempBuf.data.append(packet.data);
    const int bytesPerBlock = nativeFormat.bytesForDuration(qint64(setupData.blockSize) * 1000);
    if (bytesPerBlock <= 0) {
        return;
    }
    while (tempBuf.data.size() >= bytesPerBlock) {
        audioPacket block;
        block.time = QTime::currentTime();
        block.sent = 0;
        block.volume = volume;
        memcpy(&block.guid, setupData.guid, GUIDLEN);
        block.data = tempBuf.data.left(bytesPerBlock);
        tempBuf.data.remove(0, bytesPerBlock);
        emit sendToConverter(block);
    }
}

void audioHandlerRadioStreamInput::onConverted(audioPacket packet)
{
    if (packet.data.isEmpty()) {
        return;
    }
    emit haveAudioData(packet);
    amplitude.store(packet.amplitudePeak, std::memory_order_relaxed);
    emit haveLevels(amplitudePeak(), packet.amplitudeRMS, setupData.latency,
                    static_cast<quint16>(latencyMs()), isUnderrun.load(), isOverrun.load());
}

// ---- Output: audio for the radio to transmit --------------------------------

QAudioFormat audioHandlerRadioStreamOutput::getNativeFormat()
{
    return streamFormat(setupData.guid);
}

bool audioHandlerRadioStreamOutput::isFormatSupported(QAudioFormat f)
{
    return sameFormat(f, streamFormat(setupData.guid));
}

bool audioHandlerRadioStreamOutput::openDevice() noexcept
{
    if (nativeFormat.sampleRate() <= 0) {
        lastError = QStringLiteral("the network radio's audio stream is not 16-bit PCM");
        return false;
    }

    emit setupConverter(radioFormat, codec,
                        nativeFormat, codecType::LPCM,
                        7, setupData.resampleQuality);
    connect(this, &audioHandlerBase::sendToConverter, converter, &audioConverter::convert);
    connect(converter, SIGNAL(converted(audioPacket)), this, SLOT(onConverted(audioPacket)));
    open = true;
    qDebug(logAudio()) << "Transmit audio to the network radio's stream:" << nativeFormat.sampleRate()
                       << "Hz," << nativeFormat.channelCount() << "channel(s)";
    return true;
}

void audioHandlerRadioStreamOutput::closeDevice() noexcept
{
    open = false;
}

void audioHandlerRadioStreamOutput::incomingAudio(audioPacket packet)
{
    if (!open) {
        return;
    }
    emit sendToConverter(packet);
}

void audioHandlerRadioStreamOutput::onConverted(audioPacket packet)
{
    if (!open || packet.data.isEmpty()) {
        return;
    }
    const radioAudioStream::Format f = radioAudioStream::instance()->format(setupData.guid);
    packet.codec = f.codec;
    packet.sampleRate = f.sampleRate;
    packet.channels = quint8(nativeFormat.channelCount());
    memcpy(&packet.guid, setupData.guid, GUIDLEN);
    radioAudioStream::instance()->publishTransmit(setupData.guid, packet);

    amplitude.store(packet.amplitudePeak, std::memory_order_relaxed);
    emit haveLevels(amplitudePeak(), packet.amplitudeRMS, setupData.latency,
                    static_cast<quint16>(latencyMs()), isUnderrun.load(), isOverrun.load());
}
