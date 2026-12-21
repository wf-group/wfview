#include "radiotransportframe.h"
#include "wfshareprotocol.h"

#include <QCborArray>
#include <QtTest>

using namespace radioTransportFrame;

class RadioTransportFrameTest : public QObject
{
    Q_OBJECT

private slots:
    void encodesTheDocumentedLayout();
    void roundTripsWithExtensions();
    void reportsIncompleteHeader();
    void reportsIncompletePayload();
    void rejectsInvalidMagic();
    void reportsUnsupportedVersion();
    void skipsUnknownExtensions();
    void refusesUnknownRequiredExtensions();
    void keepsUnknownChannelByte();
    void fragmentsAndReassemblesLargeMessages();
    void numbersFramesPerChannel();
    void dropsMessageWithMissingFragment();
    void dropsOrphanContinuations();
    void dropsOversizedMessages();
    void reassemblesInterleavedChannels();

    void helloRoundTrips();
    void sessionMessagesIgnoreUnknownFields();
    void sessionMessagesNeedAType();
    void audioMixRoundTrips();
};

void RadioTransportFrameTest::encodesTheDocumentedLayout()
{
    Frame frame;
    frame.channel = RadioTransportChannel::Civ;
    frame.flags = FlagMore;
    frame.sequence = 0x0102;
    frame.extensions = {{0x05, QByteArrayLiteral("ab")}};
    frame.payload = QByteArray::fromHex("fefe94e0fd");

    QCOMPARE(encode(frame).toHex(),
             QByteArray("57465254"   // "WFRT"
                        "02"         // version
                        "10"         // header length: 12 + 4
                        "01"         // flags: more
                        "01"         // channel: CI-V
                        "0102"       // sequence
                        "0005"       // payload length
                        "05026162"   // extension 5, length 2, "ab"
                        "fefe94e0fd"));
}

void RadioTransportFrameTest::roundTripsWithExtensions()
{
    Frame in;
    in.channel = RadioTransportChannel::Scope;
    in.flags = FlagContinuation;
    in.sequence = 65535;
    // The largest header: 12 + 2 + 2 + 239 = 255 bytes.
    in.extensions = {{0x01, QByteArray()}, {0x7f, QByteArray(239, 'x')}};
    in.payload = QByteArray::fromHex("fefe94e02700fd");

    const QByteArray encoded = encode(in);
    Frame out;
    int bytesUsed = 0;
    QCOMPARE(decode(encoded + QByteArrayLiteral("next"), &out, &bytesUsed), DecodeOk);
    QCOMPARE(bytesUsed, encoded.size());
    QCOMPARE(out.channel, RadioTransportChannel::Scope);
    QCOMPARE(out.flags, quint8(FlagContinuation));
    QCOMPARE(out.sequence, quint16(65535));
    QCOMPARE(out.extensions, in.extensions);
    QCOMPARE(out.payload, in.payload);
}

void RadioTransportFrameTest::reportsIncompleteHeader()
{
    Frame out;
    QCOMPARE(decode(QByteArrayLiteral("WF"), &out), DecodeIncomplete);
    Frame in;
    in.extensions = {{0x01, QByteArrayLiteral("abc")}};
    QCOMPARE(decode(encode(in).left(14), &out), DecodeIncomplete);
}

void RadioTransportFrameTest::reportsIncompletePayload()
{
    Frame in;
    in.channel = RadioTransportChannel::Cat;
    in.payload = QByteArrayLiteral("FA;");
    Frame out;
    QCOMPARE(decode(encode(in).left(fixedHeaderSize + 1), &out), DecodeIncomplete);
}

void RadioTransportFrameTest::rejectsInvalidMagic()
{
    Frame in;
    in.payload = QByteArrayLiteral("ID;");
    QByteArray encoded = encode(in);
    encoded[0] = 'X';
    Frame out;
    QCOMPARE(decode(encoded, &out), DecodeInvalid);
    QCOMPARE(decode(QByteArrayLiteral("X"), &out), DecodeInvalid);
}

void RadioTransportFrameTest::reportsUnsupportedVersion()
{
    // A version 1 frame, as sent by older builds.
    const QByteArray v1 = QByteArray("WFRT\x01\x01", 6) + QByteArray(8, '\0');
    Frame out;
    QCOMPARE(decode(v1, &out), DecodeUnsupportedVersion);
    QCOMPARE(out.version, quint8(1));

    Reassembler reassembler;
    QCOMPARE(reassembler.push(v1, nullptr), Reassembler::Invalid);
    QCOMPARE(reassembler.lastDecodeResult(), DecodeUnsupportedVersion);
    QCOMPARE(reassembler.lastVersion(), quint8(1));
}

