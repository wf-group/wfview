#include "iaxclientsession.h"

#include <QtTest>

class IaxClientSessionTest : public QObject
{
    Q_OBJECT

private slots:
    void roundTripsFullFrame();
    void roundTripsMiniFrame();
    void roundTripsInformationElements();
    void rejectsShortFrames();
    void directModeAuthenticatesAndConnects();
    void directModeDoesNotCountLagRequestAsSequenceGap();
    void directModeAcknowledgesReliablePayload();
    void dropsDuplicateAndOutOfOrderFullFrames();
    void stationRegistersThroughCallTokenAndAuth();
    void compressesVoiceSubclasses();
    void choosesVoiceFormat();
    void directCallNegotiatesOpusAndCarriesVoice();
    void directCallFallsBackToAnswererFormat();
    void directCallRejectsWithoutCommonFormat();
    void parsesVoiceFormatList();
    void slinTravelsBigEndian();
    void directCallNegotiatesSlinWithDefaultPreference();
};

namespace {

// A hand-driven IAX peer, so tests can send frames out of order.
struct RawPeer
{
    QUdpSocket socket;
    quint16 serverPort = 0;
    quint16 myCall = 0x123;
    quint16 theirCall = 0;
    quint8 oseq = 0;
    quint8 iseq = 0;

    void send(iax::FrameType type, quint8 subclass, const QByteArray &payload, quint8 seq)
    {
        iax::Frame f;
        f.sourceCall = myCall;
        f.destCall = theirCall;
        f.timestamp = 10;
        f.outgoingSeq = seq;
        f.incomingSeq = iseq;
        f.type = type;
        f.subclass = subclass;
        f.payload = payload;
        socket.writeDatagram(iax::encodeFullFrame(f), QHostAddress::LocalHost, serverPort);
    }

    // Waits for the next full frame of the given type and subclass.
    bool waitFor(iax::FrameType type, quint8 subclass, iax::Frame *out, int timeoutMs = 1000)
    {
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < timeoutMs) {
            if (!socket.hasPendingDatagrams()) {
                QTest::qWait(10); // let the session under test run
                continue;
            }
            while (socket.hasPendingDatagrams()) {
                QByteArray packet(int(socket.pendingDatagramSize()), Qt::Uninitialized);
                socket.readDatagram(packet.data(), packet.size());
                iax::Frame f;
                if (!iax::decodeFrame(packet, &f) || f.kind != iax::FrameKind::Full)
                    continue;
                theirCall = f.sourceCall;
                const bool unsequenced = f.type == iax::FrameType::Iax &&
                                         (f.subclass == quint8(iax::IaxSubclass::Ack) ||
                                          f.subclass == quint8(iax::IaxSubclass::Vnak));
                if (!unsequenced)
                    iseq = quint8(f.outgoingSeq + 1);
                if (f.type == type && f.subclass == subclass) {
                    if (out)
                        *out = f;
                    return true;
                }
            }
        }
        return false;
    }
};

QByteArray wfsharePayload(const QByteArray &data)
{
    return QByteArrayLiteral("WFVIEW-DATA:") +
           data.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
}

} // namespace

void IaxClientSessionTest::roundTripsFullFrame()
{
    iax::Frame in;
    in.sourceCall = 42;
    in.destCall = 7;
    in.timestamp = 123456;
    in.outgoingSeq = 3;
    in.incomingSeq = 2;
    in.type = iax::FrameType::Iax;
    in.subclass = quint8(iax::IaxSubclass::New);
    in.payload = QByteArrayLiteral("wfview");

    iax::Frame out;
    QVERIFY(iax::decodeFrame(iax::encodeFullFrame(in), &out));
    QCOMPARE(out.kind, iax::FrameKind::Full);
    QCOMPARE(out.sourceCall, in.sourceCall);
    QCOMPARE(out.destCall, in.destCall);
    QCOMPARE(out.timestamp, in.timestamp);
    QCOMPARE(out.outgoingSeq, in.outgoingSeq);
    QCOMPARE(out.incomingSeq, in.incomingSeq);
    QCOMPARE(out.type, in.type);
    QCOMPARE(out.subclass, in.subclass);
    QCOMPARE(out.payload, in.payload);
}

