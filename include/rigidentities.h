#ifndef RIGIDENTITIES_H
#define RIGIDENTITIES_H

#include <QtNumeric>
#include <QString>
#include <QList>
#include <vector>
#include <QHash>
#include <QColor>

#include "freqmemory.h"
#include "packettypes.h"
#include "icomudpbase.h"

// Credit for parts of CIV list:
// http://www.docksideradio.com/Icom%20Radio%20Hex%20Addresses.htm

// 7850 and 7851 have the same commands and are essentially identical


enum model_kind {
    model7100 = 0x88,
    model7200 = 0x76,
    model7300 = 0x94,
    modelR8600 = 0x96,
    model7600 = 0x7A,
    model7610 = 0x98,
    model7700 = 0x74,
    model7800 = 0x6A,
    model7000 = 0x70,
    model7410 = 0x80,
    model7850 = 0x8E,
    model9700 = 0xA2,
    model703 = 0x68,
    model705 = 0xA4,
    model706 = 0x58,
    model718 = 0x5E,
    model736 = 0x40,
    model737 = 0x3C,
    model738 = 0x44,
    model746 = 0x56,
    model756 = 0x50,
    model756pro = 0x5C,
    model756proii = 0x64,
    model756proiii = 0x6E,
    model905 = 0xAC,
    model910h = 0x60,
    model9100 = 0x7C,
    modelUnknown = 0xFF
};



enum inputTypes{ inputMic=0,
                  inputACCA=1,
                  inputACCB=2,
                  inputUSB=3,
                  inputLAN=4,
                  inputMICACCA=5,
                  inputMICACCB=6,
                  inputACCAACCB=7,
                  inputMICACCAACCB=8,
                  inputSPDIF=9,
                  inputMICUSB=10,
                  inputAV=11,
                  inputMICAV=12,
                  inputACCUSB=13,
                  inputLINE=14,
                  inputMICUSBACC=15,
                  inputMICLINEACC=16,
                  inputMICLINE=17,
                  inputNone,
                  inputUnknown=0xff
};

struct rigInput {
    rigInput() : type(inputUnknown),reg(0), name(""), level(0) {}
    //rigInput(rigInput const &r): type(r.type), reg(r.reg), name(r.name), level(r.level) {};
    rigInput(inputTypes type) : type(type),reg(0) ,name(""),level(0) {}
    rigInput(inputTypes type, qint8 reg, QString name) : type(type), reg(reg), name(name), level(0){}
    inputTypes type;
    qint8 reg;
    QString name;
    uchar level;
    bool operator!=(const rigInput& o) const noexcept
    {
        return (type != o.type || reg != o.reg);
    }

    bool operator==(const rigInput& o) const noexcept
    {
        return (type == o.type && reg == o.reg);
    }

};



enum availableBands {
                band3cm = 0,
                band6cm,   //1
                band9cm,   //2
                band13cm,  //3
                band23cm,  //4
                band70cm,  //5
                band2m,    //6
                bandAir,    //7
                bandWFM,    //8
                band4m,     //9
                band6m,     //10
                band10m,    //11
                band12m,    //12
                band15m,    //13
                band17m,    //14
                band20m,    //15
                band30m,    //16
                band40m,    //17
                band60m,    //18
                band80m,    //19
                band160m,   //20
                band630m,   //21
                band2200m,  //22
                bandGen,     //23
                bandUnknown // 24
};

/*
enum centerSpansType {
    cs2p5k = 0,
    cs5k = 1,
    cs10k = 2,
    cs25k = 3,
    cs50k = 4,
    cs100k = 5,
    cs250k = 6,
    cs500k = 7,
    cs1M = 8,
    cs2p5M = 9,
    cs5M = 10,
    cs10M = 11,
    cs25M = 12,
};
*/

struct centerSpanData {
    centerSpanData() {}
    centerSpanData(uchar reg, QString name, unsigned int freq) :
        reg(reg), name(name), freq(freq){}
    uchar reg;
    QString name;
    unsigned int freq;

    bool operator==(const centerSpanData& o) const noexcept
    {
        return (reg == o.reg && freq == o.freq);
    }

    bool operator!=(const centerSpanData& o) const noexcept
    {
        return !(*this == o);
    }
};

struct bandType {
    bandType() {band=bandUnknown;}
    bandType(QString region, availableBands band, uchar bsr, quint64 lowFreq, quint64 highFreq, double range, int memGroup, qint8 bytes, bool ants, float power, QColor color, QString name, int offset) :
        region(region), band(band), bsr(bsr), lowFreq(lowFreq), highFreq(highFreq), range(range), memGroup(memGroup), bytes(bytes), ants(ants), power(power), color(color), name(name), offset(offset) {}

    QString region;
    availableBands band;
    uchar bsr;
    quint64 lowFreq;
    quint64 highFreq;
    rigMode_t defaultMode;
    double range;
    int memGroup;
    qint8 bytes;
    bool ants;
    float power;
    QColor color;
    QString name;
    qint64 newFreq=0;
    qint64 offset;

