#include "g711.h"

#include <QtTest>

class G711Test : public QObject
{
    Q_OBJECT

private slots:
    void encodesKnownValues();
    void roundTripsWithinStepSize();
    void decodesEveryByteBack();
};

// Values from the classic Sun g711.c reference implementation, which the
// encoder matches exactly for every 16-bit input.
void G711Test::encodesKnownValues()
{
    QCOMPARE(g711::linearToULaw(0), quint8(0xFF));
    QCOMPARE(g711::linearToULaw(-1), quint8(0x7E));
    QCOMPARE(g711::linearToULaw(1000), quint8(0xCE));
    QCOMPARE(g711::linearToULaw(-1000), quint8(0x4E));
    QCOMPARE(g711::linearToULaw(32767), quint8(0x80));
    QCOMPARE(g711::linearToULaw(-32768), quint8(0x00));

    QCOMPARE(g711::uLawToLinear(0xFF), qint16(0));
    QCOMPARE(g711::uLawToLinear(0x80), qint16(32124));
    QCOMPARE(g711::uLawToLinear(0x00), qint16(-32124));
    QCOMPARE(g711::uLawToLinear(0x7F), qint16(0));
}

// Each decoded value stays within one step of its segment of the input
// (plus the 2 bits the encoder drops), so quiet sounds stay quiet and the
// level is preserved.
void G711Test::roundTripsWithinStepSize()
{
    for (int s = -32768; s <= 32767; ++s) {
        const int back = g711::uLawToLinear(g711::linearToULaw(qint16(s)));
        const int clipped = qBound(-32635, s, 32635);
        const int magnitude = qAbs(clipped) + 0x84;
        int seg = 0;
        while (seg < 7 && magnitude > (0x100 << seg) - 1)
            ++seg;
        const int tolerance = (8 << seg) + 4;
        if (qAbs(back - clipped) > tolerance)
            QFAIL(qPrintable(QStringLiteral("%1 decoded as %2").arg(s).arg(back)));
    }
}

void G711Test::decodesEveryByteBack()
{
    // Every code except negative zero (0x7F, which decodes like 0xFF)
    // re-encodes to itself.
    for (int b = 0; b < 256; ++b) {
        if (b == 0x7F)
            continue;
        QCOMPARE(int(g711::linearToULaw(g711::uLawToLinear(quint8(b)))), b);
    }
}

int runG711Tests(int argc, char **argv)
{
    G711Test test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_g711.moc"