void IaxClientSessionTest::roundTripsMiniFrame()
{
    const QByteArray payload = QByteArrayLiteral("payload");
    iax::Frame out;
    QVERIFY(iax::decodeFrame(iax::encodeMiniFrame(11, 22, payload), &out));
    QCOMPARE(out.kind, iax::FrameKind::Mini);
    QCOMPARE(out.sourceCall, quint16(11));
    QCOMPARE(out.timestamp, quint32(22));
    QCOMPARE(out.payload, payload);
}

void IaxClientSessionTest::roundTripsInformationElements()
{
    const QByteArray encoded =
        iax::encodeInformationElementString(iax::InformationElement::Username, QStringLiteral("wfview")) +
        iax::encodeInformationElementString(iax::InformationElement::Challenge, QStringLiteral("abc123")) +
        iax::encodeInformationElementUShort(iax::InformationElement::AuthMethods, iax::AuthMd5);

    const auto elements = iax::decodeInformationElements(encoded);
    QCOMPARE(iax::informationElementString(elements, iax::InformationElement::Username), QStringLiteral("wfview"));
    QCOMPARE(iax::informationElementString(elements, iax::InformationElement::Challenge), QStringLiteral("abc123"));
    QCOMPARE(iax::informationElementUShort(elements, iax::InformationElement::AuthMethods), quint16(iax::AuthMd5));
}

void IaxClientSessionTest::rejectsShortFrames()
{
    iax::Frame out;
    QVERIFY(!iax::decodeFrame(QByteArrayLiteral("\x80\x01\x00"), &out));
}

void IaxClientSessionTest::directModeAuthenticatesAndConnects()
{
    QUdpSocket probe;
    QVERIFY(probe.bind(QHostAddress::LocalHost, 0));
    const quint16 port = probe.localPort();
    probe.close();

    IaxClientSession server;
    IaxClientSession client;
    QSignalSpy serverConnected(&server, &IaxClientSession::connectedChanged);
    QSignalSpy clientConnected(&client, &IaxClientSession::connectedChanged);
    QVERIFY(serverConnected.isValid());
    QVERIFY(clientConnected.isValid());

    server.listenForDirectCalls(port, [](const QString &username) {
        return username == QStringLiteral("wfuser") ? QStringList{QStringLiteral("wfpass")} : QStringList();
    });
    serverConnected.clear();
    clientConnected.clear();

    client.connectToServer(QStringLiteral("127.0.0.1"),
                           port,
                           QStringLiteral("wfuser"),
                           QStringLiteral("wfpass"),
                           QString());

    QTRY_VERIFY_WITH_TIMEOUT(!clientConnected.isEmpty() && clientConnected.last().at(0).toBool(), 2000);
    QTRY_VERIFY_WITH_TIMEOUT(!serverConnected.isEmpty() && serverConnected.last().at(0).toBool(), 2000);

    client.disconnectFromServer();
    server.disconnectFromServer();
}

void IaxClientSessionTest::directModeDoesNotCountLagRequestAsSequenceGap()
{
    QUdpSocket probe;
    QVERIFY(probe.bind(QHostAddress::LocalHost, 0));
    const quint16 port = probe.localPort();
    probe.close();

    IaxClientSession server;
    IaxClientSession client;
    QSignalSpy serverConnected(&server, &IaxClientSession::connectedChanged);
    QSignalSpy clientConnected(&client, &IaxClientSession::connectedChanged);
    QSignalSpy serverPayload(&server, &IaxClientSession::payloadReceived);
    QSignalSpy serverStats(&server, &IaxClientSession::statsChanged);
    QVERIFY(serverConnected.isValid());
    QVERIFY(clientConnected.isValid());
    QVERIFY(serverPayload.isValid());
    QVERIFY(serverStats.isValid());

    server.listenForDirectCalls(port, [](const QString &username) {
        return username == QStringLiteral("wfuser") ? QStringList{QStringLiteral("wfpass")} : QStringList();
    });
    serverConnected.clear();
    clientConnected.clear();
    serverStats.clear();

    client.connectToServer(QStringLiteral("127.0.0.1"),
                           port,
                           QStringLiteral("wfuser"),
                           QStringLiteral("wfpass"),
                           QString());

    QTRY_VERIFY_WITH_TIMEOUT(!clientConnected.isEmpty() && clientConnected.last().at(0).toBool(), 2000);
    QTRY_VERIFY_WITH_TIMEOUT(!serverConnected.isEmpty() && serverConnected.last().at(0).toBool(), 2000);

    client.sendPayload(QByteArrayLiteral("first"));
    QTRY_COMPARE_WITH_TIMEOUT(serverPayload.size(), 1, 1000);

    QTest::qWait(2500);

    client.sendPayload(QByteArrayLiteral("second"));
    QTRY_COMPARE_WITH_TIMEOUT(serverPayload.size(), 2, 1000);

    IaxStats latest;
    QTRY_VERIFY_WITH_TIMEOUT(!serverStats.isEmpty(), 1500);
    latest = qvariant_cast<IaxStats>(serverStats.last().at(0));
    QCOMPARE(latest.oSeqnoGaps, quint32(0));

    client.disconnectFromServer();
    server.disconnectFromServer();
}