    bool operator==(const bandType& o) const noexcept
    {
        return (region == o.region && band == o.band && bsr == o.bsr);
    }

    bool operator!=(const bandType& o) const noexcept
    {
        return !(*this == o);
    }
};

// Used for setting/retrieving BSR information
struct bandStackType {
    bandStackType(): band(0),reg(1),freq(freqt()),data(0),mode(0),filter(0) {}
    bandStackType(uchar band, uchar reg): band(band),reg(reg), freq(), data(0), mode(0), filter(0) {}
    bandStackType(uchar band, uchar reg, freqt freq, uchar data, uchar mode, uchar filter):
        band(band), reg(reg), freq(freq), data(data), mode(mode), filter(filter) {};
    uchar band;
    uchar reg;
    freqt freq;
    uchar data;
    uchar mode;
    uchar filter;
    uchar sql;
    toneInfo tone;
    toneInfo tsql;

    bool operator==(const bandStackType& o) const noexcept
    {
        return (band == o.band && reg == o.reg);
    }

    bool operator!=(const bandStackType& o) const noexcept
    {
        return !(*this == o);
    }

};


struct filterType {
    filterType():num(0),name(""),modes(0) {}
    filterType(quint8 num, QString name, unsigned int modes) :
        num(num), name(name), modes(modes) {}

    quint8 num;
    QString name;
    unsigned int modes;

    bool operator==(const filterType& o) const noexcept
    {
        return (num == o.num);
    }

    bool operator!=(const filterType& o) const noexcept
    {
        return !(*this == o);
    }


};

struct genericType {
    genericType():num(0),name("") {}
    genericType(quint8 num, QString name) :
        num(num), name(name) {}
    quint8 num;
    QString name;

    bool operator==(const genericType& o) const noexcept
    {
        return (num == o.num);
    }

    bool operator!=(const genericType& o) const noexcept
    {
        return !(*this == o);
    }

};


// One AGC setting from the rig file. SetOnly entries can be sent but the rig
// never reports them (Kenwood "AGC ON"); ReadOnly entries are reported by the
// rig but cannot be selected (Yaesu AUTO-MID/AUTO-SLOW).
struct agcType {
    agcType() {}
    agcType(quint8 num, QString name, bool setOnly, bool readOnly) :
        num(num), name(name), setOnly(setOnly), readOnly(readOnly) {}
    quint8 num = 0;
    QString name;
    bool setOnly = false;
    bool readOnly = false;
};

struct widthsType {
    widthsType():bands(0),num(0),hz(0) {}
    widthsType(ushort bands, uchar num, ushort hz) : bands(bands),num(num),hz(hz) {}
    ushort bands;
    uchar num;
    ushort hz;
};

//model_kind determineRadioModel(quint8 rigID);

struct bsrRequest {
    availableBands band;
    int bsrPosition=1;
};

struct rigCapabilities {
    quint16 model;
    quint16 modelID = 0; //CIV address
    manufacturersType_t manufacturer=manufIcom;
    QString filename;
    int rigctlModel;
    QString modelName;

    bool hasLan; // OEM ethernet or wifi connection
    bool hasEthernet;
    bool hasWiFi;
    bool hasFDcomms;

    QVector<rigInput> inputs;

    bool hasSpectrum=true;
    // The scope frames carry the radio's status block (FT-710). Its values reach the cache from the
    // frames as well as from the periodic reads.
    bool scopeStatusBlock = false;
    quint8 spectSeqMax;
    quint16 spectAmpMax;
    quint16 spectLenMax;
    double spectDbPerDN = 0.5; // dB represented by one step (DN) of spectrum amplitude data
    quint8 numReceiver;
    quint8 numVFO;

    bool hasNB = false;
    QByteArray nbCommand;

    bool hasDD;
    bool hasDV;
    bool hasATU;

    bool hasCTCSS;
    bool hasDTCS;
    bool hasRepeaterModes = false;

    bool hasTransmit;
    // The radio's tone mode uses 1 for tone squelch and 2 for tone (Yaesu FT-710 CT),
    // the reverse of wfview's 1 = tone, 2 = tone squelch.
    bool toneSquelchIsOne = false;
    // In centre mode with split on, the radio centres its transmit spectrum on the transmit
    // frequency (TS-890S), so a scope axis that wfview works out must follow the TX VFO while
    // transmitting. Radios whose scope data carries its own range (Icom) don't need this.
    bool scopeCenterFollowsTx = false;
    bool hasPTTCommand;
    bool hasAttenuator;
    bool hasPreamp;
    bool hasAntennaSel;
    bool hasIFShift;
    bool hasTBPF;

    bool hasRXAntenna;

    bool hasSpecifyMainSubCmd = false; // 0x29
    bool hasVFOMS = false;
    bool hasVFOAB = true; // 0x07 [00||01]

    bool hasAdvancedRptrToneCmds = false;
    bool hasQuickSplitCommand = false;
    bool cwDecodeRequiresDisplay = false; // CW Decode Enable only works while CW Decode Display is on

