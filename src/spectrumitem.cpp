// SpectrumItem.cpp
#include <cmath>
#include <iterator>
#include <limits>
#include "spectrumitem.h"
#include "ReceiverController.h"

namespace
{
// Transmit marker colour, matching the red TX indication used on radios' own displays.
const QColor txLineColor(255, 64, 64);
}

SpectrumItem::SpectrumItem()
{
    setFlag(ItemHasContents, true);

    // allow mouse events
    setAcceptedMouseButtons(Qt::LeftButton | Qt::RightButton);
    setAcceptHoverEvents(true);
    setFlag(QQuickItem::ItemHasContents, true);
    qInfo() << "Creating new SpectrumItem()";
}

void SpectrumItem::setColors(const colorPrefsType &c)
{

    qInfo() << "Setting new color preset to spectrum" << c.presetNum << c.presetName;
    colors = c;
    emit colorsChanged();
    update();
}

// grid/scale configuration
void SpectrumItem::setFloor (uchar v)
{
    if (floor == v) return;
    floor = v;
    clearPeaks();   // underlay was accumulated against the old scale
    emit scaleChanged();
    update();
}

void SpectrumItem::setCeiling(uchar v)
{
    if (ceiling == v) return;
    ceiling = v;
    clearPeaks();   // underlay was accumulated against the old scale
    emit scaleChanged();
    update();
}

void SpectrumItem::setGridStep(uchar v)
{
    if (gridStep == v) return;
    gridStep = v;
    emit scaleChanged();
    update();
}

void SpectrumItem::setDbPerDN(double v)
{
    if (qFuzzyCompare(dbPerDN, v)) return;
    dbPerDN = v;
    emit scaleChanged();
    update();
}

void SpectrumItem::setAmpMax(int v)
{
    if (ampMax == v) return;
    ampMax = v;
    emit scaleChanged();
    update();
}

void SpectrumItem::setZeroDbAtBottom(bool v)
{
    if (zeroDbAtBottom == v) return;
    zeroDbAtBottom = v;
    emit scaleChanged();
    update();
}

// center marker
void SpectrumItem::setCenter(quint64 x)
{
    double v = double(x / 1000000.0);
    if (qFuzzyCompare(center, v)) return;
    center = v;
    emit centerChanged();
    update();
}

void SpectrumItem::setTxFrequency(quint64 x)
{
    const double v = double(x / 1000000.0);
    if (qFuzzyCompare(txFrequency + 1.0, v + 1.0))
        return;
    txFrequency = v;
    emit txFrequencyChanged();
    update();
}

// passband
void SpectrumItem::setPassbandLow(double x)
{
    if (qFuzzyCompare(passbandLow, x)) return;
    passbandLow = x;
    emit passbandChanged();
    update();
}

void SpectrumItem::setPassbandHigh(double x)
{
    if (qFuzzyCompare(passbandHigh, x)) return;
    passbandHigh = x;
    emit passbandChanged();
    update();
}

void SpectrumItem::setPbtLow(qreal x)
{
    if (qFuzzyCompare(pbtLow, x)) return;
    pbtLow = x;
    emit pbtChanged();
    update();
}

void SpectrumItem::setPbtHigh(qreal x)
{
    if (qFuzzyCompare(pbtHigh, x)) return;
    pbtHigh = x;
    emit pbtChanged();
    update();
}

// peak decay
void SpectrumItem::setPeakDecay(int d)
{
    if (decay != d)
    {
        decay = d;
        emit peakDecayChanged();
    }
}

void SpectrumItem::setUnderlayMode(int mode)
{
    underlay_t m = static_cast<underlay_t>(qBound(0, mode, 2));
    if (m_underlayMode == m) return;
    m_underlayMode = m;
    peaks.fill(0);
    m_historyCount = 0;
    m_historyWriteIndex = 0;
    emit underlayModeChanged();
    update();
}

void SpectrumItem::setUnderlayBufferSize(int size)
{
    size = qBound(2, size, HISTORY_CAPACITY);
    if (m_underlayBufferSize == size) return;
    m_underlayBufferSize = size;
    emit underlayBufferSizeChanged();
    update();
}

void SpectrumItem::setOverflow(bool on)
{
    if (overflow == on) return;
    overflow = on;
    emit overflowChanged();
    update();
}

void SpectrumItem::setScopeOutOfRange(bool on)
{
    if (outOfRange == on) return;
    outOfRange = on;
    emit outOfRangeChanged();
    update();
}


double SpectrumItem::xToFreq(qreal x) const
{
    if (endFreq <= startFreq || width() <= 0.0)
        return startFreq;

    double t = double(x) / double(width()); // 0..1
    if (t < 0.0) t = 0.0;
    if (t > 1.0) t = 1.0;

    return startFreq + t * (endFreq - startFreq);
}

double SpectrumItem::freqToX(double freqMHz) const
{
    if (endFreq <= startFreq)
        return 0.0;

    return ((freqMHz - startFreq) / (endFreq - startFreq)) * width();
}

SpectrumItem::PassbandDrag SpectrumItem::passbandDragHit(qreal x) const
{
    if (!passbandAdjustable)
        return PassbandDrag::None;
    if (passbandLow <= 0.0 || passbandHigh <= passbandLow || endFreq <= startFreq)
        return PassbandDrag::None;

    const double lowX = freqToX(passbandLow);
    const double highX = freqToX(passbandHigh);
    const double edgeTolerance = 8.0;
    const bool nearLow = qAbs(x - lowX) <= edgeTolerance;
    const bool nearHigh = qAbs(x - highX) <= edgeTolerance;

    if (nearLow && nearHigh)
        return qAbs(x - lowX) <= qAbs(x - highX) ? PassbandDrag::LowEdge : PassbandDrag::HighEdge;
    if (nearLow)
        return PassbandDrag::LowEdge;
    if (nearHigh)
        return PassbandDrag::HighEdge;
    return PassbandDrag::None;
}

SpectrumItem::PassbandDrag SpectrumItem::pbtDragHit(qreal x) const
{
    if (endFreq <= startFreq)
        return PassbandDrag::None;

    const bool havePbtOverlay = pbtLow > 0.0 && pbtHigh > pbtLow;
    const double lowX = freqToX(havePbtOverlay ? pbtLow : passbandLow);
    const double highX = freqToX(havePbtOverlay ? pbtHigh : passbandHigh);
    if (qFuzzyCompare(lowX, highX))
        return PassbandDrag::None;

    const double edgeTolerance = 8.0;
    const bool nearLow = qAbs(x - lowX) <= edgeTolerance;
    const bool nearHigh = qAbs(x - highX) <= edgeTolerance;

    if (nearLow && nearHigh)
        return qAbs(x - lowX) <= qAbs(x - highX) ? PassbandDrag::PbtLowEdge : PassbandDrag::PbtHighEdge;
    if (nearLow)
        return PassbandDrag::PbtLowEdge;
    if (nearHigh)
        return PassbandDrag::PbtHighEdge;

    if (x >= qMin(lowX, highX) && x <= qMax(lowX, highX))
        return PassbandDrag::PbtMove;

    return PassbandDrag::None;
}

bool SpectrumItem::passbandContains(qreal x) const
{
    if (passbandLow <= 0.0 || passbandHigh <= passbandLow || endFreq <= startFreq)
        return false;

    const double lowX = freqToX(passbandLow);
    const double highX = freqToX(passbandHigh);
    return x >= qMin(lowX, highX) && x <= qMax(lowX, highX);
}

void SpectrumItem::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton && event->button() != Qt::RightButton) {
        event->ignore();
        return;
    }

    // Double-click: start a tuning drag and emit first tune
#if (QT_VERSION < QT_VERSION_CHECK(6,0,0))
    const qreal x = event->pos().x();
#else
    const qreal x = event->position().x();
#endif

    if (event->button() == Qt::RightButton) {
        if (passbandContains(x)) {
            emit pbtResetRequested();
            event->accept();
        } else {
            event->ignore();
        }
        return;
    }

    const double f = xToFreq(x);

    dragActive      = false;

    emit tuneRequested(f);   // "false" = initial double-click, not drag yet
    event->accept();
}

void SpectrumItem::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton) {
        if (event->button() == Qt::RightButton) {
#if (QT_VERSION < QT_VERSION_CHECK(6,0,0))
            QPointF pos = event->pos();
#else
            QPointF pos = event->position();
#endif
            passbandDrag = pbtDragHit(pos.x());
            if (passbandDrag != PassbandDrag::None) {
                dragActive = false;
                pbtDragStartFreq = xToFreq(pos.x());
                pbtDragLastDelta = 0.0;
                event->accept();
                return;
            }
        }
        event->ignore();
        return;
    }

#if (QT_VERSION < QT_VERSION_CHECK(6,0,0))
    QPointF pos = event->pos();
#else
    QPointF pos = event->position();
