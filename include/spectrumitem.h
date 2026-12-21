#ifndef SPECTRUMITEM_H
#define SPECTRUMITEM_H

#include <QQuickItem>
#include <QQuickWindow>
#include <QVector>
#include <QColor>
#include <QSGSimpleTextureNode>
#include <QImage>
#include <QPainter>
#include <QSGGeometryNode>
#include <QSGFlatColorMaterial>
#include <QSGVertexColorMaterial>
#include <QSGGeometry>
#include <QMouseEvent>
#include <QElapsedTimer>
#include <atomic>

#include "wfviewtypes.h"
#include "colorprefs.h"
#include "cluster.h"
#include "rigidentities.h"

class ReceiverController; // forward declare

class SpectrumRootNode : public QSGNode
{
public:
    QSGGeometryNode *background = nullptr;
    QSGGeometryNode *gridLines = nullptr;
    QSGGeometryNode *fillNode = nullptr;
    QSGGeometryNode *gradientFill = nullptr;
    QSGGeometryNode *peaksLine = nullptr;
    QSGGeometryNode *peaksFill = nullptr;
    QSGGeometryNode *peaksGradient = nullptr;
    QSGGeometryNode *spectrumLine = nullptr;
    QSGGeometryNode *frequencyLine = nullptr;
    QSGGeometryNode *txLine = nullptr;
    QSGGeometryNode *passband = nullptr;
    QSGGeometryNode *pbt = nullptr;
    QSGSimpleTextureNode *axisNode = nullptr;
    QSGTexture *axisTexture = nullptr;
    QSGSimpleTextureNode *gridLabels = nullptr;
    QSGTexture *gridLabelTexture = nullptr;
    QString gridLabelKey;   // inputs used to build gridLabelTexture
    QSGTexture *spotTexture = nullptr;
    QString spotKey;        // inputs used to build spotTexture
    int spotOverlayHeight = 0;
    QSGGeometryNode *bandShapes = nullptr;

    QSGNode *dynamicRoot = nullptr;   // everything else (axis, bands, spots, overlays)

    ~SpectrumRootNode() override
    {
        // The texture nodes join the tree only once they have a texture;
        // until then they are not children, so delete them here.
        if (axisNode != nullptr && axisNode->parent() == nullptr)
            delete axisNode;
        axisNode = nullptr;
        if (gridLabels != nullptr && gridLabels->parent() == nullptr)
            delete gridLabels;
        gridLabels = nullptr;
        delete axisTexture;
        axisTexture = nullptr;
        delete gridLabelTexture;
        gridLabelTexture = nullptr;
        delete spotTexture;
        spotTexture = nullptr;
    }
};


class SpectrumItem : public QQuickItem
{
    Q_OBJECT
    Q_PROPERTY(QObject* controller READ getController WRITE setController NOTIFY controllerChanged)
    Q_PROPERTY(double startFreq READ setStartFreq NOTIFY freqRangeChanged)
    Q_PROPERTY(double endFreq   READ setEndFreq   NOTIFY freqRangeChanged)
    Q_PROPERTY(uchar floor   READ getFloor   WRITE setFloor   NOTIFY scaleChanged)
    Q_PROPERTY(uchar ceiling READ getCeiling WRITE setCeiling NOTIFY scaleChanged)
    Q_PROPERTY(uchar gridStep READ getGridStep WRITE setGridStep NOTIFY scaleChanged)
    Q_PROPERTY(double dbPerDN READ getDbPerDN WRITE setDbPerDN NOTIFY scaleChanged)
    Q_PROPERTY(int ampMax READ getAmpMax WRITE setAmpMax NOTIFY scaleChanged)
    Q_PROPERTY(bool zeroDbAtBottom READ getZeroDbAtBottom WRITE setZeroDbAtBottom NOTIFY scaleChanged)

    Q_PROPERTY(quint64 center READ getCenter WRITE setCenter NOTIFY centerChanged)
    // Transmit frequency in Hz, drawn as its own line when it differs from the receive
    // frequency (split). 0 draws no TX line.
    Q_PROPERTY(quint64 txFrequency READ getTxFrequency WRITE setTxFrequency NOTIFY txFrequencyChanged)