void IaxClientSessionTest::directModeAcknowledgesReliablePayload()
{
    QUdpSocket probe;
    QVERIFY(probe.bind(QHostAddress::LocalHost, 0));
    const quint16 port = probe.localPort();
    probe.close();

    IaxClientSession server;
    IaxClientSession client;
    QSignalSpy serverConnected(&server, &IaxClientSession::connectedChanged);
    QSignalSpy clientConnected(&client, &IaxClientSession::connectedChanged);
    QSignalSpy serverPayload(&server, &IaxClientSession::payloadReceived);
    QSignalSpy clientStats(&client, &IaxClientSession::statsChanged);
    QVERIFY(serverConnected.isValid());
    QVERIFY(clientConnected.isValid());
    QVERIFY(serverPayload.isValid());
    QVERIFY(clientStats.isValid());

    server.listenForDirectCalls(port, [](const QString &username) {
        return username == QStringLiteral("wfuser") ? QStringList{QStringLiteral("wfpass")} : QStringList();
    });
    serverConnected.clear();
    clientConnected.clear();
    clientStats.clear();

    client.connectToServer(QStringLiteral("127.0.0.1"),
                           port,
                           QStringLiteral("wfuser"),
                           QStringLiteral("wfpass"),
                           QString());

    QTRY_VERIFY_WITH_TIMEOUT(!clientConnected.isEmpty() && clientConnected.last().at(0).toBool(), 2000);
    QTRY_VERIFY_WITH_TIMEOUT(!serverConnected.isEmpty() && serverConnected.last().at(0).toBool(), 2000);

    client.sendPayload(QByteArrayLiteral("reliable"), true);
    QTRY_COMPARE_WITH_TIMEOUT(serverPayload.size(), 1, 1000);

    QTRY_VERIFY_WITH_TIMEOUT(!clientStats.isEmpty(), 1500);
    QTRY_VERIFY_WITH_TIMEOUT(qvariant_cast<IaxStats>(clientStats.last().at(0)).acksRx > 0 &&
                             qvariant_cast<IaxStats>(clientStats.last().at(0)).pendingFullFrames == 0,
                             1500);

    client.disconnectFromServer();
    server.disconnectFromServer();
}