#endif


    const SpotLayout *hit = nullptr;

    for (const SpotLayout &layout : std::as_const(spotLayouts)) {
        if (layout.rect.contains(pos)) {
            hit = &layout;
            emit spotTuneRequested(hit->spot.frequency);
            event->accept();
            return;
        }
    }

    passbandDrag = passbandDragHit(pos.x());
    if (passbandDrag != PassbandDrag::None) {
        dragActive = false;
        passbandDragFixedEdge = passbandDrag == PassbandDrag::LowEdge ? passbandHigh : passbandLow;
        lastPassbandResizeFreq = xToFreq(pos.x());
        event->accept();
        return;
    }


    const double f = xToFreq(pos.x());
    lastTuneFreq = f;
    dragActive = true;

    event->accept();
}

void SpectrumItem::mouseMoveEvent(QMouseEvent *event)
{
    if (passbandDrag != PassbandDrag::None) {
        if (passbandDrag == PassbandDrag::PbtLowEdge ||
            passbandDrag == PassbandDrag::PbtHighEdge ||
            passbandDrag == PassbandDrag::PbtMove) {
            if (!(event->buttons() & Qt::RightButton)) {
                passbandDrag = PassbandDrag::None;
                return;
            }

#if (QT_VERSION < QT_VERSION_CHECK(6,0,0))
            const qreal x = event->pos().x();
#else
            const qreal x = event->position().x();
#endif
            const double delta = xToFreq(x) - pbtDragStartFreq;
            const double incremental = delta - pbtDragLastDelta;
            const double minStepHz = 50.0;
            if (qAbs(incremental) * 1e6 < minStepHz)
                return;

            pbtDragLastDelta = delta;
            int action = 2;
            if (passbandDrag == PassbandDrag::PbtLowEdge)
                action = 0;
            else if (passbandDrag == PassbandDrag::PbtHighEdge)
                action = 1;
            emit pbtDragRequested(action, incremental);
            event->accept();
            return;
        }

        if (!(event->buttons() & Qt::LeftButton)) {
            passbandDrag = PassbandDrag::None;
            return;
        }

#if (QT_VERSION < QT_VERSION_CHECK(6,0,0))
        const qreal x = event->pos().x();
#else
        const qreal x = event->position().x();
#endif
        const double f = xToFreq(x);
        const double minStepHz = 50.0;
        if (qAbs(f - lastPassbandResizeFreq) * 1e6 < minStepHz)
            return;

        lastPassbandResizeFreq = f;
        if (passbandDrag == PassbandDrag::LowEdge)
            emit passbandResizeRequested(qMin(f, passbandDragFixedEdge), qMax(f, passbandDragFixedEdge));
        else
            emit passbandResizeRequested(qMin(passbandDragFixedEdge, f), qMax(passbandDragFixedEdge, f));

        event->accept();
        return;
    }

    if (!dragActive)
        return;

    if (!(event->buttons() & Qt::LeftButton)) {
        // button released but we didn't get release event for some reason
        dragActive = false;
        return;
    }
#if (QT_VERSION < QT_VERSION_CHECK(6,0,0))
    const qreal x = event->pos().x();
#else
    const qreal x = event->position().x();
#endif

    const double f = xToFreq(x);

    const double minStepHz = 10.0; // tune step threshold
    if (qAbs(f - lastTuneFreq) * 1e6 < minStepHz)
        return;

    lastTuneFreq = f;
    emit tuneRequested(f); // drag update
    event->accept();
}

void SpectrumItem::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton && event->button() != Qt::RightButton) {
        event->ignore();
        return;
    }

    dragActive = false;
    passbandDrag = PassbandDrag::None;
    event->accept();
}

void SpectrumItem::hoverMoveEvent(QHoverEvent *event)
{
#if (QT_VERSION < QT_VERSION_CHECK(6,0,0))
    QPointF pos = event->pos();
#else
    QPointF pos = event->position();
#endif
    const SpotLayout *hit = nullptr;

    if (!spotLayouts.isEmpty()) {
        for (const auto &layout : std::as_const(spotLayouts)) {
            if (layout.rect.contains(pos)) {
                hit = &layout;
                break;
            }
        }

        if (hit) {
            if (!hoverActive ||
                hit->spot.dxcall != currentHoverSpot.dxcall ||
                hit->spot.frequency != currentHoverSpot.frequency) {

                hoverActive      = true;
                currentHoverSpot = hit->spot;
                currentHoverPos  = hit->rect.center();

                emit hoverSpotChanged(currentHoverSpot, currentHoverPos, true);
            }
        } else if (hoverActive) {
            hoverActive = false;
            emit hoverSpotChanged(currentHoverSpot, currentHoverPos, false);
        }
    }

    const bool edgeHover = passbandDragHit(pos.x()) != PassbandDrag::None;
    const PassbandDrag pbtHover = pbtDragHit(pos.x());
    if (edgeHover || pbtHover == PassbandDrag::PbtLowEdge || pbtHover == PassbandDrag::PbtHighEdge)
        setCursor(Qt::SizeHorCursor);
    else if (pbtHover == PassbandDrag::PbtMove)
        setCursor(Qt::OpenHandCursor);
    else
        unsetCursor();

    event->accept();
}

void SpectrumItem::hoverLeaveEvent(QHoverEvent *event)
{
    Q_UNUSED(event);
    if (hoverActive) {
        hoverActive = false;
        emit hoverSpotChanged(currentHoverSpot, currentHoverPos, false);
    }
    unsetCursor();
}

/*
void SpectrumItem::wheelEvent(QWheelEvent *event)
{

    // Standard: angleDelta is in 1/8 of a degree. 15° per notch -> 120 units.
    const QPoint numDegrees = event->angleDelta() / 8;
    int steps = 0;

    if (!numDegrees.isNull()) {
        steps = numDegrees.y() / 15;   // vertical wheel only
    }

    if (steps != 0) {
        emit wheelTuneRequested(steps, event->modifiers());
        event->accept();
    } else {
        event->ignore();
    }
}
*/

void SpectrumItem::setMaxSpotRows(int rows)
{
    if (rows < 1) rows = 1;
    if (maxSpotRows == rows)
        return;

    maxSpotRows = rows;
    ++spotsVersion;
    emit spotsChanged();
    update();
}

void SpectrumItem::setPassbandAdjustable(bool enable)
{
    if (passbandAdjustable == enable)
        return;
    passbandAdjustable = enable;
    emit passbandAdjustableChanged();
}

void SpectrumItem::setSpotFadePercent(int percent)
{
    percent = qBound(0, percent, 100);
    if (spotFadePercent == percent)
        return;

    spotFadePercent = percent;
    ++spotsVersion;
    emit spotsChanged();
    update();
}

void SpectrumItem::setSpots(const QVector<spotData> &newSpots)
{
    spots = newSpots;
    ++spotsVersion;
    emit spotsChanged();
    update();
}

void SpectrumItem::clearSpots()
{
    if (spots.isEmpty())
        return;

    spots.clear();
    ++spotsVersion;
    emit spotsChanged();
    update();
}

void SpectrumItem::setBands(const QVector<bandType> &newBands)
{
    bands = newBands;
    emit bandsChanged();
    update();
}

void SpectrumItem::updateScope(const scopeData &data)
{
    if (!data.valid || data.data.isEmpty())
        return;

    QElapsedTimer timer;
    timer.start();

    const int n = data.data.size();
    if (n <= 1)
        return;

    setScopeOutOfRange(data.oor);

    if (!qFuzzyCompare(startFreq, data.startFreq) ||
        !qFuzzyCompare(endFreq,   data.endFreq)) {
        startFreq = data.startFreq;
        endFreq   = data.endFreq;
        emit freqRangeChanged();
    } else {
        startFreq = data.startFreq;
        endFreq   = data.endFreq;
    }

    if (mags.size() != n) {
        mags.resize(n);
        peaks.resize(n);
        peaks.fill(0);
        m_historyCount = 0;
        m_historyWriteIndex = 0;
    }

    const uchar *raw = reinterpret_cast<const uchar *>(data.data.constData());

    int span = int(ceiling) - int(floor);
    if (span <= 0)
        span = 1;

    for (int i = 0; i < n; ++i) {
        quint8 v = raw[i];
        int vInt = int(v);
        if (vInt < int(floor))
            vInt = int(floor);
        else if (vInt > int(ceiling))
            vInt = int(ceiling);

        int scaled = (vInt - int(floor)) * 255 / span;

        if (scaled < 0)   scaled = 0;
        if (scaled > 255) scaled = 255;

        mags[i] = quint8(scaled);
    }

    switch (m_underlayMode) {
    case underlayPeak:
    {
        // Slider 0-100 maps to decay factor 0.95 (fast) to 0.9999 (slow)
        const double factor = 0.95 + (decay / 100.0) * (0.9999 - 0.95);

        for (int i = 0; i < n; ++i) {
            peaks[i] = quint16(peaks[i] * factor);
        }

        for (int i = 0; i < n; ++i) {
            quint16 mag100 = quint16(mags[i]) * 100;
            if (mag100 > peaks[i])
                peaks[i] = mag100;
        }
        break;
    }
    case underlayAverage:
    {
        // Store current mags into circular history buffer
        if (m_history.size() != HISTORY_CAPACITY) {
            m_history.resize(HISTORY_CAPACITY);
            m_historyCount = 0;
            m_historyWriteIndex = 0;
        }
        m_history[m_historyWriteIndex] = mags;
        m_historyWriteIndex = (m_historyWriteIndex + 1) % HISTORY_CAPACITY;
        if (m_historyCount < HISTORY_CAPACITY)
            ++m_historyCount;

        // Compute average over the requested window
        const int count = qMin(m_underlayBufferSize, m_historyCount);
        if (count > 0) {
            for (int i = 0; i < n; ++i) {
                int sum = 0;
                for (int h = 0; h < count; ++h) {
                    int idx = (m_historyWriteIndex - 1 - h + HISTORY_CAPACITY) % HISTORY_CAPACITY;
                    sum += m_history[idx][i];
                }
                peaks[i] = quint16((sum / count) * 100);
            }
        }
        break;
    }
    case underlayNone:
    default:
        peaks.fill(0);
        break;
    }

    scopeUpdateTimeNs.store(timer.nsecsElapsed(), std::memory_order_relaxed);
    update();
}