    Q_PROPERTY(double passbandLow  READ getPassbandLow  WRITE setPassbandLow  NOTIFY passbandChanged)
    Q_PROPERTY(double passbandHigh READ getPassbandHigh WRITE setPassbandHigh NOTIFY passbandChanged)
    Q_PROPERTY(double pbtLow READ getPbtLow WRITE setPbtLow NOTIFY pbtChanged)
    Q_PROPERTY(double pbtHigh READ getPbtHigh WRITE setPbtHigh NOTIFY pbtChanged)

    Q_PROPERTY(float peakDecay READ getPeakDecay WRITE setPeakDecay NOTIFY peakDecayChanged)
    Q_PROPERTY(int underlayMode READ getUnderlayMode WRITE setUnderlayMode NOTIFY underlayModeChanged)
    Q_PROPERTY(int underlayBufferSize READ getUnderlayBufferSize WRITE setUnderlayBufferSize NOTIFY underlayBufferSizeChanged)

    Q_PROPERTY(int maxSpotRows READ getMaxSpotRows WRITE setMaxSpotRows NOTIFY spotsChanged)
    Q_PROPERTY(int spotFadePercent READ getSpotFadePercent WRITE setSpotFadePercent NOTIFY spotsChanged)
    Q_PROPERTY(bool passbandAdjustable READ getPassbandAdjustable WRITE setPassbandAdjustable NOTIFY passbandAdjustableChanged)
    Q_PROPERTY(colorPrefsType colors READ getColors WRITE setColors NOTIFY colorsChanged)
    Q_PROPERTY(const QVector<bandType> bands READ getBands WRITE setBands NOTIFY bandsChanged)


public:
    SpectrumItem();

    QObject* getController() {return m_controller;}
    void setController(QObject* c);

    Q_INVOKABLE void setOverflow(bool on);
    Q_INVOKABLE void setScopeOutOfRange(bool on);

    // Is this correct?
    double setStartFreq() const { return startFreq; }
    double setEndFreq()   const { return endFreq;  }

    colorPrefsType getColors() const {return colors;}
    uchar getFloor()   const { return floor; }
    uchar getCeiling() const { return ceiling; }
    uchar getGridStep() const { return gridStep; }
    double getDbPerDN() const { return dbPerDN; }
    int getAmpMax() const { return ampMax; }
    bool getZeroDbAtBottom() const { return zeroDbAtBottom; }
    double getCenter() const { return quint64(center * 100000.0); }
    void setCenter(quint64 x);
    quint64 getTxFrequency() const
    {
        return quint64(txFrequency * 1000000.0);
    }
    void setTxFrequency(quint64 x);
    double getPassbandLow()  const { return passbandLow; }
    double getPassbandHigh() const { return passbandHigh; }
    double getPbtLow() const { return pbtLow; }
    double getPbtHigh() const { return pbtHigh; }
    float getPeakDecay() const { return decay; }
    int getUnderlayMode() const { return static_cast<int>(m_underlayMode); }
    int getUnderlayBufferSize() const { return m_underlayBufferSize; }
    int getMaxSpotRows() const { return maxSpotRows; }
    int getSpotFadePercent() const { return spotFadePercent; }
    bool getPassbandAdjustable() const { return passbandAdjustable; }

    struct SpotLayout {
        QRectF   rect;   // label rect in item coordinates
        spotData spot;
    };