void IaxClientSessionTest::dropsDuplicateAndOutOfOrderFullFrames()
{
    QUdpSocket probe;
    QVERIFY(probe.bind(QHostAddress::LocalHost, 0));
    const quint16 port = probe.localPort();
    probe.close();

    IaxClientSession server;
    QSignalSpy serverConnected(&server, &IaxClientSession::connectedChanged);
    QSignalSpy serverPayload(&server, &IaxClientSession::payloadReceived);
    server.listenForDirectCalls(port, [](const QString &username) {
        return username == QStringLiteral("wfuser") ? QStringList{QStringLiteral("wfpass")} : QStringList();
    });
    serverConnected.clear();

    RawPeer peer;
    QVERIFY(peer.socket.bind(QHostAddress::LocalHost, 0));
    peer.serverPort = port;

    // NEW -> AUTHREQ -> AUTHREP -> ACCEPT + ANSWER
    peer.send(iax::FrameType::Iax, quint8(iax::IaxSubclass::New),
              iax::encodeInformationElementString(iax::InformationElement::Username, QStringLiteral("wfuser")),
              peer.oseq++);
    iax::Frame authReq;
    QVERIFY(peer.waitFor(iax::FrameType::Iax, quint8(iax::IaxSubclass::AuthReq), &authReq));
    const QByteArray challenge = iax::decodeInformationElements(authReq.payload)
                                     .value(iax::InformationElement::Challenge);
    const QByteArray digest = QCryptographicHash::hash(challenge + QByteArrayLiteral("wfpass"),
                                                       QCryptographicHash::Md5).toHex();
    peer.send(iax::FrameType::Iax, quint8(iax::IaxSubclass::AuthRep),
              iax::encodeInformationElement(iax::InformationElement::Md5Result, digest), peer.oseq++);
    QVERIFY(peer.waitFor(iax::FrameType::Control, 4 /* ANSWER */, nullptr));
    QTRY_VERIFY_WITH_TIMEOUT(!serverConnected.isEmpty() && serverConnected.last().at(0).toBool(), 1000);

    const quint8 first = peer.oseq;

    // In order: delivered.
    peer.send(iax::FrameType::Text, 0, wfsharePayload("one"), first);
    QTRY_COMPARE_WITH_TIMEOUT(serverPayload.size(), 1, 1000);

    // Retransmit of a frame already received: re-ACKed, not delivered again.
    peer.send(iax::FrameType::Text, 0, wfsharePayload("one"), first);
    iax::Frame ack;
    QVERIFY(peer.waitFor(iax::FrameType::Iax, quint8(iax::IaxSubclass::Ack), &ack));
    QCOMPARE(ack.incomingSeq, quint8(first + 1));

    // Ahead of a missing frame: VNAKed for the missing one, not delivered.
    peer.send(iax::FrameType::Text, 0, wfsharePayload("three"), quint8(first + 2));
    iax::Frame vnak;
    QVERIFY(peer.waitFor(iax::FrameType::Iax, quint8(iax::IaxSubclass::Vnak), &vnak));
    QCOMPARE(vnak.incomingSeq, quint8(first + 1));
    QTest::qWait(100);
    QCOMPARE(serverPayload.size(), 1);

    // The peer resends from the gap: both delivered, in order.
    peer.send(iax::FrameType::Text, 0, wfsharePayload("two"), quint8(first + 1));
    peer.send(iax::FrameType::Text, 0, wfsharePayload("three"), quint8(first + 2));
    QTRY_COMPARE_WITH_TIMEOUT(serverPayload.size(), 3, 1000);
    QCOMPARE(serverPayload.at(1).at(0).toByteArray(), QByteArrayLiteral("two"));
    QCOMPARE(serverPayload.at(2).at(0).toByteArray(), QByteArrayLiteral("three"));

    server.disconnectFromServer();
}

void IaxClientSessionTest::stationRegistersThroughCallTokenAndAuth()
{
    // A fake PBX: REGREQ -> CALLTOKEN, REGREQ+token -> REGAUTH (new call,
    // sequence restarts at 0), REGREQ+MD5 -> REGACK.
    RawPeer pbx;
    QVERIFY(pbx.socket.bind(QHostAddress::LocalHost, 0));

    IaxClientSession station;
    QSignalSpy registeredSpy(&station, &IaxClientSession::registrationChanged);
    station.registerWithServer(QStringLiteral("127.0.0.1"), pbx.socket.localPort(),
                               QStringLiteral("station"), QStringLiteral("secret"), 60);

    auto nextRegReq = [&](iax::Frame *out, QHostAddress *from, quint16 *fromPort) {
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < 2000) {
            if (!pbx.socket.hasPendingDatagrams()) {
                QTest::qWait(10);
                continue;
            }
            QByteArray packet(int(pbx.socket.pendingDatagramSize()), Qt::Uninitialized);
            pbx.socket.readDatagram(packet.data(), packet.size(), from, fromPort);
            if (iax::decodeFrame(packet, out) && out->kind == iax::FrameKind::Full &&
                out->type == iax::FrameType::Iax && out->subclass == quint8(iax::IaxSubclass::RegReq))
                return true;
        }
        return false;
    };
    auto reply = [&](const iax::Frame &request, quint16 myCall, quint8 oseq, iax::IaxSubclass subclass,
                     const QByteArray &payload, const QHostAddress &to, quint16 toPort) {
        iax::Frame f;
        f.sourceCall = myCall;
        f.destCall = request.sourceCall;
        f.timestamp = request.timestamp;
        f.outgoingSeq = oseq;
        f.incomingSeq = quint8(request.outgoingSeq + 1);
        f.type = iax::FrameType::Iax;
        f.subclass = quint8(subclass);
        f.payload = payload;
        pbx.socket.writeDatagram(iax::encodeFullFrame(f), to, toPort);
    };

    iax::Frame req;
    QHostAddress from;
    quint16 fromPort = 0;
    QVERIFY(nextRegReq(&req, &from, &fromPort));
    reply(req, 0, 0, iax::IaxSubclass::CallToken,
          iax::encodeInformationElement(iax::InformationElement::CallToken, QByteArrayLiteral("tok")),
          from, fromPort);

    QVERIFY(nextRegReq(&req, &from, &fromPort));
    QVERIFY(iax::decodeInformationElements(req.payload).contains(iax::InformationElement::CallToken));
    const QByteArray challenge = QByteArrayLiteral("12345");
    reply(req, 77, 0, iax::IaxSubclass::RegAuth,
          iax::encodeInformationElementUShort(iax::InformationElement::AuthMethods, iax::AuthMd5) +
          iax::encodeInformationElement(iax::InformationElement::Challenge, challenge) +
          iax::encodeInformationElementString(iax::InformationElement::Username, QStringLiteral("station")),
          from, fromPort);

    QVERIFY(nextRegReq(&req, &from, &fromPort));
    const QByteArray expected = QCryptographicHash::hash(challenge + QByteArrayLiteral("secret"),
                                                         QCryptographicHash::Md5).toHex();
    QCOMPARE(iax::decodeInformationElements(req.payload).value(iax::InformationElement::Md5Result), expected);
    reply(req, 77, 1, iax::IaxSubclass::RegAck,
          iax::encodeInformationElementUShort(iax::InformationElement::Refresh, 60), from, fromPort);

    QTRY_VERIFY_WITH_TIMEOUT(!registeredSpy.isEmpty() && registeredSpy.last().at(0).toBool(), 1000);
    station.disconnectFromServer();
}

