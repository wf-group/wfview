#include "clientptt.h"

#include <QtTest>

class ClientPttTest : public QObject
{
    Q_OBJECT

private slots:
    void unkeysForEachMaker_data();
    void unkeysForEachMaker();
    void ignoresOtherCommands_data();
    void ignoresOtherCommands();
    void onlyTheKeyingClientMatters();
    void anotherClientTakesOver();
    void radiosAreSeparate();
    void yaesuControlsAreSeparate();
    void silentClientIsLost();
    void repeatedKeyingIsNotAHeartbeatReset();
    void kenwoodLimitNeedsARegularSender();

private:
    int a = 0, b = 0, radio1 = 0, radio2 = 0;
};

void ClientPttTest::unkeysForEachMaker_data()
{
    QTest::addColumn<int>("maker");
    QTest::addColumn<QByteArray>("on");
    QTest::addColumn<QByteArray>("off");

    const auto hex = [](const char *text) { return QByteArray::fromHex(text); };
    QTest::newRow("icom") << int(manufIcom) << hex("fefe94e01c0001fd") << hex("fefe94e01c0000fd");
    QTest::newRow("icom, long preamble") << int(manufIcom) << hex("fefefefe94e01c0001fd") << hex("fefe94e01c0000fd");
    QTest::newRow("icom, command 29") << int(manufIcom) << hex("fefe98e029011c0001fd") << hex("fefe98e029011c0000fd");
    QTest::newRow("icom, second frame") << int(manufIcom) << hex("fefe94e003fdfefe94e01c0001fd") << hex("fefe94e01c0000fd");
    QTest::newRow("kenwood") << int(manufKenwood) << QByteArray("TX;") << QByteArray("RX;");
    QTest::newRow("kenwood, data") << int(manufKenwood) << QByteArray("TX1;") << QByteArray("RX;");
    QTest::newRow("kenwood, TX0") << int(manufKenwood) << QByteArray("TX0;") << QByteArray("RX;");
    QTest::newRow("yaesu") << int(manufYaesu) << QByteArray("TX1;") << QByteArray("TX0;");
    QTest::newRow("yaesu, MOX") << int(manufYaesu) << QByteArray("MX1;") << QByteArray("MX0;");
    QTest::newRow("yaesu, second command") << int(manufYaesu) << QByteArray("FA;TX1;") << QByteArray("TX0;");
}

void ClientPttTest::unkeysForEachMaker()
{
    QFETCH(int, maker);
    QFETCH(QByteArray, on);
    QFETCH(QByteArray, off);
    const auto m = manufacturersType_t(maker);

    clientPtt ptt;
    ptt.command(m, &a, &radio1, on, 0);
    const QList<clientPtt::Unkey> unkey = ptt.takeClient(&a);
    QCOMPARE(int(unkey.size()), 1);
    QCOMPARE(unkey.first().radio, static_cast<const void *>(&radio1));
    QCOMPARE(unkey.first().command.toHex(), off.toHex());
    QVERIFY(ptt.isEmpty());

    // The command we would send is also understood as an unkey.
    ptt.command(m, &a, &radio1, on, 0);
    ptt.command(m, &a, &radio1, off, 0);
    QVERIFY(ptt.isEmpty());
}

void ClientPttTest::ignoresOtherCommands_data()
{
    QTest::addColumn<int>("maker");
    QTest::addColumn<QByteArray>("data");

    QTest::newRow("icom query") << int(manufIcom) << QByteArray::fromHex("fefe94e01c00fd");
    QTest::newRow("icom tuner") << int(manufIcom) << QByteArray::fromHex("fefe94e01c0101fd");
    QTest::newRow("kenwood tuner") << int(manufKenwood) << QByteArray("AC111;");
    QTest::newRow("kenwood frequency") << int(manufKenwood) << QByteArray("FA00014074000;");
    QTest::newRow("yaesu query") << int(manufYaesu) << QByteArray("TX;");
    QTest::newRow("yaesu MOX query") << int(manufYaesu) << QByteArray("MX;");
    QTest::newRow("empty") << int(manufYaesu) << QByteArray();
}

