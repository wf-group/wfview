#include "radiotransportframe.h"

#include <QtEndian>
#include <cstring>

namespace {

constexpr char frameMagic[4] = {'W', 'F', 'R', 'T'};
constexpr int maxHeaderSize = 255;
constexpr int maxFramePayload = 0xffff;

RadioTransportChannel channelFromByte(quint8 value)
{
    switch (RadioTransportChannel(value)) {
    case RadioTransportChannel::Control:
    case RadioTransportChannel::Civ:
    case RadioTransportChannel::Cat:
    case RadioTransportChannel::AudioRx:
    case RadioTransportChannel::AudioTx:
    case RadioTransportChannel::Scope:
    case RadioTransportChannel::Discovery:
    case RadioTransportChannel::Unknown:
    case RadioTransportChannel::Session:
        return RadioTransportChannel(value);
    }

    return RadioTransportChannel::Unknown;
}

}

bool radioTransportFrame::isKnownExtension(quint8 type)
{
    Q_UNUSED(type)
    return false;
}

QByteArray radioTransportFrame::encode(const Frame &frame)
{
    // Extensions that would not fit the one-byte header length are left out;
    // a payload too large for one frame gives an empty result (use Encoder).
    if (frame.payload.size() > maxFramePayload) {
        return QByteArray();
    }

    QByteArray extensions;
    for (const Extension &extension : frame.extensions) {
        if (extension.value.size() > 0xff ||
            fixedHeaderSize + extensions.size() + 2 + extension.value.size() > maxHeaderSize) {
            Q_ASSERT_X(false, "radioTransportFrame::encode", "header extension does not fit");
            continue;
        }
        extensions.append(char(extension.type));
        extensions.append(char(extension.value.size()));
        extensions.append(extension.value);
    }

    const int headerSize = fixedHeaderSize + extensions.size();
    QByteArray out;
    out.resize(headerSize + frame.payload.size());

    char *data = out.data();
    memcpy(data, frameMagic, sizeof(frameMagic));
    data[4] = char(version);
    data[5] = char(headerSize);
    data[6] = char(frame.flags);
    data[7] = char(quint8(frame.channel));
    qToBigEndian<quint16>(frame.sequence, data + 8);
    qToBigEndian<quint16>(quint16(frame.payload.size()), data + 10);
    if (!extensions.isEmpty()) {
        memcpy(data + fixedHeaderSize, extensions.constData(), size_t(extensions.size()));
    }
    if (!frame.payload.isEmpty()) {
        memcpy(data + headerSize, frame.payload.constData(), size_t(frame.payload.size()));
    }

    return out;
}

radioTransportFrame::DecodeResult radioTransportFrame::decode(const QByteArray &data, Frame *frame, int *bytesUsed)
{
    if (bytesUsed != nullptr) {
        *bytesUsed = 0;
    }

    const int magicBytes = qMin(data.size(), int(sizeof(frameMagic)));
    if (memcmp(data.constData(), frameMagic, size_t(magicBytes)) != 0) {
        return DecodeInvalid;
    }
    if (data.size() < 5) {
        return DecodeIncomplete;
    }
    const quint8 frameVersion = quint8(data[4]);
    if (frameVersion != version) {
        if (frame != nullptr) {
            frame->version = frameVersion;
        }
        return DecodeUnsupportedVersion;
    }
    if (data.size() < fixedHeaderSize) {
        return DecodeIncomplete;
    }

    const int headerSize = quint8(data[5]);
    if (headerSize < fixedHeaderSize) {
        return DecodeInvalid;
    }
    if (data.size() < headerSize) {
        return DecodeIncomplete;
    }

    QList<Extension> extensions;
    bool unknownRequired = false;
    for (int pos = fixedHeaderSize; pos < headerSize;) {
        if (pos + 2 > headerSize) {
            return DecodeInvalid;
        }
        Extension extension;
        extension.type = quint8(data[pos]);
        const int length = quint8(data[pos + 1]);
        if (pos + 2 + length > headerSize) {
            return DecodeInvalid;
        }
        extension.value = data.mid(pos + 2, length);
        if ((extension.type & MustUnderstand) && !isKnownExtension(extension.type)) {
            unknownRequired = true;
        }
        extensions.append(extension);
        pos += 2 + length;
    }

    const int payloadSize = qFromBigEndian<quint16>(data.constData() + 10);
    const int totalSize = headerSize + payloadSize;
    if (data.size() < totalSize) {
        return DecodeIncomplete;
    }

    if (frame != nullptr) {
        frame->version = frameVersion;
        frame->channelByte = quint8(data[7]);
        frame->channel = channelFromByte(frame->channelByte);
        frame->flags = quint8(data[6]);
        frame->sequence = qFromBigEndian<quint16>(data.constData() + 8);
        frame->extensions = extensions;
        frame->payload = data.mid(headerSize, payloadSize);
    }
    if (bytesUsed != nullptr) {
        *bytesUsed = totalSize;
    }

    return unknownRequired ? DecodeUnknownExtension : DecodeOk;
}