static void updateBackgroundNode(QSGGeometryNode *node,
                                 float w, float h,
                                 const QColor &color)
{
    auto *geom = node->geometry();
    Q_ASSERT(geom);
    geom->allocate(4);
    geom->setDrawingMode(QSGGeometry::DrawTriangleStrip);

    auto *v = geom->vertexDataAsPoint2D();
    v[0].set(0, 0);
    v[1].set(0, h);
    v[2].set(w, 0);
    v[3].set(w, h);

    auto *mat = static_cast<QSGFlatColorMaterial *>(node->material());
    Q_ASSERT(mat);
    mat->setColor(color);

    node->markDirty(QSGNode::DirtyGeometry | QSGNode::DirtyMaterial);
}

struct AmpGridLine {
    float  y;    // pixels from the top of the plot
    double db;   // relative dB label for this line
};

// Choose horizontal amplitude grid lines for the visible floor..ceiling range (in DN).
// Lines sit on round dB values relative to zeroDN (the DN that represents 0 dB),
// aiming for 7 or 8 lines. A line that would land very close to the top or bottom
// edge is skipped rather than drawn as a sliver.
static QVector<AmpGridLine> computeAmpGrid(float plotH,
                                           double floorDN, double ceilingDN,
                                           double dbPerDN, double zeroDN,
                                           double *stepOut)
{
    QVector<AmpGridLine> lines;
    *stepOut = 0.0;
    if (plotH <= 0.0f || ceilingDN <= floorDN || dbPerDN <= 0.0)
        return lines;

    const double loDb  = (floorDN   - zeroDN) * dbPerDN;
    const double hiDb  = (ceilingDN - zeroDN) * dbPerDN;
    const double range = hiDb - loDb;

    constexpr double targetLines  = 7.5;
    constexpr double edgeFraction = 0.35;   // of a grid step

    auto build = [&](double step, QVector<AmpGridLine> *out) -> int {
        const double margin = step * edgeFraction;
        int n = 0;
        for (double k = std::ceil((loDb + margin) / step); k * step <= hiDb - margin; k += 1.0) {
            if (out) {
                const double db = k * step;
                const double t  = (db - loDb) / range;   // 0..1 bottom..top
                out->append({float((1.0 - t) * plotH), db});
            }
            ++n;
        }
        return n;
    };

    // Step multipliers, nicest first; niceness breaks ties between equal line counts.
    static const double mults[] = {1.0, 2.0, 5.0, 2.5, 3.0, 4.0, 6.0, 8.0};
    const double mag = std::pow(10.0, std::floor(std::log10(range / targetLines)));

    double bestStep  = 0.0;
    double bestScore = std::numeric_limits<double>::max();
    for (const double m : {mag / 10.0, mag, mag * 10.0}) {
        for (int i = 0; i < int(std::size(mults)); ++i) {
            const double step  = mults[i] * m;
            const double score = std::abs(build(step, nullptr) - targetLines) + i * 0.01;
            if (score < bestScore) {
                bestScore = score;
                bestStep  = step;
            }
        }
    }

    build(bestStep, &lines);
    *stepOut = bestStep;
    return lines;
}

static void updateGridNode(QSGGeometryNode *node,
                           float w,
                           const QVector<AmpGridLine> &lines,
                           const QColor &color)
{
    auto *geom = node->geometry();
    Q_ASSERT(geom);
    geom->setDrawingMode(QSGGeometry::DrawLines);

    auto *mat = static_cast<QSGFlatColorMaterial *>(node->material());
    Q_ASSERT(mat);
    mat->setColor(color);

    geom->allocate(2 * lines.size());

    auto *v = geom->vertexDataAsPoint2D();

    int idx = 0;
    for (const auto &line : lines) {
        v[idx++].set(0.0f, line.y);
        v[idx++].set(w,    line.y);
    }

    node->markDirty(QSGNode::DirtyGeometry | QSGNode::DirtyMaterial);
}


static void updateFillStripNode(QSGGeometryNode *node,
                                const QVector<quint8> &mags,
                                float w, float plotH,
                                const QColor &color)
{
    auto *geom = node->geometry();
    Q_ASSERT(geom);
    geom->setDrawingMode(QSGGeometry::DrawTriangleStrip);

    auto *mat = static_cast<QSGFlatColorMaterial *>(node->material());
    Q_ASSERT(mat);
    mat->setColor(color);

    const int n = mags.size();
    if (n <= 1) {
        geom->allocate(0);
        node->markDirty(QSGNode::DirtyGeometry | QSGNode::DirtyMaterial);
        return;
    }

    const int vertCount = n * 2;
    geom->allocate(vertCount);

    auto *vtx = geom->vertexDataAsPoint2D();
    const float denom = float(qMax(1, n - 1));

    for (int i = 0; i < n; ++i) {
        float xNorm = float(i) / denom;
        float x     = xNorm * w;
        float yTop  = (1.0f - (float(mags[i]) / 255.0f)) * plotH;
        float yBot  = plotH;

        vtx[2 * i].set(x, yTop);
        vtx[2 * i + 1].set(x, yBot);
    }

    node->markDirty(QSGNode::DirtyGeometry | QSGNode::DirtyMaterial);
}


static void updateLineNode(QSGGeometryNode *node,
                           const QVector<quint8> &vals,
                           float w, float plotH,
                           const QColor &color)
{
    auto *geom = node->geometry();
    Q_ASSERT(geom);
    geom->setDrawingMode(QSGGeometry::DrawLineStrip);

    auto *mat = static_cast<QSGFlatColorMaterial *>(node->material());
    Q_ASSERT(mat);
    mat->setColor(color);

    const int n = vals.size();
    if (n <= 1) {
        geom->allocate(0);
        node->markDirty(QSGNode::DirtyGeometry | QSGNode::DirtyMaterial);
        return;
    }

    geom->allocate(n);

    auto *vtx = geom->vertexDataAsPoint2D();
    const float denom = float(qMax(1, n - 1));

    for (int i = 0; i < n; ++i) {
        float xNorm = float(i) / denom;
        float x     = xNorm * w;
        float y     = (1.0f - (float(vals[i]) / 255.0f)) * plotH;
        vtx[i].set(x, y);
    }

    node->markDirty(QSGNode::DirtyGeometry | QSGNode::DirtyMaterial);
}



static void updateFrequencyLineNode(QSGGeometryNode *node,
                           float plotX, float plotH,
                           const QColor &color)
{


    auto *geom = node->geometry();
    Q_ASSERT(geom);
    geom->setDrawingMode(QSGGeometry::DrawLineStrip);

    auto *mat = static_cast<QSGFlatColorMaterial *>(node->material());
    Q_ASSERT(mat);
    mat->setColor(color);

    geom->allocate(2);

    auto *vals = geom->vertexDataAsPoint2D();
    vals[0].set(plotX, 0);
    vals[1].set(plotX, plotH);

    node->markDirty(QSGNode::DirtyGeometry | QSGNode::DirtyMaterial);
}



static void updatePassbandNode(QSGGeometryNode *node,
                                    float plotX, float plotW, float plotH,
                                    const QColor &color)
{


    auto *geom = node->geometry();
    Q_ASSERT(geom);
    geom->setDrawingMode(QSGGeometry::DrawLineStrip);

    auto *mat = static_cast<QSGFlatColorMaterial *>(node->material());
    Q_ASSERT(mat);
    mat->setColor(color);
    geom->allocate(4);
    auto *vals = geom->vertexDataAsPoint2D();

    vals[0].set(plotX, 0);
    vals[1].set(plotX, plotH);
    vals[2].set(plotW, 0);
    vals[3].set(plotW, plotH);

    node->markDirty(QSGNode::DirtyGeometry | QSGNode::DirtyMaterial);
}