void IaxClientSessionTest::compressesVoiceSubclasses()
{
    QCOMPARE(iax::compressVoiceSubclass(iax::FormatUlaw), quint8(0x04));
    QCOMPARE(iax::compressVoiceSubclass(iax::FormatSlin16), quint8(0x8f));
    QCOMPARE(iax::compressVoiceSubclass(iax::FormatOpus), quint8(0xa2));
    for (const quint64 format : {iax::FormatUlaw, iax::FormatSlin16, iax::FormatOpus})
        QCOMPARE(iax::uncompressVoiceSubclass(iax::compressVoiceSubclass(format)), format);

    QMap<iax::InformationElement, QByteArray> elements;
    elements.insert(iax::InformationElement::Format2,
                    iax::encodeInformationElementFormat64(iax::InformationElement::Format2, iax::FormatOpus).mid(2));
    elements.insert(iax::InformationElement::Format,
                    iax::encodeInformationElementUInt(iax::InformationElement::Format, quint32(iax::FormatUlaw)).mid(2));
    QCOMPARE(iax::informationElementFormat(elements, iax::InformationElement::Format2, iax::InformationElement::Format),
             iax::FormatOpus);
    elements.remove(iax::InformationElement::Format2);
    QCOMPARE(iax::informationElementFormat(elements, iax::InformationElement::Format2, iax::InformationElement::Format),
             iax::FormatUlaw);
}

void IaxClientSessionTest::choosesVoiceFormat()
{
    const QList<quint64> all{iax::FormatOpus, iax::FormatSlin16, iax::FormatUlaw};
    const quint64 allMask = iax::FormatOpus | iax::FormatSlin16 | iax::FormatUlaw;
    // The caller's preferred format wins when supported (no PBX transcoding).
    QCOMPARE(iax::chooseVoiceFormat(iax::FormatUlaw, allMask, all), iax::FormatUlaw);
    QCOMPARE(iax::chooseVoiceFormat(iax::FormatOpus, allMask, all), iax::FormatOpus);
    // Otherwise our best common format.
    QCOMPARE(iax::chooseVoiceFormat(1ULL << 1 /* GSM */, (1ULL << 1) | iax::FormatSlin16 | iax::FormatUlaw, all),
             iax::FormatSlin16);
    // Nothing stated: IAX default µ-law.
    QCOMPARE(iax::chooseVoiceFormat(0, 0, all), iax::FormatUlaw);
    // Nothing in common.
    QCOMPARE(iax::chooseVoiceFormat(1ULL << 1, 1ULL << 1, all), quint64(0));
}