void ClientPttTest::ignoresOtherCommands()
{
    QFETCH(int, maker);
    QFETCH(QByteArray, data);
    clientPtt ptt;
    ptt.command(manufacturersType_t(maker), &a, &radio1, data, 0);
    QVERIFY(ptt.isEmpty());
}

void ClientPttTest::onlyTheKeyingClientMatters()
{
    clientPtt ptt;
    ptt.command(manufYaesu, &a, &radio1, "TX1;", 0);
    QVERIFY(ptt.takeClient(&b).isEmpty());
    // Another client may unkey, and then there is nothing left to do.
    ptt.command(manufYaesu, &b, &radio1, "TX0;", 0);
    QVERIFY(ptt.takeClient(&a).isEmpty());
}

void ClientPttTest::anotherClientTakesOver()
{
    clientPtt ptt;
    ptt.command(manufKenwood, &a, &radio1, "TX;", 0);
    ptt.command(manufKenwood, &b, &radio1, "TX;", 0);
    QVERIFY(ptt.takeClient(&a).isEmpty());
    QCOMPARE(int(ptt.takeClient(&b).size()), 1);
}

void ClientPttTest::radiosAreSeparate()
{
    clientPtt ptt;
    ptt.command(manufYaesu, &a, &radio1, "TX1;", 0);
    ptt.command(manufYaesu, &b, &radio2, "TX1;", 0);
    ptt.command(manufYaesu, &b, &radio2, "TX0;", 0);
    const QList<clientPtt::Unkey> unkey = ptt.takeAll();
    QCOMPARE(int(unkey.size()), 1);
    QCOMPARE(unkey.first().radio, static_cast<const void *>(&radio1));
}

void ClientPttTest::yaesuControlsAreSeparate()
{
    clientPtt ptt;
    ptt.command(manufYaesu, &a, &radio1, "MX1;TX1;TX0;", 0);
    const QList<clientPtt::Unkey> unkey = ptt.takeClient(&a);
    QCOMPARE(int(unkey.size()), 1);
    QCOMPARE(unkey.first().command, QByteArray("MX0;"));
}

void ClientPttTest::silentClientIsLost()
{
    clientPtt ptt;
    ptt.command(manufYaesu, &a, &radio1, "TX1;", 1000);
    ptt.heard(&a, 60000);
    ptt.heard(&b, 64000);
    QVERIFY(ptt.takeLost(60000 + clientPtt::lostClientMs - 1).isEmpty());
    QCOMPARE(int(ptt.takeLost(60000 + clientPtt::lostClientMs).size()), 1);
    QVERIFY(ptt.isEmpty());
}

void ClientPttTest::repeatedKeyingIsNotAHeartbeatReset()
{
    clientPtt ptt;
    ptt.command(manufKenwood, &a, &radio1, "TX;", 0);
    ptt.heard(&a, clientPtt::provenSenderMs);
    ptt.command(manufKenwood, &a, &radio1, "TX;", clientPtt::provenSenderMs);
    QCOMPARE(int(ptt.takeLost(clientPtt::provenSenderMs + clientPtt::lostClientMs).size()), 1);
}

void ClientPttTest::kenwoodLimitNeedsARegularSender()
{
    clientPtt ptt;
    // Keys the radio and then has nothing more to say.
    ptt.command(manufKenwood, &a, &radio1, "TX;", 0);
    ptt.heard(&a, 100);
    QVERIFY(ptt.takeLost(600000).isEmpty());
    // It is still unkeyed when the connection ends.
    QCOMPARE(int(ptt.takeClient(&a).size()), 1);
}

int runClientPttTests(int argc, char **argv)
{
    ClientPttTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_clientptt.moc"
