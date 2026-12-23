#include "icomptt.h"

#include <QtTest>

using icomPtt::Kind;

class IcomPttTest : public QObject
{
    Q_OBJECT

private slots:
    void parsesFrames_data();
    void parsesFrames();
    void buildsReplies();
};

void IcomPttTest::parsesFrames_data()
{
    QTest::addColumn<QByteArray>("hex");
    QTest::addColumn<int>("kind");

    QTest::newRow("query") << QByteArray("fefe58e01c00fd") << int(Kind::Query);
    QTest::newRow("on") << QByteArray("fefe58e01c0001fd") << int(Kind::On);
    QTest::newRow("off") << QByteArray("fefe58e01c0000fd") << int(Kind::Off);
    QTest::newRow("command 29 on") << QByteArray("fefe98e029001c0001fd") << int(Kind::On);
    QTest::newRow("command 29 query") << QByteArray("fefe98e029011c00fd") << int(Kind::Query);
    // Same ending, other commands.
    QTest::newRow("tuner") << QByteArray("fefe94e01c0101fd") << int(Kind::None);
    QTest::newRow("setting") << QByteArray("fefe94e01a051c0001fd") << int(Kind::None);
    QTest::newRow("ok") << QByteArray("fefee094fbfd") << int(Kind::None);
    QTest::newRow("cut short") << QByteArray("fefe58e01c00") << int(Kind::None);
    QTest::newRow("empty") << QByteArray() << int(Kind::None);
}

void IcomPttTest::parsesFrames()
{
    QFETCH(QByteArray, hex);
    QFETCH(int, kind);
    QCOMPARE(int(icomPtt::parseFrame(QByteArray::fromHex(hex))), kind);
}

void IcomPttTest::buildsReplies()
{
    const QByteArray query = QByteArray::fromHex("fefe58e01c00fd");
    QCOMPARE(icomPtt::statusReply(query, true).toHex(), QByteArray("fefee0581c0001fd"));
    QCOMPARE(icomPtt::statusReply(query, false).toHex(), QByteArray("fefee0581c0000fd"));
    QCOMPARE(icomPtt::reply(query, QByteArray(1, char(0xfb))).toHex(), QByteArray("fefee058fbfd"));
}

int runIcomPttTests(int argc, char **argv)
{
    IcomPttTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_icomptt.moc"