// ---------------------------------------------------------------------------

radioTransportFrame::Encoder::Encoder(int maxFragment) :
    maxFragment(qBound(1, maxFragment, maxFramePayload))
{
}

QList<QByteArray> radioTransportFrame::Encoder::encodeMessage(RadioTransportChannel channel,
                                                               const QByteArray &payload,
                                                               const QList<Extension> &extensions)
{
    QList<QByteArray> frames;
    quint16 &sequence = nextSequence[quint8(channel)];
    int offset = 0;
    do {
        const int size = qMin(maxFragment, int(payload.size()) - offset);
        Frame frame;
        frame.channel = channel;
        frame.sequence = sequence++;
        if (offset == 0) {
            frame.extensions = extensions;
        } else {
            frame.flags |= FlagContinuation;
        }
        if (offset + size < payload.size()) {
            frame.flags |= FlagMore;
        }
        frame.payload = payload.mid(offset, size);
        frames.append(encode(frame));
        offset += size;
    } while (offset < payload.size());
    return frames;
}

void radioTransportFrame::Encoder::reset()
{
    nextSequence.clear();
}

// ---------------------------------------------------------------------------

radioTransportFrame::Reassembler::Reassembler(int maxMessage) :
    maxMessage(qMax(1, maxMessage))
{
}

void radioTransportFrame::Reassembler::reset()
{
    partials.clear();
    expectedSequence.clear();
    lastResult = DecodeOk;
    lastFrameVersion = version;
}

void radioTransportFrame::Reassembler::drop(Partial *partial, bool more)
{
    dropped++;
    partial->active = false;
    partial->extensions.clear();
    partial->payload.clear();
    partial->discarding = more;
}

radioTransportFrame::Reassembler::Result radioTransportFrame::Reassembler::push(const QByteArray &data,
                                                                                 Message *message)
{
    Frame frame;
    lastResult = decode(data, &frame);
    lastFrameVersion = frame.version;
    if (lastResult != DecodeOk && lastResult != DecodeUnknownExtension) {
        return Invalid;
    }

    const quint8 channel = frame.channelByte;
    Partial &partial = partials[channel];
    const bool more = frame.flags & FlagMore;
    const bool continuation = frame.flags & FlagContinuation;

    // A missing frame breaks the message it belonged to.
    auto expected = expectedSequence.find(channel);
    if (expected != expectedSequence.end() && expected.value() != frame.sequence && partial.active) {
        drop(&partial, true);   // skip its remaining fragments without counting it again
    }
    expectedSequence[channel] = quint16(frame.sequence + 1);

    if (continuation) {
        if (!partial.active || lastResult == DecodeUnknownExtension) {
            // The rest of a message that is already lost or discarded.
            if (partial.active || !partial.discarding) {
                drop(&partial, more);
            } else {
                partial.discarding = more;
            }
            return Dropped;
        }
        if (partial.payload.size() + frame.payload.size() > maxMessage) {
            drop(&partial, more);
            return Dropped;
        }
        partial.payload.append(frame.payload);
        if (more) {
            return Pending;
        }
    } else {
        if (partial.active) {
            drop(&partial, false);   // never finished
        }
        partial.discarding = false;
        if (lastResult == DecodeUnknownExtension) {
            drop(&partial, more);
            return Dropped;
        }
        if (frame.payload.size() > maxMessage) {
            drop(&partial, more);
            return Dropped;
        }
        partial.extensions = frame.extensions;
        partial.payload = frame.payload;
        if (more) {
            partial.active = true;
            return Pending;
        }
    }

    if (message != nullptr) {
        message->channel = frame.channel;
        message->channelByte = channel;
        message->extensions = partial.extensions;
        message->payload = partial.payload;
    }
    partial.active = false;
    partial.extensions.clear();
    partial.payload.clear();
    return Complete;
}
