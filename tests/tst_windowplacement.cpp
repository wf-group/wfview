#include "windowplacement.h"

#include <QtTest>

using namespace WindowPlacement;

class WindowPlacementTest : public QObject
{
    Q_OBJECT

    static Screen screen(const QString& name, int x, int y, int w, int h)
    {
        return Screen{name, QRect(x, y, w, h), QRect(x, y, w, h - 40)};
    }

private slots:
    void oldSettingsUseLargestOverlap()
    {
        const QList<Screen> screens{screen("A", 0, 0, 1920, 1080), screen("B", 1920, 0, 2560, 1440)};
        const QRect rect(1910, 100, 1000, 700);
        const Placement p = place(screens, SavedScreen(), rect);
        QCOMPARE(p.screen, 1);
        QCOMPARE(p.rect, rect);
        QVERIFY(!p.moved);
    }

    void unchangedLayoutKeepsPosition()
    {
        const QList<Screen> screens{screen("A", 0, 0, 1920, 1080), screen("B", -2560, 0, 2560, 1440)};
        const QRect rect(-2000, 100, 1000, 700);
        const Placement p = place(screens, SavedScreen{"B", 1, QPoint(-2560, 0)}, rect);
        QCOMPARE(p.screen, 1);
        QCOMPARE(p.rect, rect);
        QVERIFY(!p.moved);
    }

    void followsMovedScreen()
    {
        // B was to the right and number 1, and is now the primary screen
        const QList<Screen> screens{screen("B", 0, 0, 2560, 1440), screen("A", -1920, 0, 1920, 1080)};
        const Placement p = place(screens, SavedScreen{"B", 1, QPoint(1920, 0)}, QRect(2020, 100, 1000, 700));
        QCOMPARE(p.screen, 0);
        QCOMPARE(p.rect, QRect(100, 100, 1000, 700));
        QVERIFY(p.moved);
    }

    void identicalNames()
    {
        const QList<Screen> screens{screen("M", 0, 0, 1920, 1080), screen("M", 1920, 0, 1920, 1080)};
        // Same place wins over same number
        QCOMPARE(findSavedScreen(screens, SavedScreen{"M", 0, QPoint(1920, 0)}), 1);
        QCOMPARE(findSavedScreen(screens, SavedScreen{"M", 1, QPoint(0, 1080)}), 1);
        QCOMPARE(findSavedScreen(screens, SavedScreen{"M", 5, QPoint(0, 1080)}), 0);
    }

    void missingScreen()
    {
        const QList<Screen> screens{screen("A", 0, 0, 1920, 1080)};
        const SavedScreen saved{"B", 1, QPoint(1920, 0)};
        QCOMPARE(place(screens, saved, QRect(2000, 100, 1000, 700)).screen, -1);
        QCOMPARE(place(screens, saved, QRect(1000, 100, 1000, 700)).screen, 0);
        QCOMPARE(place({}, saved, QRect(0, 0, 100, 100)).screen, -1);
    }

    void insideAndCentred()
    {
        const QRect area(1920, 0, 1000, 800);
        QCOMPARE(movedInside(QRect(2800, 700, 400, 300), area), QRect(2520, 500, 400, 300));
        QCOMPARE(movedInside(QRect(1800, -50, 400, 300), area), QRect(1920, 0, 400, 300));
        QCOMPARE(movedInside(QRect(2000, 50, 1200, 900), area), QRect(1920, 0, 1200, 900));
        QCOMPARE(centredIn(QSize(400, 300), area), QRect(2220, 250, 400, 300));
    }
};

int runWindowPlacementTests(int argc, char **argv)
{
    WindowPlacementTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_windowplacement.moc"