namespace {

struct DirectCall
{
    QUdpSocket probe;
    quint16 port = 0;
    IaxClientSession server;
    IaxClientSession client;

    bool start(const QList<quint64> &serverFormats, const QList<quint64> &clientFormats)
    {
        if (!probe.bind(QHostAddress::LocalHost, 0))
            return false;
        port = probe.localPort();
        probe.close();
        server.setVoiceFormatPreference(serverFormats);
        client.setVoiceFormatPreference(clientFormats);
        server.listenForDirectCalls(port, [](const QString &username) {
            return username == QStringLiteral("wfuser") ? QStringList{QStringLiteral("wfpass")} : QStringList();
        });
        client.connectToServer(QStringLiteral("127.0.0.1"), port, QStringLiteral("wfuser"),
                               QStringLiteral("wfpass"), QString());
        return true;
    }
};

} // namespace

void IaxClientSessionTest::directCallNegotiatesOpusAndCarriesVoice()
{
    const QList<quint64> all{iax::FormatOpus, iax::FormatSlin16, iax::FormatUlaw};
    DirectCall call;
    QSignalSpy clientFormat(&call.client, &IaxClientSession::voiceFormatChanged);
    QSignalSpy serverFormat(&call.server, &IaxClientSession::voiceFormatChanged);
    QSignalSpy clientConnected(&call.client, &IaxClientSession::connectedChanged);
    QSignalSpy serverVoice(&call.server, &IaxClientSession::voiceReceived);
    QSignalSpy clientVoice(&call.client, &IaxClientSession::voiceReceived);
    QSignalSpy serverStats(&call.server, &IaxClientSession::statsChanged);
    QVERIFY(call.start(all, all));

    QTRY_VERIFY_WITH_TIMEOUT(!clientConnected.isEmpty() && clientConnected.last().at(0).toBool(), 2000);
    QTRY_COMPARE_WITH_TIMEOUT(call.client.voiceFormat(), iax::FormatOpus, 1000);
    QCOMPARE(call.server.voiceFormat(), iax::FormatOpus);
    QVERIFY(!clientFormat.isEmpty() && !serverFormat.isEmpty());

    // Client to server: first a full voice frame, then mini frames.
    for (int i = 0; i < 5; ++i)
        call.client.sendVoice(QByteArray(40, char('a' + i)), 20);
    QTRY_COMPARE_WITH_TIMEOUT(serverVoice.size(), 5, 1000);
    for (int i = 0; i < 5; ++i) {
        QCOMPARE(serverVoice.at(i).at(0).toByteArray(), QByteArray(40, char('a' + i)));
        QCOMPARE(serverVoice.at(i).at(1).value<quint64>(), iax::FormatOpus);
    }
    // Timestamps step by 20 ms.
    const quint32 t0 = serverVoice.at(0).at(2).value<quint32>();
    QCOMPARE(serverVoice.at(4).at(2).value<quint32>(), t0 + 80);

    // Server to client.
    for (int i = 0; i < 3; ++i)
        call.server.sendVoice(QByteArray(40, char('x')), 20);
    QTRY_COMPARE_WITH_TIMEOUT(clientVoice.size(), 3, 1000);

    // Stats are published once a second: wait for one taken after the voice.
    QTRY_VERIFY_WITH_TIMEOUT(!serverStats.isEmpty() &&
                             qvariant_cast<IaxStats>(serverStats.last().at(0)).voiceFramesRx == 5, 2500);
    const IaxStats stats = qvariant_cast<IaxStats>(serverStats.last().at(0));
    QCOMPARE(stats.miniFramesRx, quint32(4)); // 1 full + 4 mini from the client
    QCOMPARE(stats.voiceGapsRx, quint32(0));
    QCOMPARE(stats.voiceFormat, iax::FormatOpus);

    call.client.disconnectFromServer();
    call.server.disconnectFromServer();
}

void IaxClientSessionTest::directCallFallsBackToAnswererFormat()
{
    // The answerer supports only µ-law: the caller's ACCEPT carries µ-law.
    DirectCall call;
    QSignalSpy clientConnected(&call.client, &IaxClientSession::connectedChanged);
    QVERIFY(call.start({iax::FormatUlaw}, {iax::FormatOpus, iax::FormatSlin16, iax::FormatUlaw}));
    QTRY_VERIFY_WITH_TIMEOUT(!clientConnected.isEmpty() && clientConnected.last().at(0).toBool(), 2000);
    QTRY_COMPARE_WITH_TIMEOUT(call.client.voiceFormat(), iax::FormatUlaw, 1000);
    QCOMPARE(call.server.voiceFormat(), iax::FormatUlaw);
    call.client.disconnectFromServer();
    call.server.disconnectFromServer();
}