    bool hasCommand29 = false;
    bool absoluteVFOFreq = false; // Selected/Unselected Freq address VFO A/B rather than the active VFO
    // Poll this many times slower while transmitting, on network connections
    // only (rig file SlowPollOnTx / SlowPollOnTxFactor). Heavy CAT traffic
    // during transmit makes some radios (TS-890S) glitch their LAN audio.
    bool slowPollOnTx = false;
    int slowPollOnTxFactor = 4;
    // How long the radio takes to play the network TX audio it has been sent
    // (rig file TxAudioBufferMs). PTT off waits this long after wfview sends
    // the last of it, so the end of a transmission is not cut off.
    int txAudioBufferMs = 100;

    QByteArray quickSplitCommand;
    QHash<funcs,funcType> commands;
    QHash<QByteArray,funcs> commandsReverse;

    std::vector <genericType> attenuators;
    std::vector <genericType> preamps;
    std::vector <agcType> agcModes;
    std::vector <genericType> antennas;
    std::vector <filterType> filters;
    std::vector <centerSpanData> scopeCenterSpans;
    std::vector <bandType> bands;
    std::vector <toneInfo> ctcss;
    std::vector <toneInfo> dtcs;
    std::vector <genericType> roofing;
    std::vector <genericType> scopeModes;
    std::vector <stepType> steps;
    std::vector <widthsType> widths;
    quint8 bsr[24] = {0};

    std::vector <modeInfo> modes;

    QByteArray transceiveCommand;
    quint8 guid[GUIDLEN] = { 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0 };
    quint32 baudRate = 0;   // serial port speed; 0 when not on a serial port
    quint16 memGroups;
    quint16 memories;
    quint16 memStart;
    QString memFormat;
    QVector<memParserFormat> memParser;
    quint16 satMemories;
    QString satFormat;
    QVector<memParserFormat> satParser;
    QVector<periodicType> periodic;
    QMap<int,double> meters[meterUnknown+1];
    double meterLines[meterUnknown+1];
};

constexpr int slowPollOnTxFactorMin = 1;
constexpr int slowPollOnTxFactorMax = 10;
constexpr int slowPollOnTxFactorDefault = 4;
constexpr int txAudioBufferMsMin = 0;
constexpr int txAudioBufferMsMax = 1000;
constexpr int txAudioBufferMsDefault = 100;

// The command queue interval to use: normalMs, or slowPollOnTxFactor times
// that while transmitting over a network connection on a rig whose rig file
// asks for it.
inline qint64 transmitPollInterval(qint64 normalMs, bool transmitting, bool network,
                                   bool slowPollOnTx, int factor)
{
    if (normalMs <= 0 || !transmitting || !network || !slowPollOnTx)
        return normalMs;
    return normalMs * qBound(slowPollOnTxFactorMin, factor, slowPollOnTxFactorMax);
}

inline uchar initialDataModeForRig(const rigCapabilities* caps)
{
    if (caps && !caps->commands.contains(funcDataMode) && !caps->commands.contains(funcDataModeWithFilter))
        return 0;

    return 0xff;
}

// The radio has a DATA setting on top of USB / LSB (rather than data modes of their
// own, such as USB-D or DATA-U). Icoms without the 1A 06 command set it in 26 00.
inline bool hasDataModeToggle(const rigCapabilities* caps)
{
    if (!caps)
        return false;
    if (caps->commands.contains(funcDataModeWithFilter) || caps->commands.contains(funcDataMode))
        return true;
    return caps->manufacturer == manufIcom && caps->commands.contains(funcSelectedMode) &&
           caps->commands.contains(funcDATA1Mod);
}

// The number of DATA levels (DATA1-DATA3) the radio's toggle has, 0 if it has none.
inline int dataModeLevels(const rigCapabilities* caps)
{
    if (!hasDataModeToggle(caps))
        return 0;
    if (caps->commands.contains(funcDATA3Mod))
        return 3;
    if (caps->commands.contains(funcDATA2Mod))
        return 2;
    return 1;
}

// The radio has data modes of their own, such as USB-D or DATA-U.
inline bool hasSeparateDataModes(const rigCapabilities* caps)
{
    if (!caps)
        return false;
    for (const modeInfo &m : caps->modes)
        if (m.mk == modeUSB_D || m.mk == modeLSB_D)
            return true;
    return false;
}

Q_DECLARE_METATYPE(manufacturersType_t)
Q_DECLARE_METATYPE(connectionType_t)
Q_DECLARE_METATYPE(udpPreferences)
Q_DECLARE_METATYPE(rigCapabilities)
Q_DECLARE_METATYPE(modeInfo)
Q_DECLARE_METATYPE(rigInput)
Q_DECLARE_METATYPE(filterType)
Q_DECLARE_METATYPE(inputTypes)
Q_DECLARE_METATYPE(genericType)
Q_DECLARE_METATYPE(bandType)
Q_DECLARE_METATYPE(bandStackType)
Q_DECLARE_METATYPE(widthsType)
Q_DECLARE_METATYPE(centerSpanData)
Q_DECLARE_METATYPE(yaesu_scope_data)



#endif // RIGIDENTITIES_H