void RadioTransportFrameTest::skipsUnknownExtensions()
{
    Frame in;
    in.channel = RadioTransportChannel::Civ;
    in.extensions = {{0x42, QByteArrayLiteral("future")}};
    in.payload = QByteArrayLiteral("data");
    Frame out;
    QCOMPARE(decode(encode(in), &out), DecodeOk);
    QCOMPARE(out.payload, in.payload);
}

void RadioTransportFrameTest::refusesUnknownRequiredExtensions()
{
    Frame in;
    in.channel = RadioTransportChannel::Civ;
    in.extensions = {{quint8(MustUnderstand | 0x01), QByteArrayLiteral("!")}};
    in.payload = QByteArrayLiteral("data");
    Frame out;
    QCOMPARE(decode(encode(in), &out), DecodeUnknownExtension);

    Reassembler reassembler;
    Reassembler::Message message;
    QCOMPARE(reassembler.push(encode(in), &message), Reassembler::Dropped);
    // The next ordinary message still gets through.
    in.extensions.clear();
    in.sequence = 1;
    QCOMPARE(reassembler.push(encode(in), &message), Reassembler::Complete);
    QCOMPARE(message.payload, QByteArrayLiteral("data"));
}

void RadioTransportFrameTest::keepsUnknownChannelByte()
{
    QByteArray encoded = encode(Frame());
    encoded[7] = char(200);
    Frame out;
    QCOMPARE(decode(encoded, &out), DecodeOk);
    QCOMPARE(out.channel, RadioTransportChannel::Unknown);
    QCOMPARE(out.channelByte, quint8(200));
}

void RadioTransportFrameTest::fragmentsAndReassemblesLargeMessages()
{
    QByteArray payload;
    for (int i = 0; i < 2000; ++i)
        payload.append(char(i));

    Encoder encoder(900);
    const QList<Extension> extensions{{0x10, QByteArrayLiteral("x")}};
    const QList<QByteArray> frames = encoder.encodeMessage(RadioTransportChannel::Scope, payload, extensions);
    QCOMPARE(frames.size(), 3);

    Frame first, middle, last;
    QCOMPARE(decode(frames.at(0), &first), DecodeOk);
    QCOMPARE(decode(frames.at(1), &middle), DecodeOk);
    QCOMPARE(decode(frames.at(2), &last), DecodeOk);
    QCOMPARE(first.flags, quint8(FlagMore));
    QCOMPARE(middle.flags, quint8(FlagMore | FlagContinuation));
    QCOMPARE(last.flags, quint8(FlagContinuation));
    QCOMPARE(first.payload.size(), 900);
    QCOMPARE(last.payload.size(), 200);
    QCOMPARE(first.extensions, extensions);
    QVERIFY(middle.extensions.isEmpty());

    Reassembler reassembler;
    Reassembler::Message message;
    QCOMPARE(reassembler.push(frames.at(0), &message), Reassembler::Pending);
    QCOMPARE(reassembler.push(frames.at(1), &message), Reassembler::Pending);
    QCOMPARE(reassembler.push(frames.at(2), &message), Reassembler::Complete);
    QCOMPARE(message.channel, RadioTransportChannel::Scope);
    QCOMPARE(message.payload, payload);
    QCOMPARE(message.extensions, extensions);

    // A small message is one frame, and an empty one too.
    QCOMPARE(encoder.encodeMessage(RadioTransportChannel::Civ, QByteArrayLiteral("abc")).size(), 1);
    QCOMPARE(encoder.encodeMessage(RadioTransportChannel::Civ, QByteArray()).size(), 1);
}

void RadioTransportFrameTest::numbersFramesPerChannel()
{
    Encoder encoder(4);
    Frame frame;
    QCOMPARE(decode(encoder.encodeMessage(RadioTransportChannel::Civ, "a").first(), &frame), DecodeOk);
    QCOMPARE(frame.sequence, quint16(0));
    QCOMPARE(decode(encoder.encodeMessage(RadioTransportChannel::Scope, "a").first(), &frame), DecodeOk);
    QCOMPARE(frame.sequence, quint16(0));
    const QList<QByteArray> frames = encoder.encodeMessage(RadioTransportChannel::Civ, "123456789");
    QCOMPARE(frames.size(), 3);
    QCOMPARE(decode(frames.last(), &frame), DecodeOk);
    QCOMPARE(frame.sequence, quint16(3));
    encoder.reset();
    QCOMPARE(decode(encoder.encodeMessage(RadioTransportChannel::Civ, "a").first(), &frame), DecodeOk);
    QCOMPARE(frame.sequence, quint16(0));
}

