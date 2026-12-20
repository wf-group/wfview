#ifndef RADIOTRANSPORTFRAME_H
#define RADIOTRANSPORTFRAME_H

#include <QByteArray>
#include <QHash>
#include <QList>

#include "radiotransport.h"

// The wfview transport frame, version 2. Carries rig data (CI-V, CAT, scope)
// and session messages between wfview and a wfshare station.
//
//   0  "WFRT"           magic
//   4  version          2; another value is a different, incompatible format
//   5  header length    bytes before the payload: 12 plus header extensions
//   6  flags            see Flags; unknown bits are ignored
//   7  channel          RadioTransportChannel; unknown channels are ignored
//   8  sequence         u16, big-endian, counts frames on this channel
//  10  payload length   u16, big-endian, bytes in this frame
//  12  extensions       type (u8), length (u8), value; until header length
//      payload
//
// Forward compatibility: new fields go in header extensions, so the version
// changes only if the fixed part does. A receiver skips an extension type it
// does not know, unless the type has MustUnderstand set, in which case it
// drops the frame. Messages larger than one frame are split into fragments.
namespace radioTransportFrame {

constexpr quint8 version = 2;
constexpr int fixedHeaderSize = 12;
// Largest payload in one frame by default: keeps the base64 IAX text frame's
// UDP datagram under ~1270 bytes, below common path MTUs.
constexpr int defaultMaxFragment = 900;
// Largest message a reassembler accepts by default.
constexpr int defaultMaxMessage = 256 * 1024;

enum Flags : quint8 {
    FlagMore = 0x01,          // more fragments of this message follow
    FlagContinuation = 0x02   // this frame continues an earlier fragment
};

// Header extension types with this bit set may not be skipped.
constexpr quint8 MustUnderstand = 0x80;

struct Extension {
    quint8 type = 0;
    QByteArray value;
    bool operator==(const Extension &other) const { return type == other.type && value == other.value; }
};

enum DecodeResult {
    DecodeOk,
    DecodeIncomplete,
    DecodeInvalid,
    DecodeUnsupportedVersion,   // the magic matched; see Frame::version
    DecodeUnknownExtension      // a MustUnderstand extension we do not know
};

struct Frame {
    RadioTransportChannel channel = RadioTransportChannel::Unknown;
    quint8 channelByte = quint8(RadioTransportChannel::Unknown); // as received
    quint8 version = radioTransportFrame::version;
    quint8 flags = 0;
    quint16 sequence = 0;
    QList<Extension> extensions;
    QByteArray payload;
};

// encode() uses frame.channel; frame.version and channelByte are ignored.
QByteArray encode(const Frame &frame);
// For DecodeUnsupportedVersion, frame->version is still filled in.
DecodeResult decode(const QByteArray &data, Frame *frame, int *bytesUsed = nullptr);

// Extension types this build understands (none yet). decode() refuses
// frames with any other MustUnderstand extension.
bool isKnownExtension(quint8 type);

// Splits messages into frames and numbers them per channel.
class Encoder
{
public:
    explicit Encoder(int maxFragment = defaultMaxFragment);
    // Frames for one message; extensions go on the first frame only.
    QList<QByteArray> encodeMessage(RadioTransportChannel channel, const QByteArray &payload,
                                    const QList<Extension> &extensions = {});
    void reset();

private:
    int maxFragment;
    QHash<quint8, quint16> nextSequence;
};

// Joins fragments back into messages.
class Reassembler
{
public:
    enum Result {
        Complete,   // *message holds a whole message
        Pending,    // a fragment was stored; more are expected
        Dropped,    // part of a broken or oversized message, discarded
        Invalid     // not a frame we can read; see lastDecodeResult()
    };
    struct Message {
        RadioTransportChannel channel = RadioTransportChannel::Unknown;
        quint8 channelByte = quint8(RadioTransportChannel::Unknown);
        QList<Extension> extensions;
        QByteArray payload;
    };

    explicit Reassembler(int maxMessage = defaultMaxMessage);
    Result push(const QByteArray &data, Message *message);
    void reset();

    DecodeResult lastDecodeResult() const { return lastResult; }
    quint8 lastVersion() const { return lastFrameVersion; }
    quint32 droppedMessages() const { return dropped; }

private:
    struct Partial {
        bool active = false;
        bool discarding = false;   // skipping the rest of a broken message
        QList<Extension> extensions;
        QByteArray payload;
    };

    void drop(Partial *partial, bool more);

    int maxMessage;
    QHash<quint8, Partial> partials;
    QHash<quint8, quint16> expectedSequence;
    DecodeResult lastResult = DecodeOk;
    quint8 lastFrameVersion = version;
    quint32 dropped = 0;
};

}

#endif // RADIOTRANSPORTFRAME_H