static void updateGradientFillNode(QSGGeometryNode *node,
                                   const QVector<quint8> &mags,
                                   float w,
                                   float plotH,
                                   const QColor &topCol,
                                   const QColor &botCol)
{
    auto *geom = node->geometry();
    Q_ASSERT(geom);
    geom->setDrawingMode(QSGGeometry::DrawTriangleStrip);

    const int n = mags.size();
    if (n <= 1 || plotH <= 0.0f) {
        geom->allocate(0);
        node->markDirty(QSGNode::DirtyGeometry);
        return;
    }

    const int vertCount = n * 2;
    geom->allocate(vertCount);

    auto *vtx = geom->vertexDataAsColoredPoint2D();
    const float denom = float(qMax(1, n - 1));

    auto lerp = [](float a, float b, float t) {
        return a + (b - a) * t;
    };

    for (int i = 0; i < n; ++i) {
        float xNorm = float(i) / denom;
        float x     = xNorm * w;

        // trace height (0 at bottom, plotH at top)
        float yTrace = (1.0f - (float(mags[i]) / 255.0f)) * plotH;
        float yTop   = yTrace;
        float yBot   = plotH;

        // normalized [0..1], 0 = bottom, 1 = top
        float tTop = (plotH > 0.0f) ? (1.0f - (yTop / plotH)) : 0.0f;

        QColor cTop;
        cTop.setRedF(  lerp(botCol.redF(),   topCol.redF(),   tTop));
        cTop.setGreenF(lerp(botCol.greenF(), topCol.greenF(), tTop));
        cTop.setBlueF( lerp(botCol.blueF(),  topCol.blueF(),  tTop));
        cTop.setAlphaF(lerp(botCol.alphaF(), topCol.alphaF(), tTop));

        QColor cBot = botCol; // floor uses bottom color

        // --- top vertex (on trace) ---
        QSGGeometry::ColoredPoint2D &vtTop = vtx[2 * i];
        vtTop.x = x;
        vtTop.y = yTop;
        vtTop.r = static_cast<uchar>(cTop.red());
        vtTop.g = static_cast<uchar>(cTop.green());
        vtTop.b = static_cast<uchar>(cTop.blue());
        vtTop.a = static_cast<uchar>(cTop.alpha());

        // --- bottom vertex (floor) ---
        QSGGeometry::ColoredPoint2D &vtBot = vtx[2 * i + 1];
        vtBot.x = x;
        vtBot.y = yBot;
        vtBot.r = static_cast<uchar>(cBot.red());
        vtBot.g = static_cast<uchar>(cBot.green());
        vtBot.b = static_cast<uchar>(cBot.blue());
        vtBot.a = static_cast<uchar>(cBot.alpha());
    }

    node->markDirty(QSGNode::DirtyGeometry | QSGNode::DirtyMaterial);

}


static void updateBandShapesNode(QSGGeometryNode      *node,
                                 const QVector<bandType> &bands,
                                 double startFreqMHz,
                                 double endFreqMHz,
                                 float w,
                                 float plotH)
{
    auto *geom = node->geometry();
    Q_ASSERT(geom);
    geom->setDrawingMode(QSGGeometry::DrawTriangles);

    const int bandCountTotal = bands.size();
    if (bandCountTotal == 0 || w <= 0.0f || plotH <= 0.0f || endFreqMHz <= startFreqMHz) {
        geom->allocate(0);
        node->markDirty(QSGNode::DirtyGeometry);
        return;
    }

    const double spanMHz = endFreqMHz - startFreqMHz;

    // band bar geometry
    const float barThickness = 2.0f;   // px
    const float barY0        = 2.0f;   // top of spectrum area
    const float barY1        = barY0 + barThickness;
    const float centerY      = barY0 + barThickness * 0.5f;

    // arrows
    const float arrowLength  = 6.0f;   // horizontal arrow length
    const float arrowHeight  = 6.0f;   // arrow height

    // First pass: count visible bands
    int visibleBands = 0;
    for (const bandType &b : bands) {
        if (b.color.alpha() <= 0)
            continue;

        double lowF_MHz  = double(b.lowFreq)  / 1e6;
        double highF_MHz = double(b.highFreq) / 1e6;

        if (highF_MHz <= startFreqMHz || lowF_MHz >= endFreqMHz)
            continue;

        double t1 = (lowF_MHz  - startFreqMHz) / spanMHz;
        double t2 = (highF_MHz - startFreqMHz) / spanMHz;

        if (t2 <= 0.0 || t1 >= 1.0)
            continue;

        visibleBands++;
    }

    if (visibleBands == 0) {
        geom->allocate(0);
        node->markDirty(QSGNode::DirtyGeometry);
        return;
    }

    // Per band: 2 triangles (bar) + 1 triangle (right arrow) + 1 triangle (left arrow)
    // => (2 + 1 + 1) * 3 = 12 vertices per band
    const int vertsPerBand = 12;
    const int totalVerts   = visibleBands * vertsPerBand;

    geom->allocate(totalVerts);
    auto *vtx = geom->vertexDataAsColoredPoint2D();
    int idx   = 0;

    auto addVertex = [&](float x, float y, const QColor &c) {
        QSGGeometry::ColoredPoint2D &v = vtx[idx++];
        v.x = x;
        v.y = y;
        v.r = static_cast<uchar>(c.red());
        v.g = static_cast<uchar>(c.green());
        v.b = static_cast<uchar>(c.blue());
        v.a = static_cast<uchar>(c.alpha());
    };

    for (const bandType &b : bands) {
        if (b.color.alpha() <= 0)
            continue;

        double lowF_MHz  = double(b.lowFreq)  / 1e6;
        double highF_MHz = double(b.highFreq) / 1e6;

        if (highF_MHz <= startFreqMHz || lowF_MHz >= endFreqMHz)
            continue;

        double t1 = (lowF_MHz  - startFreqMHz) / spanMHz;
        double t2 = (highF_MHz - startFreqMHz) / spanMHz;

        // clamp into [0..1]
        if (t1 < 0.0) t1 = 0.0;
        if (t2 > 1.0) t2 = 1.0;
        if (t2 <= t1)
            continue;

        const float x1 = float(t1 * w);
        const float x2 = float(t2 * w);

        const QColor col = b.color;

        // --- main band bar (2 triangles) ---
        // Tri1: (x1, barY0), (x2, barY0), (x1, barY1)
        addVertex(x1, barY0, col);
        addVertex(x2, barY0, col);
        addVertex(x1, barY1, col);

        // Tri2: (x2, barY0), (x2, barY1), (x1, barY1)
        addVertex(x2, barY0, col);
        addVertex(x2, barY1, col);
        addVertex(x1, barY1, col);

        // --- right arrow (triangle pointing right) ---
        {
            float ax = x2;

            // tip is inside band, pointing outward
            float tipX = ax + arrowLength;
            float tipY = centerY;
            float baseTopX = ax;
            float baseTopY = centerY - arrowHeight * 0.5f;
            float baseBotX = ax;
            float baseBotY = centerY + arrowHeight * 0.5f;

            addVertex(tipX,     tipY,    col); // tip
            addVertex(baseTopX, baseTopY,col); // base top
            addVertex(baseBotX, baseBotY,col); // base bottom
        }

        // --- left arrow (triangle pointing left) ---
        {
            float ax = x1;

            float tipX = ax - arrowLength;
            float tipY = centerY;
            float baseTopX = ax;
            float baseTopY = centerY - arrowHeight * 0.5f;
            float baseBotX = ax;
            float baseBotY = centerY + arrowHeight * 0.5f;

            addVertex(tipX,     tipY,    col); // tip
            addVertex(baseTopX, baseTopY,col); // base top
            addVertex(baseBotX, baseBotY,col); // base bottom
        }
    }

    node->markDirty(QSGNode::DirtyGeometry);
}