void RadioTransportFrameTest::dropsMessageWithMissingFragment()
{
    Encoder encoder(4);
    const QList<QByteArray> broken = encoder.encodeMessage(RadioTransportChannel::Scope, "AAAABBBBCCCC");
    const QList<QByteArray> next = encoder.encodeMessage(RadioTransportChannel::Scope, "DDDDEE");

    Reassembler reassembler;
    Reassembler::Message message;
    QCOMPARE(reassembler.push(broken.at(0), &message), Reassembler::Pending);
    // broken.at(1) is lost.
    QCOMPARE(reassembler.push(broken.at(2), &message), Reassembler::Dropped);
    QCOMPARE(reassembler.droppedMessages(), quint32(1));
    QCOMPARE(reassembler.push(next.at(0), &message), Reassembler::Pending);
    QCOMPARE(reassembler.push(next.at(1), &message), Reassembler::Complete);
    QCOMPARE(message.payload, QByteArrayLiteral("DDDDEE"));
    QCOMPARE(reassembler.droppedMessages(), quint32(1));
}

void RadioTransportFrameTest::dropsOrphanContinuations()
{
    Encoder encoder(4);
    const QList<QByteArray> frames = encoder.encodeMessage(RadioTransportChannel::Civ, "AAAABBBBCCCC");
    Reassembler reassembler;
    Reassembler::Message message;
    // The first fragment is lost: the rest is discarded as one message.
    QCOMPARE(reassembler.push(frames.at(1), &message), Reassembler::Dropped);
    QCOMPARE(reassembler.push(frames.at(2), &message), Reassembler::Dropped);
    QCOMPARE(reassembler.droppedMessages(), quint32(1));
    const QList<QByteArray> next = encoder.encodeMessage(RadioTransportChannel::Civ, "ok");
    QCOMPARE(reassembler.push(next.at(0), &message), Reassembler::Complete);
    QCOMPARE(message.payload, QByteArrayLiteral("ok"));
}

void RadioTransportFrameTest::dropsOversizedMessages()
{
    Encoder encoder(4);
    const QList<QByteArray> frames = encoder.encodeMessage(RadioTransportChannel::Scope, "AAAABBBBCCCC");
    Reassembler reassembler(6);
    Reassembler::Message message;
    QCOMPARE(reassembler.push(frames.at(0), &message), Reassembler::Pending);
    QCOMPARE(reassembler.push(frames.at(1), &message), Reassembler::Dropped);
    QCOMPARE(reassembler.push(frames.at(2), &message), Reassembler::Dropped);
    QCOMPARE(reassembler.droppedMessages(), quint32(1));
    const QList<QByteArray> next = encoder.encodeMessage(RadioTransportChannel::Scope, "fits");
    QCOMPARE(reassembler.push(next.at(0), &message), Reassembler::Complete);
}

void RadioTransportFrameTest::reassemblesInterleavedChannels()
{
    Encoder encoder(4);
    const QList<QByteArray> scope = encoder.encodeMessage(RadioTransportChannel::Scope, "SSSSssss");
    const QList<QByteArray> civ = encoder.encodeMessage(RadioTransportChannel::Civ, "CCCCcc");
    Reassembler reassembler;
    Reassembler::Message message;
    QCOMPARE(reassembler.push(scope.at(0), &message), Reassembler::Pending);
    QCOMPARE(reassembler.push(civ.at(0), &message), Reassembler::Pending);
    QCOMPARE(reassembler.push(scope.at(1), &message), Reassembler::Complete);
    QCOMPARE(message.payload, QByteArrayLiteral("SSSSssss"));
    QCOMPARE(reassembler.push(civ.at(1), &message), Reassembler::Complete);
    QCOMPARE(message.payload, QByteArrayLiteral("CCCCcc"));
    QCOMPARE(message.channel, RadioTransportChannel::Civ);
}