void IaxClientSessionTest::directCallRejectsWithoutCommonFormat()
{
    DirectCall call;
    QSignalSpy clientError(&call.client, &IaxClientSession::errorOccurred);
    QVERIFY(call.start({iax::FormatSlin16}, {iax::FormatUlaw}));
    QTRY_VERIFY_WITH_TIMEOUT(!clientError.isEmpty(), 2000);
    QVERIFY(clientError.last().at(0).toString().contains(QStringLiteral("No common audio format")));
    QCOMPARE(call.server.voiceFormat(), quint64(0));
    call.client.disconnectFromServer();
    call.server.disconnectFromServer();
}

void IaxClientSessionTest::parsesVoiceFormatList()
{
    QCOMPARE(iax::parseVoiceFormatList(QStringLiteral(" ULAW, slin ,bogus,ulaw,opus")),
             (QList<quint64>{iax::FormatUlaw, iax::FormatSlin, iax::FormatOpus}));
    QVERIFY(iax::parseVoiceFormatList(QString()).isEmpty());
    QVERIFY(iax::parseVoiceFormatList(QStringLiteral("g729")).isEmpty());
    QCOMPARE(iax::voiceFormatListToString(iax::defaultVoicePreference()),
             QStringLiteral("opus,slin16,slin,ulaw"));
    QCOMPARE(iax::parseVoiceFormatList(QStringLiteral("opus,slin16,slin,ulaw")), iax::defaultVoicePreference());
}

void IaxClientSessionTest::slinTravelsBigEndian()
{
    // wfview's LPCM is little-endian; 8 kHz slin is big-endian in IAX.
    const QByteArray little("\x01\x02\x03\x04", 4);
    const QByteArray big("\x02\x01\x04\x03", 4);
    QCOMPARE(iax::voicePayloadWireOrder(iax::FormatSlin, little), big);
    QCOMPARE(iax::voicePayloadWireOrder(iax::FormatSlin, big), little);
    QCOMPARE(iax::voicePayloadWireOrder(iax::FormatSlin16, little), little);
    QCOMPARE(iax::voicePayloadWireOrder(iax::FormatUlaw, little), little);

    quint8 codec = 0;
    quint32 rate = 0;
    QVERIFY(iax::voiceFormatToAudioCodec(iax::FormatSlin, &codec, &rate));
    QCOMPARE(codec, quint8(0x04));
    QCOMPARE(rate, quint32(8000));
    QCOMPARE(iax::voicePayloadDurationMs(iax::FormatSlin, 320), quint32(20));
    QCOMPARE(iax::compressVoiceSubclass(iax::FormatSlin), quint8(0x40));
}

void IaxClientSessionTest::directCallNegotiatesSlinWithDefaultPreference()
{
    // An empty preference means all formats; the caller offers only slin.
    DirectCall call;
    QSignalSpy clientConnected(&call.client, &IaxClientSession::connectedChanged);
    QSignalSpy serverVoice(&call.server, &IaxClientSession::voiceReceived);
    QVERIFY(call.start({}, {iax::FormatSlin}));
    QTRY_VERIFY_WITH_TIMEOUT(!clientConnected.isEmpty() && clientConnected.last().at(0).toBool(), 2000);
    QTRY_COMPARE_WITH_TIMEOUT(call.client.voiceFormat(), iax::FormatSlin, 1000);
    QCOMPARE(call.server.voiceFormat(), iax::FormatSlin);

    // Samples arrive in wfview's order after the swap and swap back.
    const QByteArray samples("\x10\x20\x30\x40", 4);
    call.client.sendVoice(samples, 20);
    QTRY_COMPARE_WITH_TIMEOUT(serverVoice.size(), 1, 1000);
    QCOMPARE(serverVoice.at(0).at(0).toByteArray(), samples);
    call.client.disconnectFromServer();
    call.server.disconnectFromServer();
}

int runIaxClientSessionTests(int argc, char **argv)
{
    IaxClientSessionTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_iaxclientsession.moc"