    QVector<bandType> getBands() { return bands;}
    void setBands(const QVector<bandType> &newBands);

public slots:
    void setColors(const colorPrefsType &c);
    void setFloor(uchar v);
    void setCeiling(uchar v);
    void setGridStep(uchar v);
    void setDbPerDN(double v);
    void setAmpMax(int v);
    void setZeroDbAtBottom(bool v);
    void setPassbandLow(qreal x);
    void setPassbandHigh(qreal x);
    void setPbtLow(qreal x);
    void setPbtHigh(qreal x);
    void setPeakDecay(int d);
    void setUnderlayMode(int mode);
    void setUnderlayBufferSize(int size);
    void setMaxSpotRows(int rows);
    void setSpotFadePercent(int percent);
    void setPassbandAdjustable(bool enable);
    void updateScope(const scopeData &data);
    void setSpots(const QVector<spotData> &newSpots);
    void clearSpots();
    void clearPeaks();

signals:
    void controllerChanged();
    void freqRangeChanged();
    void scaleChanged();
    void centerChanged();
    void txFrequencyChanged();
    void passbandChanged();
    void pbtChanged();
    void peakDecayChanged();
    void underlayModeChanged();
    void underlayBufferSizeChanged();
    void tuneRequested(double freqMHz);
    void spotTuneRequested(double freqMHz);
    void spotsChanged();
    void overflowChanged();
    void outOfRangeChanged();
    void hoverSpotChanged(const spotData &spot, QPointF itemPos, bool active);
    void wheelTuneRequested(int steps, Qt::KeyboardModifiers modifiers);
    void passbandResizeRequested(double lowFreq, double highFreq);
    void passbandAdjustableChanged();
    void pbtDragRequested(int action, double deltaMHz);
    void pbtResetRequested();
    void processingTimeNs(qint64 ns);
    void colorsChanged();
    void bandsChanged();

protected:    
    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void hoverMoveEvent(QHoverEvent *event) override;
    void hoverLeaveEvent(QHoverEvent *event) override;
    //void wheelEvent(QWheelEvent *event) override;

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    void geometryChange(const QRectF &newG, const QRectF &oldG) override;
#else
    void geometryChanged(const QRectF &newG, const QRectF &oldG) override;
#endif

private:

    QPointer<QObject> m_controller;

    QVector<quint8> mags;
    QVector<quint16> peaks;
    QVector<spotData> spots;
    QVector<SpotLayout> spotLayouts;
    quint64 spotsVersion = 0; // changes whenever the spot overlay must be redrawn
    QVector<bandType> bands;

    int maxSpotRows = 6;
    bool passbandAdjustable = false; // gates left-drag resizing of passband edges
    int spotFadePercent = 50; // percent of spot lifetime before fading starts

    bool hoverActive = false;
    int hoverIndex = -1;
    spotData currentHoverSpot;
    QPointF  currentHoverPos;

    double startFreq = 0.0;
    double endFreq   = 0.0;
    colorPrefsType colors;

    uchar floor   = 0;
    uchar ceiling =   140;
    uchar gridStep = 20;
    double dbPerDN = 0.5;          // dB per step of spectrum amplitude data (from rig file)
    int ampMax = 160;              // highest DN the rig reports
    bool zeroDbAtBottom = false;   // 0 dB at DN 0, otherwise 0 dB at ampMax

    double center = 0.0;     // 0..1
    double txFrequency = 0.0; // MHz, 0 for none
    double passbandLow  = 0.0;
    double passbandHigh = 0.0;
    double pbtLow = 0.0;
    double pbtHigh = 0.0;

    int decay = 50;

    underlay_t m_underlayMode = underlayAverage;
    int m_underlayBufferSize = 80;
    static constexpr int HISTORY_CAPACITY = 160;
    QVector<QVector<quint8>> m_history;
    int m_historyWriteIndex = 0;
    int m_historyCount = 0;

    int axis = 20;
    int ticks  = 7;

    enum class PassbandDrag {
        None,
        LowEdge,
        HighEdge,
        PbtLowEdge,
        PbtHighEdge,
        PbtMove
    };

    bool   dragActive       = false;
    PassbandDrag passbandDrag = PassbandDrag::None;
    double passbandDragFixedEdge = 0.0;
    double lastPassbandResizeFreq = 0.0;
    double pbtDragStartFreq = 0.0;
    double pbtDragLastDelta = 0.0;
    double lastTuneFreq  = 0.0;
    double xToFreq(qreal x) const;
    double freqToX(double freqMHz) const;
    PassbandDrag passbandDragHit(qreal x) const;
    PassbandDrag pbtDragHit(qreal x) const;
    bool passbandContains(qreal x) const;

    bool overflow = false;
    bool outOfRange = false;
    std::atomic<qint64> scopeUpdateTimeNs{0};

};

#endif // SPECTRUMITEM_H
