#ifndef COMMHANDLER_H
#define COMMHANDLER_H

#include <QObject>

#include <QMutex>
#include <QDataStream>
#include <QtSerialPort/QSerialPort>
#include <QTime>
#include <QTimer>

#include "wfviewtypes.h"

// Describes why port->open() failed, for log messages and user alerts.
QString serialOpenFailureReason(const QSerialPort* port);

// This class abstracts the comm port in a useful way and connects to
// the command creator and command parser.

class commHandler : public QObject
{
    Q_OBJECT

public:
    commHandler(QObject* parent = nullptr);
    commHandler(QString portName, quint32 baudRate, quint8 wfFormat,QObject* parent = nullptr);
    bool serialError;
    QString serialErrorText; // why the last open failed
    bool rtsStatus();

    ~commHandler();

public slots:
    void setPTTType(pttType_t ptt);
    void handleError(QSerialPort::SerialPortError error);
    void init();
    // False when the radio cannot report its PTT state over CI-V. PTT queries
    // are then answered here, from the state last set.
    void setRadioReportsPtt(bool reports);
    // The radio refused a PTT command, so correct the state without a signal.
    void setPttState(bool on) { pttAsserted = on; }

private slots:
    void receiveDataIn(); // from physical port
    void receiveDataFromUserToRig(const QByteArray &data);
    void debugThis();
    void setHalfDuplex(bool en);
    void sendDataOut(const QByteArray &writeData); // out to radio

signals:
    void haveTextMessage(QString message); // status, debug only
    void sendDataOutToPort(const QByteArray &writeData); // used to re-send data
    void haveDataFromPort(QByteArray data); // emit this when we have data, connect to rigcommander
    void havePortError(errorType err);
    void haveStatusUpdate(const QString text);
    // The PTT state changed by what was done here rather than by a report from
    // the radio: an RTS/DTR line was set or dropped, or a CI-V PTT command went
    // to a radio that cannot report its state.
    void pttStateChanged(bool on);

private:
    void setupComm();
    void openPort();
    void closePort();


    void debugMe();
    void hexPrint();

    //QDataStream stream;
    QByteArray outPortData;
    QByteArray inPortData;
    QByteArray previousSent;
    bool halfDuplex;
    QMutex duplexMutex;

    //QDataStream outStream;
    //QDataStream inStream;

    quint8 buffer[256];

    QString portName;
    QSerialPort *port=nullptr;
    qint32 baudrate;
    quint8 stopbits;
    bool rolledBack;

    QSerialPort *pseudoterm;
    int ptfd; // pseudo-terminal file desc.
    mutable QMutex ptMutex;
    bool havePt;
    QString ptDevSlave;

    pttType_t pttType = pttCIV;
    bool pttAsserted = false; // the PTT state last set
    bool radioReportsPtt = true;
    QByteArray civUnkeyFrame; // set while keyed over CI-V
    bool handlePtt(const QByteArray &frame); // true if the frame must not go to the radio
    bool setPttLine(bool on);
    void dropPttLine();

    bool isConnected = false; // port opened
    mutable QMutex mutex;
    void printHex(const QByteArray &pdata, bool printVert, bool printHoriz);
    bool combineWf = false;
    QByteArray spectrumData;
    quint8 spectrumDivisionNumber;
    quint8 spectrumDivisionMax;
    quint8 spectrumCenterOrFixed;
    quint8 spectrumInformation;
    quint8 lastSpectrum = 0;
    QTime lastDataReceived = QTime::currentTime();
};

#endif // COMMHANDLER_H
