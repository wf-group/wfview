#include "lancodecs.h"

namespace {

const lanCodecInfo pcm16Bit1ch = {lanCodecPcm16Bit1ch, QT_TRANSLATE_NOOP("SettingsController", "LPCM 1ch 16bit"), true};
const lanCodecInfo pcm8Bit1ch = {lanCodecPcm8Bit1ch, QT_TRANSLATE_NOOP("SettingsController", "PCM 1ch 8bit"), true};
const lanCodecInfo uLaw1ch = {lanCodecULaw1ch, QT_TRANSLATE_NOOP("SettingsController", "uLaw 1ch 8bit"), true};
const lanCodecInfo pcm16Bit2ch = {lanCodecPcm16Bit2ch, QT_TRANSLATE_NOOP("SettingsController", "LPCM 2ch 16bit"), true};
const lanCodecInfo uLaw2ch = {lanCodecULaw2ch, QT_TRANSLATE_NOOP("SettingsController", "uLaw 2ch 8bit"), true};
const lanCodecInfo pcm8Bit2ch = {lanCodecPcm8Bit2ch, QT_TRANSLATE_NOOP("SettingsController", "PCM 2ch 8bit"), true};
const lanCodecInfo adpcm1chOem = {lanCodecAdpcm1ch, QT_TRANSLATE_NOOP("SettingsController", "ADPCM 1ch"), true};

const lanCodecInfo opus1ch = {lanCodecOpus1ch, QT_TRANSLATE_NOOP("SettingsController", "Opus 1ch"), false};
const lanCodecInfo opus2ch = {lanCodecOpus2ch, QT_TRANSLATE_NOOP("SettingsController", "Opus 2ch"), false};
const lanCodecInfo adpcm1ch = {lanCodecAdpcm1ch, QT_TRANSLATE_NOOP("SettingsController", "ADPCM 1ch"), false};

} // namespace

QList<lanCodecInfo> lanCodecs(manufacturersType_t manufacturer, bool tx)
{
    switch (manufacturer) {
    case manufKenwood:
        // ##VP1, ##VP2, and ##VP3 for a wfview server. One command sets both
        // directions, so RX and TX offer the same list.
        return {pcm16Bit1ch, adpcm1chOem, opus1ch};
    case manufYaesu:
        // Yaesu's audio formats have no 8 bit PCM.
        if (tx)
            return {pcm16Bit1ch, uLaw1ch, opus1ch, adpcm1ch};
        return {pcm16Bit1ch, uLaw1ch, pcm16Bit2ch, uLaw2ch, opus1ch, opus2ch, adpcm1ch};
    case manufIcom:
    default:
        if (tx)
            return {pcm16Bit1ch, pcm8Bit1ch, uLaw1ch, opus1ch, adpcm1ch};
        return {pcm16Bit1ch, pcm8Bit1ch, uLaw1ch, pcm16Bit2ch, uLaw2ch, pcm8Bit2ch, opus1ch, opus2ch, adpcm1ch};
    }
}

bool lanCodecSupported(manufacturersType_t manufacturer, quint8 codec, bool tx)
{
    const QList<lanCodecInfo> codecs = lanCodecs(manufacturer, tx);
    for (const lanCodecInfo &info : codecs) {
        if (info.codec == codec)
            return true;
    }
    return false;
}

QList<lanCodecInfo> lanRadioCodecs(manufacturersType_t manufacturer, bool tx)
{
    QList<lanCodecInfo> codecs;
    for (const lanCodecInfo &info : lanCodecs(manufacturer, tx)) {
        if (info.oem)
            codecs.append(info);
    }
    return codecs;
}

int lanCodecChannels(quint8 codec)
{
    switch (codec) {
    case lanCodecPcm8Bit2ch:
    case lanCodecPcm16Bit2ch:
    case lanCodecULaw2ch:
    case lanCodecOpus2ch:
        return 2;
    default:
        return 1;
    }
}

QString lanCodecKey(quint8 codec)
{
    switch (codec) {
    case lanCodecPcm16Bit1ch:
        return QStringLiteral("pcm16");
    case lanCodecPcm8Bit1ch:
        return QStringLiteral("pcm8");
    case lanCodecULaw1ch:
        return QStringLiteral("ulaw");
    case lanCodecPcm16Bit2ch:
        return QStringLiteral("pcm16-2ch");
    case lanCodecPcm8Bit2ch:
        return QStringLiteral("pcm8-2ch");
    case lanCodecULaw2ch:
        return QStringLiteral("ulaw-2ch");
    default:
        return QString();
    }
}

quint8 lanCodecFromKey(const QString &key)
{
    const QString wanted = key.trimmed();
    for (quint8 codec : {lanCodecPcm16Bit1ch, lanCodecPcm8Bit1ch, lanCodecULaw1ch,
                         lanCodecPcm16Bit2ch, lanCodecPcm8Bit2ch, lanCodecULaw2ch}) {
        if (wanted.compare(lanCodecKey(codec), Qt::CaseInsensitive) == 0)
            return codec;
    }
    return 0;
}

bool lanSanitizeCodecs(manufacturersType_t manufacturer, quint8 *rxCodec, quint8 *txCodec)
{
    if (rxCodec == nullptr || txCodec == nullptr)
        return false;

    const quint8 oldRx = *rxCodec;
    const quint8 oldTx = *txCodec;

    if (!lanCodecSupported(manufacturer, *rxCodec, false))
        *rxCodec = lanCodecDefault;

    if (manufacturer == manufKenwood)
        *txCodec = *rxCodec;
    else if (!lanCodecSupported(manufacturer, *txCodec, true))
        *txCodec = lanCodecDefault;

    return *rxCodec != oldRx || *txCodec != oldTx;
}

quint8 kenwoodVoipModeForCodec(quint8 codec)
{
    switch (codec) {
    case lanCodecAdpcm1ch:
        return 2;
    case lanCodecOpus1ch:
        return 3;
    default:
        return 1;
    }
}

quint8 kenwoodJitterBufferForLatency(int latencyMs)
{
    for (quint8 step : {4, 10, 25}) {
        if (latencyMs <= step * 20)
            return step;
    }
    return 40;
}