QSGNode *SpectrumItem::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *)
{
    QElapsedTimer timer;
    timer.start();

    const int n = mags.size();
    if (n <= 1 || width() <= 0 || height() <= 0) {
        delete oldNode;
        return nullptr;
    }

    auto *root = static_cast<SpectrumRootNode *>(oldNode);

    if (!root) {
        root = new SpectrumRootNode;

        // --- background ---
        root->background = new QSGGeometryNode;
        {
            auto *geom = new QSGGeometry(QSGGeometry::defaultAttributes_Point2D(), 4);
            geom->setDrawingMode(QSGGeometry::DrawTriangleStrip);
            root->background->setGeometry(geom);
            root->background->setFlag(QSGNode::OwnsGeometry);

            auto *mat = new QSGFlatColorMaterial;
            root->background->setMaterial(mat);
            root->background->setFlag(QSGNode::OwnsMaterial);
        }

        // --- gridLines ---
        root->gridLines = new QSGGeometryNode;
        {
            auto *geom = new QSGGeometry(QSGGeometry::defaultAttributes_Point2D(), 0);
            geom->setDrawingMode(QSGGeometry::DrawLines);
            root->gridLines->setGeometry(geom);
            root->gridLines->setFlag(QSGNode::OwnsGeometry);

            auto *mat = new QSGFlatColorMaterial;
            root->gridLines->setMaterial(mat);
            root->gridLines->setFlag(QSGNode::OwnsMaterial);
        }

        // --- fillNode ---
        root->fillNode = new QSGGeometryNode;
        {
            auto *geom = new QSGGeometry(QSGGeometry::defaultAttributes_Point2D(), 0);
            geom->setDrawingMode(QSGGeometry::DrawTriangleStrip);
            root->fillNode->setGeometry(geom);
            root->fillNode->setFlag(QSGNode::OwnsGeometry);

            auto *mat = new QSGFlatColorMaterial;
            root->fillNode->setMaterial(mat);
            root->fillNode->setFlag(QSGNode::OwnsMaterial);
        }

        // ---- gradientFill -----
        root->gradientFill = new QSGGeometryNode;
        {
            auto *geom = new QSGGeometry(QSGGeometry::defaultAttributes_ColoredPoint2D(), 0);
            geom->setDrawingMode(QSGGeometry::DrawTriangleStrip);
            root->gradientFill->setGeometry(geom);
            root->gradientFill->setFlag(QSGNode::OwnsGeometry);

            auto *mat = new QSGVertexColorMaterial;
            root->gradientFill->setMaterial(mat);
            root->gradientFill->setFlag(QSGNode::OwnsMaterial);
        }

        // --- peaksFill ---
        root->peaksFill = new QSGGeometryNode;
        {
            auto *geom = new QSGGeometry(QSGGeometry::defaultAttributes_Point2D(), 0);
            geom->setDrawingMode(QSGGeometry::DrawTriangleStrip);
            root->peaksFill->setGeometry(geom);
            root->peaksFill->setFlag(QSGNode::OwnsGeometry);

            auto *mat = new QSGFlatColorMaterial;
            root->peaksFill->setMaterial(mat);
            root->peaksFill->setFlag(QSGNode::OwnsMaterial);
        }

        // ---- peaksGradient -----
        root->peaksGradient = new QSGGeometryNode;
        {
            auto *geom = new QSGGeometry(QSGGeometry::defaultAttributes_ColoredPoint2D(), 0);
            geom->setDrawingMode(QSGGeometry::DrawTriangleStrip);
            root->peaksGradient->setGeometry(geom);
            root->peaksGradient->setFlag(QSGNode::OwnsGeometry);

            auto *mat = new QSGVertexColorMaterial;
            root->peaksGradient->setMaterial(mat);
            root->peaksGradient->setFlag(QSGNode::OwnsMaterial);
        }

        // --- peaksLine ---
        root->peaksLine = new QSGGeometryNode;
        {
            auto *geom = new QSGGeometry(QSGGeometry::defaultAttributes_Point2D(), 0);
            geom->setDrawingMode(QSGGeometry::DrawLineStrip);
            root->peaksLine->setGeometry(geom);
            root->peaksLine->setFlag(QSGNode::OwnsGeometry);

            auto *mat = new QSGFlatColorMaterial;
            root->peaksLine->setMaterial(mat);
            root->peaksLine->setFlag(QSGNode::OwnsMaterial);
        }

        // --- spectrumLine ---
        root->spectrumLine = new QSGGeometryNode;
        {
            auto *geom = new QSGGeometry(QSGGeometry::defaultAttributes_Point2D(), 0);
            geom->setDrawingMode(QSGGeometry::DrawLineStrip);
            root->spectrumLine->setGeometry(geom);
            root->spectrumLine->setFlag(QSGNode::OwnsGeometry);

            auto *mat = new QSGFlatColorMaterial;
            root->spectrumLine->setMaterial(mat);
            root->spectrumLine->setFlag(QSGNode::OwnsMaterial);
        }

        // -- passband rectangle ---
        root->passband = new QSGGeometryNode;
        {
            auto *geom = new QSGGeometry(QSGGeometry::defaultAttributes_Point2D(), 4);
            geom->setDrawingMode(QSGGeometry::DrawTriangleStrip);
            root->passband->setGeometry(geom);
            root->passband->setFlag(QSGNode::OwnsGeometry);

            auto *mat = new QSGFlatColorMaterial;
            root->passband->setMaterial(mat);
            root->passband->setFlag(QSGNode::OwnsMaterial);
        }

        // -- PBT rectangle ---
        root->pbt = new QSGGeometryNode;
        {
            auto *geom = new QSGGeometry(QSGGeometry::defaultAttributes_Point2D(), 4);
            geom->setDrawingMode(QSGGeometry::DrawTriangleStrip);
            root->pbt->setGeometry(geom);
            root->pbt->setFlag(QSGNode::OwnsGeometry);

            auto *mat = new QSGFlatColorMaterial;
            root->pbt->setMaterial(mat);
            root->pbt->setFlag(QSGNode::OwnsMaterial);
        }

        // -- frequency line ---
        root->frequencyLine = new QSGGeometryNode;
        {
            auto *geom = new QSGGeometry(QSGGeometry::defaultAttributes_Point2D(), 2);
            geom->setDrawingMode(QSGGeometry::DrawLines);
            root->frequencyLine->setGeometry(geom);
            root->frequencyLine->setFlag(QSGNode::OwnsGeometry);

            auto *mat = new QSGFlatColorMaterial;
            root->frequencyLine->setMaterial(mat);
            root->frequencyLine->setFlag(QSGNode::OwnsMaterial);
        }

        // -- transmit frequency line (split) ---
        root->txLine = new QSGGeometryNode;
        {
            auto *geom = new QSGGeometry(QSGGeometry::defaultAttributes_Point2D(), 0);
            geom->setDrawingMode(QSGGeometry::DrawLines);
            root->txLine->setGeometry(geom);
            root->txLine->setFlag(QSGNode::OwnsGeometry);

            auto *mat = new QSGFlatColorMaterial;
            root->txLine->setMaterial(mat);
            root->txLine->setFlag(QSGNode::OwnsMaterial);
        }

        root->axisNode     = new QSGSimpleTextureNode;
        root->gridLabels   = new QSGSimpleTextureNode;

        root->bandShapes   = new QSGGeometryNode;
        {
            auto *geom = new QSGGeometry(QSGGeometry::defaultAttributes_ColoredPoint2D(), 0);
            geom->setDrawingMode(QSGGeometry::DrawTriangles);  // we’ll use triangles
            root->bandShapes->setGeometry(geom);
            root->bandShapes->setFlag(QSGNode::OwnsGeometry);

            auto *mat = new QSGVertexColorMaterial;
            root->bandShapes->setMaterial(mat);
            root->bandShapes->setFlag(QSGNode::OwnsMaterial);
        }

        // --- dynamic root for all the throwaway stuff ---
        root->dynamicRoot = new QSGNode;

        root->appendChildNode(root->background);
        root->appendChildNode(root->gridLines);
        // Passband and PBT go under the spectrum so an opaque passband colour
        // cannot hide the live trace.
        root->appendChildNode(root->passband);
        root->appendChildNode(root->pbt);
        root->appendChildNode(root->peaksFill);
        root->appendChildNode(root->peaksGradient);
        root->appendChildNode(root->peaksLine);
        root->appendChildNode(root->fillNode);
        root->appendChildNode(root->gradientFill);
        root->appendChildNode(root->spectrumLine);
        root->appendChildNode(root->frequencyLine);
        root->appendChildNode(root->txLine);
        root->appendChildNode(root->bandShapes);
        // axisNode and gridLabels join the tree (just before dynamicRoot)
        // when they first get a texture: Qt's renderer crashes on a texture
        // node without one. Scope data that arrives before its frequency
        // range is known (start == end) draws no axis, so this can last
        // several frames.

        root->appendChildNode(root->dynamicRoot);
    }
    else {
        // clear ONLY dynamic children (axis, bands, spots, overlays...)
        QSGNode *child = root->dynamicRoot->firstChild();
        while (child) {
            QSGNode *next = child->nextSibling();
            root->dynamicRoot->removeChildNode(child);
            delete child;
            child = next;
        }
    }

    const float w = float(width());
    const float h = float(height());
    const float axisH  = float(qMax(0, axis));
    const float plotH  = h - axisH;

    if (plotH <= 0.0f) {
        delete root;
        return nullptr;
    }

    // --- Persistent bits ---

    // 1) Background
    updateBackgroundNode(root->background, w, h, colors.plotBackground);

    // 2) Grid (amplitude, in relative dB)
    double gridStepDb = 0.0;
    const QVector<AmpGridLine> gridLines =
        computeAmpGrid(plotH, floor, ceiling, dbPerDN,
                       zeroDbAtBottom ? 0.0 : double(ampMax), &gridStepDb);
    updateGridNode(root->gridLines, w, gridLines, colors.gridColor);

    // Grid labels: only rebuilt when the scale or size changes.
    {
        const QColor labelColor = colors.textColor.isValid() ? colors.textColor : QColor(220, 220, 220);
        const QString key = QStringLiteral("%1|%2|%3|%4|%5|%6|%7|%8")
                                .arg(double(w)).arg(double(plotH)).arg(int(floor)).arg(int(ceiling))
                                .arg(dbPerDN).arg(ampMax).arg(int(zeroDbAtBottom))
                                .arg(labelColor.name(QColor::HexArgb));

        if (gridLines.isEmpty() || !window()) {
            root->gridLabels->setRect(0, 0, 0, 0);
            root->gridLabelKey.clear();
        } else if (key != root->gridLabelKey) {
            QFont font;
            font.setPointSizeF(qBound(7.0, plotH * 0.04, 9.0));
            const QFontMetricsF fm(font);

            const int decimals = std::abs(gridStepDb - std::round(gridStepDb)) < 1e-6 ? 0
                               : std::abs(gridStepDb * 10.0 - std::round(gridStepDb * 10.0)) < 1e-6 ? 1 : 2;

            QStringList labels;
            qreal labelW = 0.0;
            for (const auto &line : gridLines) {
                // Avoid printing "-0 dB"
                const double db = std::abs(line.db) < 1e-9 ? 0.0 : line.db;
                labels.append(QString::number(db, 'f', decimals) + QStringLiteral(" dB"));
                labelW = qMax(labelW, fm.horizontalAdvance(labels.last()));
            }

            const qreal margin = 3.0;
            const int imgW = int(std::ceil(labelW + 2.0 * margin));
            const int imgH = int(std::ceil(plotH));

            QImage img(imgW, imgH, QImage::Format_ARGB32_Premultiplied);
            img.fill(Qt::transparent);

            QPainter p(&img);
            p.setRenderHint(QPainter::TextAntialiasing, true);
            p.setFont(font);
            p.setPen(labelColor);

            for (int i = 0; i < gridLines.size(); ++i) {
                // Sit the label just above its line, but keep it inside the plot.
                const qreal baseline = qMax(fm.ascent(), qreal(gridLines[i].y) - fm.descent() - 1.0);
                p.drawText(QPointF(margin, baseline), labels[i]);
            }
            p.end();

            QSGTexture *tex = window()->createTextureFromImage(img);
            delete root->gridLabelTexture;
            root->gridLabelTexture = tex;
            root->gridLabels->setTexture(tex);
            root->gridLabels->setOwnsTexture(false);
            if (root->gridLabels->parent() == nullptr)
                root->insertChildNodeBefore(root->gridLabels, root->dynamicRoot);
            root->gridLabels->setRect(0, 0, imgW, imgH);
            root->gridLabelKey = key;
        }
    }

    if (m_underlayMode != underlayNone) {
        // Convert quint16 (100x scale) peaks to quint8 for rendering
        QVector<quint8> peaksDisplay(peaks.size());
        for (int i = 0; i < peaks.size(); ++i) {
            int v = peaks[i] / 100;
            peaksDisplay[i] = quint8(qMin(v, 255));
        }

        if (!colors.useUnderlayFillGradient) {
            updateFillStripNode(root->peaksFill, peaksDisplay, w, plotH, colors.underlayFill);
            QSGGeometry *g = root->peaksGradient->geometry();
            Q_ASSERT(g);
            g->allocate(0);
            root->peaksGradient->markDirty(QSGNode::DirtyGeometry);
        } else {
            updateFillStripNode(root->peaksFill, QVector<quint8>(), w, plotH, Qt::transparent);
            updateGradientFillNode(root->peaksGradient,
                                   peaksDisplay,
                                   w,
                                   plotH,
                                   colors.underlayFillTop,
                                   colors.underlayFillBot);
        }
        updateLineNode(root->peaksLine, peaksDisplay, w, plotH, colors.underlayLine);
    } else {
        updateFillStripNode(root->peaksFill, QVector<quint8>(), w, plotH, Qt::transparent);
        QSGGeometry *g = root->peaksGradient->geometry();
        Q_ASSERT(g);
        g->allocate(0);
        root->peaksGradient->markDirty(QSGNode::DirtyGeometry);
        updateLineNode(root->peaksLine, QVector<quint8>(), w, plotH, Qt::transparent);
    }

    // 3) Fill under spectrum (flat only)
    if (!colors.useSpectrumFillGradient) {
        updateFillStripNode(root->fillNode, mags, w, plotH, colors.spectrumFill);
        QSGGeometry *g = root->gradientFill->geometry();
        Q_ASSERT(g);
        g->allocate(0);
        root->gradientFill->markDirty(QSGNode::DirtyGeometry);
    } else {
        updateFillStripNode(root->fillNode, QVector<quint8>(), w, plotH, Qt::transparent);
        updateGradientFillNode(root->gradientFill,
                               mags,
                               w,
                               plotH,
                               colors.spectrumFillTop,
                               colors.spectrumFillBot);
    }

    // 5) Live spectrum line
    updateLineNode(root->spectrumLine, mags, w, plotH,colors.spectrumLine);


    if (endFreq > startFreq) {

        const double span = endFreq - startFreq;

        auto freqToX = [&](double fMHz) -> float {
            double t = (fMHz - startFreq) / span;
            if (t < 0.0) t = 0.0;
            if (t > 1.0) t = 1.0;
            return float(t * w);
        };

        {
            float x1 = freqToX(passbandLow);
            float x2 = freqToX(passbandHigh);
            if (x2 < x1) std::swap(x1, x2);

            auto *geom = root->passband->geometry();
            if (geom->vertexCount() != 4)
                geom->allocate(4);
            auto *v = geom->vertexDataAsPoint2D();
            v[0].set(x1, 0.0f);
            v[1].set(x1, plotH);
            v[2].set(x2, 0.0f);
            v[3].set(x2, plotH);
            root->passband->markDirty(QSGNode::DirtyGeometry);

            auto *mat = static_cast<QSGFlatColorMaterial *>(root->passband->material());
            mat->setColor(colors.passband);
            root->passband->markDirty(QSGNode::DirtyMaterial);
        }

        {
            if (pbtHigh > pbtLow) {
                float x1 = freqToX(pbtLow);
                float x2 = freqToX(pbtHigh);
                if (x2 < x1) std::swap(x1, x2);

                auto *geom = root->pbt->geometry();
                geom->allocate(4);
                auto *v = geom->vertexDataAsPoint2D();
                v[0].set(x1, 0.0f);
                v[1].set(x1, plotH);
                v[2].set(x2, 0.0f);
                v[3].set(x2, plotH);
                root->pbt->markDirty(QSGNode::DirtyGeometry);

                auto *mat = static_cast<QSGFlatColorMaterial *>(root->pbt->material());
                mat->setColor(colors.pbt);
                root->pbt->markDirty(QSGNode::DirtyMaterial);
            } else {
                root->pbt->geometry()->allocate(0);
                root->pbt->markDirty(QSGNode::DirtyGeometry);
            }
        }

        {
            const float x = freqToX(center);

            auto *geom = root->frequencyLine->geometry();
            if (geom->vertexCount() != 2)
                geom->allocate(2);
            auto *v = geom->vertexDataAsPoint2D();
            v[0].set(x, 0.0f);
            v[1].set(x, plotH);
            root->frequencyLine->markDirty(QSGNode::DirtyGeometry);

            auto *mat = static_cast<QSGFlatColorMaterial *>(root->frequencyLine->material());
            mat->setColor(colors.tuningLine);
            root->frequencyLine->markDirty(QSGNode::DirtyMaterial);
        }

        // Only drawn while the transmit frequency is on screen; at the edge it would mislead.
        {
            auto *geom = root->txLine->geometry();
            const bool show = txFrequency > 0.0 && !qFuzzyCompare(txFrequency, center) && txFrequency >= startFreq
                && txFrequency <= endFreq;
            if (show)
            {
                const float x = freqToX(txFrequency);
                if (geom->vertexCount() != 2)
                    geom->allocate(2);
                auto *v = geom->vertexDataAsPoint2D();
                v[0].set(x, 0.0f);
                v[1].set(x, plotH);

                auto *mat = static_cast<QSGFlatColorMaterial *>(root->txLine->material());
                mat->setColor(txLineColor);
                root->txLine->markDirty(QSGNode::DirtyMaterial);
            }
            else
            {
                geom->allocate(0);
            }
            root->txLine->markDirty(QSGNode::DirtyGeometry);
        }
    } else {
        root->frequencyLine->geometry()->allocate(0);
        root->frequencyLine->markDirty(QSGNode::DirtyGeometry);
        root->txLine->geometry()->allocate(0);
        root->txLine->markDirty(QSGNode::DirtyGeometry);
        root->passband->geometry()->allocate(0);
        root->passband->markDirty(QSGNode::DirtyGeometry);
        root->pbt->geometry()->allocate(0);
        root->pbt->markDirty(QSGNode::DirtyGeometry);
    }

    // --- Dynamic stuff (unchanged logic, but append to dynamicRoot instead of root) ---
    QSGNode *dyn = root->dynamicRoot;

    // --- AXIS at bottom (frequency in MHz) via QImage + persistent QSGSimpleTextureNode ---
    if (axisH > 0.0f && endFreq > startFreq && ticks >= 2 && window()) {
        const int imgW = int(w);
        const int imgH = int(axisH);

        if (imgW > 0 && imgH > 0) {

            QImage img(imgW, imgH, QImage::Format_ARGB32_Premultiplied);
            img.fill(Qt::transparent);

            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setRenderHint(QPainter::TextAntialiasing, true);

            const QColor axisColor(200, 200, 200);
            const QColor textColor(220, 220, 220);

            const float baselineY  = axisH - 1.0f;      // bottom of axis area
            const float tickHeight = axisH * 0.30f;     // shorter tick
            const float textMargin = 2.0f;              // small padding

            // baseline at the bottom of axis
            p.setPen(axisColor);
            p.drawLine(QPointF(0.0, baselineY),
                       QPointF(w - 1.0f, baselineY));

            const double span = endFreq - startFreq;

            QFont font;
            font.setPointSizeF(axisH * 0.54f);
            p.setFont(font);

            for (int i = 0; i < ticks; ++i) {
                const double t    = (ticks == 1) ? 0.0 : double(i) / double(ticks - 1);
                const double fMHz = startFreq + t * span;
                const float  x    = float(t * (w - 1.0f));

                // LABEL (just above baseline)
                QString label;
                if      (span < 0.2) label = QString::number(fMHz, 'f', 3);
                else if (span < 2.0) label = QString::number(fMHz, 'f', 2);
                else                 label = QString::number(fMHz, 'f', 1);

                p.setPen(textColor);
                QRectF textBounds = p.boundingRect(QRectF(), Qt::AlignCenter, label);

                // Keep the first and last labels inside the item instead of
                // centring them on the edge ticks, where half would be cut off.
                const float textX = qBound(textMargin,
                                           float(x - textBounds.width() * 0.5f),
                                           float(w - textMargin - textBounds.width()));
                const float textY = baselineY - textBounds.height() - textMargin;

                p.drawText(QRectF(textX, textY,
                                  textBounds.width(), textBounds.height()),
                           Qt::AlignCenter, label);

                // TICK (above the number, pointing upward)
                p.setPen(axisColor);

                const float tickTopY = textY - tickHeight;   // above label
                const float tickBotY = textY - textMargin;   // just above label

                p.drawLine(QPointF(x, tickBotY),
                           QPointF(x, tickTopY));
            }

            p.end();

            QSGTexture *tex = window()->createTextureFromImage(img);
            delete root->axisTexture;
            root->axisTexture = tex;
            root->axisNode->setTexture(tex);
            root->axisNode->setOwnsTexture(false);
            if (root->axisNode->parent() == nullptr)
                root->insertChildNodeBefore(root->axisNode, root->dynamicRoot);

            // Position axis under the plot, full width
            root->axisNode->setRect(0, plotH, w, axisH);
        } else {
            // invalid size -> hide axis
            root->axisNode->setRect(0, 0, 0, 0);
        }
    } else {
        // conditions not met -> hide axis
        root->axisNode->setRect(0, 0, 0, 0);
    }

    // --- BAND INDICATORS (multiple bands) ----------------------------------
    if (!bands.isEmpty() && width() > 0 && height() > 0 && endFreq > startFreq) {

        const float wItem       = float(width());
        const float hItem       = float(height());
        const float axisHeight  = float(axis);       // 0 if no axis
        const float plotHeight  = hItem - axisHeight;

        // 1) shapes (bars + arrows) with a single geometry node
        updateBandShapesNode(root->bandShapes,
                             bands,
                             startFreq,   // MHz
                             endFreq,     // MHz
                             wItem,
                             plotHeight);

        // 2) labels – still as texture nodes under dynamicRoot
        QSGNode *dyn = root->dynamicRoot;

        const float barThickness = 2.0f;
        const float barY0        = 2.0f;
        const float barY1        = barY0 + barThickness;
        const float labelMargin  = 2.0f;
        const int   labelHeight  = 14;

        const double span = endFreq - startFreq;
        if (span > 0.0) {
            for (const bandType &b : std::as_const(bands)) {

                if (b.name.isEmpty() || b.color.alpha() == 0)
                    continue;

                double lowF_MHz  = double(b.lowFreq)  / 1e6;
                double highF_MHz = double(b.highFreq) / 1e6;

                // completely out of view?
                if (highF_MHz <= startFreq || lowF_MHz >= endFreq)
                    continue;

                double t1 = (lowF_MHz  - startFreq) / span;
                double t2 = (highF_MHz - startFreq) / span;

                if (t2 <= 0.0 || t1 >= 1.0)
                    continue;

                if (t1 < 0.0) t1 = 0.0;
                if (t2 > 1.0) t2 = 1.0;
                if (t2 <= t1)
                    continue;

                const float x1 = float(t1 * wItem);
                const float x2 = float(t2 * wItem);
                const int   bandWidthPx = int(std::max(0.0f, x2 - x1));

                if (bandWidthPx <= 10)
                    continue;

                const float labelY = barY1 + labelMargin;

                QImage img(bandWidthPx, labelHeight,
                           QImage::Format_ARGB32_Premultiplied);
                img.fill(Qt::transparent);

                QPainter p(&img);
                p.setRenderHint(QPainter::TextAntialiasing, true);

                QFont font;
                font.setPointSize(9);
                p.setFont(font);

                QColor textColor = b.color;
                QColor outlineColor(0, 0, 0, 200);

                QRect rect(0, 0, bandWidthPx, labelHeight);

                // outline
                p.setPen(outlineColor);
                for (int dx = -1; dx <= 1; ++dx) {
                    for (int dy = -1; dy <= 1; ++dy) {
                        if (!dx && !dy) continue;
                        p.drawText(rect.translated(dx, dy),
                                   Qt::AlignCenter,
                                   b.name);
                    }
                }

                p.setPen(textColor);
                p.drawText(rect, Qt::AlignCenter, b.name);

                p.end();

                QSGTexture *tex = window()->createTextureFromImage(img);
                auto *labelNode = new QSGSimpleTextureNode;
                labelNode->setTexture(tex);
                labelNode->setOwnsTexture(true);
                labelNode->setRect(x1, labelY, bandWidthPx, labelHeight);

                dyn->appendChildNode(labelNode);
            }
        }
    } else {
        // no bands -> clear bandShapes geometry
        root->bandShapes->geometry()->allocate(0);
        root->bandShapes->markDirty(QSGNode::DirtyGeometry);
    }

    // --- CLUSTER SPOTS (DX spots at top of spectrum) ---

    // The overlay is only redrawn when its inputs change, not for every sweep.
    if (spots.isEmpty() || endFreq <= startFreq || width() <= 0 || height() <= 0 || !window()) {
        spotLayouts.clear();
        delete root->spotTexture;
        root->spotTexture = nullptr;
        root->spotKey.clear();
    } else {

        const float itemWidth  = float(width());
        const float itemHeight = float(height());

        const float axisHeight = float(axis);  // or 0.0f if you don't use axis
        const float plotHeight = itemHeight - axisHeight;

        int fontPx = int(qBound(9.0, plotHeight * 0.075, 15.0));
        int rows   = qMax(1, maxSpotRows);

        QFont font;
        font.setPointSize(fontPx);
        font.setBold(true);

        QFontMetricsF fm(font);
        const int textHeight   = int(std::ceil(fm.height()));
        const int marginTop    = 4;
        const int labelPadX    = 5;
        const int labelPadY    = 2;
        const int rowHeight    = textHeight + labelPadY * 2 + 3;
        const int leaderHeight = 9;
        const int overlayHeight = marginTop + rows * rowHeight + leaderHeight;

        // Fading spots change once a second, so the overlay is redrawn each
        // second while any spot can fade.
        bool canFade = false;
        for (const spotData &s : std::as_const(spots)) {
            if (!s.current && s.timeout > 0) {
                canFade = true;
                break;
            }
        }
        const qint64 fadeSecond = canFade ? QDateTime::currentSecsSinceEpoch() : 0;
        const QString key = QStringLiteral("%1|%2|%3|%4|%5|%6|%7|%8|%9|%10")
                                .arg(spotsVersion)
                                .arg(startFreq, 0, 'g', 17).arg(endFreq, 0, 'g', 17)
                                .arg(double(itemWidth)).arg(double(plotHeight)).arg(rows)
                                .arg(colors.clusterSpots.name(QColor::HexArgb))
                                .arg(colors.plotBackground.name(QColor::HexArgb))
                                .arg(colors.clusterSpotLine.name(QColor::HexArgb))
                                .arg(fadeSecond);

        if (overlayHeight > 0 && key != root->spotKey) {
            spotLayouts.clear();

            QImage overlay(int(itemWidth), overlayHeight,
                           QImage::Format_ARGB32_Premultiplied);
            overlay.fill(Qt::transparent);

            QPainter painter(&overlay);
            painter.setRenderHint(QPainter::Antialiasing, true);
            painter.setRenderHint(QPainter::TextAntialiasing, true);
            painter.setFont(font);

            QColor baseTextColor = colors.clusterSpots.isValid() ? colors.clusterSpots : QColor(Qt::red);
            QColor baseOutlineColor = colors.plotBackground.isValid() ? colors.plotBackground : QColor(Qt::black);
            QColor baseBackColor = baseOutlineColor;
            QColor baseLineColor = colors.clusterSpotLine.isValid() ? colors.clusterSpotLine : QColor(Qt::yellow);
            if (baseTextColor.alpha() <= 0)
                baseTextColor = QColor(Qt::red);
            baseOutlineColor.setAlpha(220);
            baseBackColor.setAlpha(150);

            QVector<QVector<QPair<float, float>>> rowRanges(rows);
            spotLayouts.reserve(spots.size());

            const QDateTime now = QDateTime::currentDateTimeUtc();

            auto placeSpot = [&](const spotData &s) {
                double alphaFactor = 1.0;
                // A timeout of 0 means the spot never expires, so it never fades.
                if (!s.current && s.timeout > 0) {
                    QDateTime ts = s.timestamp;
                    if (ts.timeSpec() != Qt::UTC)
                        ts = ts.toUTC();

                    qint64 ageSec = ts.secsTo(now); // positive if now >= ts

                    // Full strength until spotFadePercent of the lifetime has passed,
                    // then fade linearly to nothing at expiry.
                    const double fadeStart = double(s.timeout) * spotFadePercent / 100.0;
                    if (ageSec >= s.timeout) {
                        alphaFactor = 0.0;
                    } else if (ageSec > fadeStart) {
                        alphaFactor = double(s.timeout - ageSec) / (double(s.timeout) - fadeStart);
                    }
                }

                if (alphaFactor <= 0.0)
                    return;

                double span = endFreq - startFreq;
                if (span <= 0.0)
                    return;

                double freqMHz = s.frequency;

                if (freqMHz < startFreq || freqMHz > endFreq)
                    return;

                double t = (freqMHz - startFreq) / span;
                float x = float(t * itemWidth);

                QString label = s.dxcall;
                if (label.isEmpty())
                    return;

                float textWidth = float(fm.horizontalAdvance(label));
                if (textWidth <= 0.0f)
                    return;

                const float labelWidth = textWidth + labelPadX * 2;
                float halfWidth = labelWidth * 0.5f;
                float left  = x - halfWidth;
                float right = x + halfWidth;

                if (left < 0.0f) {
                    right -= left;
                    left = 0.0f;
                }
                if (right > itemWidth) {
                    float excess = right - itemWidth;
                    left  -= excess;
                    right -= excess;
                    if (left < 0.0f) left = 0.0f;
                }
                left = qMax(0.0f, left);
                left = qMin(left, qMax(0.0f, itemWidth - labelWidth));
                right = qMin(itemWidth, left + labelWidth);

                int chosenRow = -1;
                const float collisionGap = 3.0f;
                for (int r = 0; r < rows && chosenRow < 0; ++r) {
                    bool overlaps = false;
                    for (const auto &range : rowRanges[r]) {
                        if (!(right + collisionGap < range.first || left - collisionGap > range.second)) {
                            overlaps = true;
                            break;
                        }
                    }
                    if (!overlaps)
                        chosenRow = r;
                }

                if (chosenRow < 0)
                    return;

                rowRanges[chosenRow].append(qMakePair(left, right));

                float y = float(marginTop + chosenRow * rowHeight);
                QRectF labelRect(left, y, right - left, rowHeight - 2);
                QRectF textRect = labelRect.adjusted(labelPadX, labelPadY, -labelPadX, -labelPadY);

                SpotLayout layout;
                layout.rect = labelRect;
                layout.spot = s;
                spotLayouts.push_back(layout);


                QColor textColor   = baseTextColor;
                QColor outlineColor = baseOutlineColor;

                int textAlpha   = int(textColor.alpha()   * alphaFactor + 0.5);
                int outlineAlpha = int(outlineColor.alpha() * alphaFactor + 0.5);

                textColor.setAlpha(textAlpha);
                outlineColor.setAlpha(outlineAlpha);
                QColor backColor = baseBackColor;
                backColor.setAlpha(int(baseBackColor.alpha() * alphaFactor + 0.5));
                QColor lineColor = baseLineColor;
                lineColor.setAlpha(int(baseLineColor.alpha() * alphaFactor + 0.5));

                if (textAlpha <= 0 && outlineAlpha <= 0)
                    return;

                painter.setPen(Qt::NoPen);
                painter.setBrush(backColor);
                painter.drawRoundedRect(labelRect, 3.0, 3.0);

                painter.setPen(QPen(lineColor, 1.0));
                painter.drawLine(QPointF(x, labelRect.bottom()),
                                 QPointF(x, float(overlayHeight)));

                painter.setPen(outlineColor);
                for (int dx = -1; dx <= 1; ++dx) {
                    for (int dy = -1; dy <= 1; ++dy) {
                        if (!dx && !dy) continue;
                        painter.drawText(textRect.translated(dx, dy),
                                         Qt::AlignCenter,
                                         label);
                    }
                }

                painter.setPen(textColor);
                painter.drawText(textRect, Qt::AlignCenter, label);
            };

            QVector<spotData> sorted = spots;
            std::sort(sorted.begin(), sorted.end(),
                      [](const spotData &a, const spotData &b) {
                          if (!qFuzzyCompare(a.frequency, b.frequency))
                              return a.frequency < b.frequency;
                          return a.timestamp > b.timestamp;
                      });

            for (const spotData &s : sorted)
                placeSpot(s);

            painter.end();

            // The previous frame's node using the old texture has already been deleted.
            QSGTexture *tex = window()->createTextureFromImage(overlay);
            delete root->spotTexture;
            root->spotTexture = tex;
            root->spotKey = key;
            root->spotOverlayHeight = overlayHeight;
        }

        if (root->spotTexture != nullptr) {
            auto *spotNode = new QSGSimpleTextureNode;
            spotNode->setTexture(root->spotTexture);
            spotNode->setOwnsTexture(false);
            spotNode->setRect(0, 0, itemWidth, root->spotOverlayHeight);
            dyn->appendChildNode(spotNode);
        }
    }


    // --- OVF label (top-left) ---
    if (overflow && window()) {
        const int wPx = 40;
        const int hPx = 16;

        QImage img(wPx, hPx, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);

        QPainter p(&img);
        p.setRenderHint(QPainter::TextAntialiasing, true);

        QFont font;
        font.setBold(true);
        font.setPointSize(9);
        p.setFont(font);

        QRect rect(0, 0, wPx, hPx);

        p.fillRect(rect, QColor(200, 0, 0, 220));   // red background
        p.setPen(Qt::white);
        p.drawText(rect, Qt::AlignCenter, QStringLiteral("OVF"));

        p.end();

        QSGTexture *tex = window()->createTextureFromImage(img);
        auto *node = new QSGSimpleTextureNode;
        node->setTexture(tex);
        node->setOwnsTexture(true);

        const float marginX = 2.0f;
        const float marginY = 6.0f;
        node->setRect(marginX, marginY, wPx, hPx);

        dyn->appendChildNode(node);
    }


    // --- SCOPE OUT OF RANGE (center) ---
    if (outOfRange && window()) {
        const int wPx = 220;
        const int hPx = 24;

        QImage img(wPx, hPx, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);

        QPainter p(&img);
        p.setRenderHint(QPainter::TextAntialiasing, true);

        QFont font;
        font.setBold(true);
        font.setPointSize(10);
        p.setFont(font);

        QRect rect(0, 0, wPx, hPx);

        // translucent dark background
        p.fillRect(rect, QColor(0, 0, 0, 160));

        // yellow text
        p.setPen(QColor(255, 255, 0));
        p.drawText(rect, Qt::AlignCenter, QStringLiteral("SCOPE OUT OF RANGE"));

        p.end();

        QSGTexture *tex = window()->createTextureFromImage(img);
        auto *node = new QSGSimpleTextureNode;
        node->setTexture(tex);
        node->setOwnsTexture(true);

        const float wItem = float(width());
        const float hItem = float(height());
        const float x = (wItem - wPx) * 0.5f;
        const float y = (hItem - hPx) * 0.5f;

        node->setRect(x, y, wPx, hPx);

        dyn->appendChildNode(node);
    }

    emit processingTimeNs(timer.nsecsElapsed() + scopeUpdateTimeNs.exchange(0, std::memory_order_relaxed));
    return root;
}

// Clears the underlay: peak hold values and the averaging history.
void SpectrumItem::clearPeaks()
{
    peaks.fill(0);
    m_historyCount = 0;
    m_historyWriteIndex = 0;
    update();
}

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
void SpectrumItem::geometryChange(const QRectF &n, const QRectF &o)
{
    QQuickItem::geometryChange(n, o);
    if (n.size() != o.size()) update();
}
#else
void SpectrumItem::geometryChanged(const QRectF &n, const QRectF &o)
{
    QQuickItem::geometryChanged(n, o);
    if (n.size() != o.size()) update();
}
#endif

void SpectrumItem::setController(QObject *c)
{
    if (m_controller == c) return;
    if (m_controller) disconnect(m_controller, nullptr, this, nullptr);

    m_controller = c;

    auto *rx = qobject_cast<ReceiverController*>(c);
    if (rx) {
        connect(rx, &ReceiverController::scopeUpdated,
                this, &SpectrumItem::updateScope,
                Qt::DirectConnection);          // same thread (GUI)
        connect(rx, &ReceiverController::clusterSpotsUpdated,
                this, &SpectrumItem::setSpots,
                Qt::DirectConnection);
    }

    emit controllerChanged();
    update();

}
