#include "lancodecs.h"

#include <QtTest>

class LanCodecsTest : public QObject
{
    Q_OBJECT

private slots:
    void oemCodecsComeFirst();
    void kenwoodCodecs();
    void yaesuHasNo8BitPcm();
    void sanitizeReplacesUnsupported();
    void sanitizeKenwoodTxFollowsRx();
    void kenwoodVoipModes();
    void kenwoodJitterBuffer();
    void radioCodecsHaveKeys();
    void unknownKeys();
    void channels();
};

void LanCodecsTest::oemCodecsComeFirst()
{
    for (manufacturersType_t manufacturer : {manufIcom, manufKenwood, manufYaesu}) {
        for (bool tx : {false, true}) {
            bool seenServerOnly = false;
            for (const lanCodecInfo &info : lanCodecs(manufacturer, tx)) {
                if (!info.oem)
                    seenServerOnly = true;
                else
                    QVERIFY2(!seenServerOnly, "an OEM codec is listed after a wfview server codec");
            }
        }
    }
}

void LanCodecsTest::kenwoodCodecs()
{
    const QList<lanCodecInfo> codecs = lanCodecs(manufKenwood, false);
    QCOMPARE(codecs.size(), 3);
    QCOMPARE(codecs.at(0).codec, lanCodecPcm16Bit1ch);
    QVERIFY(codecs.at(0).oem);
    QCOMPARE(codecs.at(1).codec, lanCodecAdpcm1ch);
    QVERIFY(codecs.at(1).oem);
    QCOMPARE(codecs.at(2).codec, lanCodecOpus1ch);
    QVERIFY(!codecs.at(2).oem);
    QVERIFY(!lanCodecSupported(manufKenwood, lanCodecULaw1ch, false));
}

void LanCodecsTest::yaesuHasNo8BitPcm()
{
    QVERIFY(!lanCodecSupported(manufYaesu, lanCodecPcm8Bit1ch, false));
    QVERIFY(!lanCodecSupported(manufYaesu, lanCodecPcm8Bit2ch, false));
    QVERIFY(!lanCodecSupported(manufYaesu, lanCodecPcm8Bit1ch, true));
    QVERIFY(lanCodecSupported(manufYaesu, lanCodecAdpcm1ch, false));
    QVERIFY(lanCodecSupported(manufIcom, lanCodecPcm8Bit2ch, false));
}

void LanCodecsTest::sanitizeReplacesUnsupported()
{
    quint8 rx = lanCodecPcm8Bit2ch;
    quint8 tx = lanCodecOpus2ch; // TX is mono only.
    QVERIFY(lanSanitizeCodecs(manufYaesu, &rx, &tx));
    QCOMPARE(rx, lanCodecDefault);
    QCOMPARE(tx, lanCodecDefault);

    rx = lanCodecOpus2ch;
    tx = lanCodecAdpcm1ch;
    QVERIFY(!lanSanitizeCodecs(manufIcom, &rx, &tx));
    QCOMPARE(rx, lanCodecOpus2ch);
    QCOMPARE(tx, lanCodecAdpcm1ch);
}

void LanCodecsTest::sanitizeKenwoodTxFollowsRx()
{
    quint8 rx = lanCodecAdpcm1ch;
    quint8 tx = lanCodecPcm16Bit1ch;
    QVERIFY(lanSanitizeCodecs(manufKenwood, &rx, &tx));
    QCOMPARE(rx, lanCodecAdpcm1ch);
    QCOMPARE(tx, lanCodecAdpcm1ch);

    rx = lanCodecOpus2ch;
    tx = lanCodecOpus1ch;
    QVERIFY(lanSanitizeCodecs(manufKenwood, &rx, &tx));
    QCOMPARE(rx, lanCodecDefault);
    QCOMPARE(tx, lanCodecDefault);
}

void LanCodecsTest::kenwoodVoipModes()
{
    QCOMPARE(kenwoodVoipModeForCodec(lanCodecPcm16Bit1ch), quint8(1));
    QCOMPARE(kenwoodVoipModeForCodec(lanCodecAdpcm1ch), quint8(2));
    QCOMPARE(kenwoodVoipModeForCodec(lanCodecOpus1ch), quint8(3));
    QCOMPARE(kenwoodVoipModeForCodec(lanCodecULaw1ch), quint8(1));
}

void LanCodecsTest::kenwoodJitterBuffer()
{
    QCOMPARE(kenwoodJitterBufferForLatency(30), quint8(4));
    QCOMPARE(kenwoodJitterBufferForLatency(80), quint8(4));
    QCOMPARE(kenwoodJitterBufferForLatency(81), quint8(10));
    QCOMPARE(kenwoodJitterBufferForLatency(200), quint8(10));
    QCOMPARE(kenwoodJitterBufferForLatency(500), quint8(25));
    QCOMPARE(kenwoodJitterBufferForLatency(501), quint8(40));
    QCOMPARE(kenwoodJitterBufferForLatency(1000), quint8(40));
}

// Every format an Icom offers can be named in wfserver's settings file.
void LanCodecsTest::radioCodecsHaveKeys()
{
    for (bool tx : {false, true}) {
        const QList<lanCodecInfo> codecs = lanRadioCodecs(manufIcom, tx);
        QCOMPARE(codecs.size(), tx ? 3 : 6);
        for (const lanCodecInfo &info : codecs) {
            QVERIFY(info.oem);
            QVERIFY(!lanCodecKey(info.codec).isEmpty());
            QCOMPARE(lanCodecFromKey(lanCodecKey(info.codec)), info.codec);
            QCOMPARE(lanCodecKey(info.codec).endsWith(QLatin1String("-2ch")), lanCodecChannels(info.codec) == 2);
            if (tx)
                QCOMPARE(lanCodecChannels(info.codec), 1);
        }
    }
}

void LanCodecsTest::unknownKeys()
{
    QCOMPARE(lanCodecFromKey(QStringLiteral(" PCM16-2CH ")), lanCodecPcm16Bit2ch);
    QCOMPARE(lanCodecFromKey(QString()), quint8(0));
    QCOMPARE(lanCodecFromKey(QStringLiteral("opus")), quint8(0));
    QVERIFY(lanCodecKey(lanCodecOpus1ch).isEmpty());
}

void LanCodecsTest::channels()
{
    QCOMPARE(lanCodecChannels(lanCodecPcm16Bit1ch), 1);
    QCOMPARE(lanCodecChannels(lanCodecAdpcm1ch), 1);
    QCOMPARE(lanCodecChannels(lanCodecPcm16Bit2ch), 2);
    QCOMPARE(lanCodecChannels(lanCodecULaw2ch), 2);
    QCOMPARE(lanCodecChannels(lanCodecOpus2ch), 2);
}

int runLanCodecsTests(int argc, char **argv)
{
    LanCodecsTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_lancodecs.moc"
