#include <QTemporaryDir>
#include <QtTest>

#include "serveprotocol.h"

class ServeProtocolTest : public QObject
{
    Q_OBJECT

private slots:
    void readsSetting_data();
    void readsSetting();
};

void ServeProtocolTest::readsSetting_data()
{
    QTest::addColumn<QString>("value");      // empty: no ServeProtocol in the file
    QTest::addColumn<bool>("oldWfShare");
    QTest::addColumn<bool>("oldDirect");
    QTest::addColumn<QString>("expected");
    QTest::addColumn<bool>("known");

    QTest::newRow("native") << "native" << false << false << "native" << true;
    QTest::newRow("wfshare") << "wfshare" << false << false << "wfshare" << true;
    QTest::newRow("direct") << " WfShare-Direct " << false << false << "wfshare-direct" << true;
    QTest::newRow("setting beats old switches") << "native" << true << true << "native" << true;
    QTest::newRow("old file, native only") << "" << false << false << "native" << false;
    QTest::newRow("old file, relay") << "" << true << false << "wfshare" << false;
    QTest::newRow("old file, direct") << "" << false << true << "wfshare-direct" << false;
    QTest::newRow("old file, both: direct won") << "" << true << true << "wfshare-direct" << false;
    QTest::newRow("typing error") << "wfshrae" << true << false << "wfshare" << false;
}

void ServeProtocolTest::readsSetting()
{
    QFETCH(QString, value);
    QFETCH(bool, oldWfShare);
    QFETCH(bool, oldDirect);
    QFETCH(QString, expected);
    QFETCH(bool, known);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QSettings settings(dir.filePath(QStringLiteral("test.ini")), QSettings::IniFormat);
    settings.beginGroup(QStringLiteral("Server"));
    settings.setValue(QStringLiteral("ServerEnabled"), true);
    if (!value.isEmpty())
        settings.setValue(QStringLiteral("ServeProtocol"), value);
    if (oldWfShare)
        settings.setValue(QStringLiteral("WfShareEnabled"), true);
    if (oldDirect)
        settings.setValue(QStringLiteral("WfShareDirectEnabled"), true);

    bool wasKnown = !known;
    QCOMPARE(serveProtocol::key(serveProtocol::read(settings, &wasKnown)), expected);
    QCOMPARE(wasKnown, known);
}

int runServeProtocolTests(int argc, char **argv)
{
    ServeProtocolTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_serveprotocol.moc"