void RadioTransportFrameTest::helloRoundTrips()
{
    wfShareProtocol::Hello in;
    in.role = QStringLiteral("station");
    in.software = QStringLiteral("wfserver v3.0");
    in.manufacturer = QStringLiteral("Icom");
    in.radio = QStringLiteral("IC-9700");
    in.radioLink = QStringLiteral("lan");
    in.features = {QStringLiteral("fragments"), QStringLiteral("future-thing")};
    in.maxMessage = 262144;

    QString type;
    QCborMap fields;
    QVERIFY(wfShareProtocol::decodeMessage(wfShareProtocol::encodeHello(in), &type, &fields));
    QCOMPARE(type, wfShareProtocol::typeHello());
    const wfShareProtocol::Hello out = wfShareProtocol::helloFromFields(fields);
    QCOMPARE(out.protocol, wfShareProtocol::protocolVersion);
    QCOMPARE(out.role, in.role);
    QCOMPARE(out.software, in.software);
    QCOMPARE(out.manufacturer, in.manufacturer);
    QCOMPARE(out.radio, in.radio);
    QCOMPARE(out.radioLink, in.radioLink);
    connectionType_t link = connectionUSB;
    QVERIFY(wfShareProtocol::radioLinkFromName(out.radioLink, &link));
    QCOMPARE(link, connectionLAN);
    for (connectionType_t type : {connectionUSB, connectionLAN, connectionWiFi, connectionWAN}) {
        QVERIFY(wfShareProtocol::radioLinkFromName(wfShareProtocol::radioLinkName(type), &link));
        QCOMPARE(link, type);
    }
    QVERIFY(!wfShareProtocol::radioLinkFromName(QString(), &link));
    QVERIFY(!wfShareProtocol::radioLinkFromName(QStringLiteral("carrier-pigeon"), &link));
    QCOMPARE(out.features, in.features);
    QCOMPARE(out.maxMessage, in.maxMessage);
    QCOMPARE(wfShareProtocol::describeHello(out),
             QStringLiteral("wfserver v3.0 (station, Icom IC-9700), protocol 2, features: fragments, future-thing"));
}

void RadioTransportFrameTest::sessionMessagesIgnoreUnknownFields()
{
    // A newer peer's hello with extra fields and a feature list of mixed types.
    QCborMap fields;
    fields.insert(QStringLiteral("protocol"), 3);
    fields.insert(QStringLiteral("role"), QStringLiteral("client"));
    fields.insert(QStringLiteral("software"), QStringLiteral("wfview v9"));
    fields.insert(QStringLiteral("features"), QCborArray{QStringLiteral("fragments"), 42});
    fields.insert(QStringLiteral("somethingNew"), QCborMap{{QStringLiteral("a"), 1}});

    QString type;
    QCborMap decoded;
    QVERIFY(wfShareProtocol::decodeMessage(wfShareProtocol::encodeMessage(wfShareProtocol::typeHello(), fields),
                                           &type, &decoded));
    const wfShareProtocol::Hello hello = wfShareProtocol::helloFromFields(decoded);
    QCOMPARE(hello.protocol, 3);
    QCOMPARE(hello.software, QStringLiteral("wfview v9"));
    QCOMPARE(hello.features, QStringList{QStringLiteral("fragments")});
    QCOMPARE(hello.maxMessage, 0);
}

void RadioTransportFrameTest::sessionMessagesNeedAType()
{
    QString type;
    QCborMap fields;
    QVERIFY(!wfShareProtocol::decodeMessage(QByteArrayLiteral("not cbor \xff"), &type, &fields));
    QVERIFY(!wfShareProtocol::decodeMessage(QCborValue(42).toCbor(), &type, &fields));
    QCborMap noType;
    noType.insert(QStringLiteral("role"), QStringLiteral("client"));
    QVERIFY(!wfShareProtocol::decodeMessage(noType.toCborValue().toCbor(), &type, &fields));
    QVERIFY(wfShareProtocol::decodeMessage(wfShareProtocol::encodeMessage(QStringLiteral("notice")), &type, &fields));
    QCOMPARE(type, QStringLiteral("notice"));
}

int runRadioTransportFrameTests(int argc, char **argv)
{
    RadioTransportFrameTest test;
    return QTest::qExec(&test, argc, argv);
}

void RadioTransportFrameTest::audioMixRoundTrips()
{
    for (const QString &channel : {QStringLiteral("left"), QStringLiteral("right"), QStringLiteral("sum")}) {
        QString type;
        QCborMap fields;
        QVERIFY(wfShareProtocol::decodeMessage(wfShareProtocol::encodeAudioMix(channel), &type, &fields));
        QCOMPARE(type, wfShareProtocol::typeAudioMix());
        QCOMPARE(wfShareProtocol::audioMixFromFields(fields), channel);
    }

    // A channel this build does not know is left for the caller to ignore.
    QString type;
    QCborMap fields;
    QVERIFY(wfShareProtocol::decodeMessage(wfShareProtocol::encodeAudioMix(QStringLiteral("sub2")), &type, &fields));
    QVERIFY(wfShareProtocol::audioMixFromFields(fields).isEmpty());
}

#include "tst_radiotransportframe.moc"
