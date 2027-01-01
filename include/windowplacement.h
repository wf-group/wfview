#pragma once

#include <QList>
#include <QPoint>
#include <QRect>
#include <QString>

// Finds the screen a saved window position belongs to. Kept free of QScreen so
// that it can be tested without any displays.
namespace WindowPlacement
{

struct Screen
{
    QString name;
    QRect geometry;
    QRect available;
};

// The screen a window was on when its position was saved. The number alone is
// not enough, as the system can renumber screens when one is plugged in.
struct SavedScreen
{
    QString name;
    int number = -1;
    QPoint origin;
};

struct Placement
{
    int screen = -1;    // -1 if the window would not be on any screen
    QRect rect;
    bool moved = false; // The saved screen is now elsewhere on the desktop
};

// The screen showing the largest part of rect, or -1.
inline int screenForRect(const QList<Screen>& screens, const QRect& rect)
{
    int best = -1;
    qint64 bestArea = 0;
    for (int i = 0; i < screens.size(); ++i)
    {
        const QRect shared = screens.at(i).geometry.intersected(rect);
        const qint64 area = shared.isEmpty() ? 0 : qint64(shared.width()) * shared.height();
        if (area > bestArea)
        {
            best = i;
            bestArea = area;
        }
    }
    return best;
}

// The saved screen's current index, or -1 if it is not connected. Identical
// monitors can share a name, so prefer one in the same place, then the same number.
inline int findSavedScreen(const QList<Screen>& screens, const SavedScreen& saved)
{
    if (saved.name.isEmpty())
        return -1;

    int found = -1;
    for (int i = 0; i < screens.size(); ++i)
    {
        if (screens.at(i).name != saved.name)
            continue;
        if (screens.at(i).geometry.topLeft() == saved.origin)
            return i;
        if (found < 0 || i == saved.number)
            found = i;
    }
    return found;
}

// Follows the saved screen if it has moved, e.g. because the primary screen was
// changed. Without a saved screen the position is used as it is.
inline Placement place(const QList<Screen>& screens, const SavedScreen& saved, const QRect& rect)
{
    Placement result;
    result.rect = rect;
    result.screen = findSavedScreen(screens, saved);
    if (result.screen < 0)
    {
        result.screen = screenForRect(screens, rect);
        return result;
    }

    const QPoint offset = screens.at(result.screen).geometry.topLeft() - saved.origin;
    result.rect.translate(offset);
    result.moved = !offset.isNull();
    return result;
}

// Moves rect inside area, keeping its top left corner visible if it is too large.
inline QRect movedInside(const QRect& rect, const QRect& area)
{
    QRect result = rect;
    result.moveLeft(qMax(area.left(), qMin(rect.left(), area.right() - rect.width() + 1)));
    result.moveTop(qMax(area.top(), qMin(rect.top(), area.bottom() - rect.height() + 1)));
    return result;
}

inline QRect centredIn(const QSize& size, const QRect& area)
{
    return QRect(QPoint(area.x() + (area.width() - size.width()) / 2,
                        area.y() + (area.height() - size.height()) / 2), size);
}

} // namespace WindowPlacement
