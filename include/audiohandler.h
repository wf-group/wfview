#ifndef AUDIOHANDLER_H
#define AUDIOHANDLER_H

/* QT Headers */
#include <QObject>
#include <QByteArray>
#include <QMutex>
#include <QtEndian>
#include <QtMath>
#include <QThread>
#include <QTime>
#include <QMap>
#include <QDebug>
#include <QTimer>

/* QT Audio Headers */
#include <QAudioOutput>
#include <QAudioFormat>

#if (QT_VERSION < QT_VERSION_CHECK(6,0,0))
#include <QAudioDeviceInfo>
#include <QAudioInput>
#include <QAudioOutput>
#else
#include <QMediaDevices>
#include <QAudioDevice>
#include <QAudioSource>
#include <QAudioSink>
#endif

#include <QIODevice>


/* wfview Packet types */
#include "packettypes.h"

/* Logarithmic taper for volume control */
#include "audiotaper.h"

#include "audiohandlerbase.h"
#include "audiohandlerqtinput.h"
#include "audiohandlerqtoutput.h"
#include "audiohandlerrtinput.h"
#include "audiohandlerrtoutput.h"
#include "audiohandlerpainput.h"
#include "audiohandlerpaoutput.h"
#include "audiohandlertciinput.h"
#include "audiohandlertcioutput.h"
#include "audiohandlerradiostream.h"

/* Audio converter class*/
#include "audioconverter.h"

// A handler for an audio system: input (capture) or output (playback).
// Null for an audio system with no handler of that kind.
inline audioHandlerBase *newAudioHandler(audioType type, bool input)
{
    switch (type) {
    case qtAudio:
        return input ? static_cast<audioHandlerBase *>(new audioHandlerQtInput())
                     : static_cast<audioHandlerBase *>(new audioHandlerQtOutput());
    case portAudio:
        return input ? static_cast<audioHandlerBase *>(new audioHandlerPaInput())
                     : static_cast<audioHandlerBase *>(new audioHandlerPaOutput());
    case rtAudio:
        return input ? static_cast<audioHandlerBase *>(new audioHandlerRtInput())
                     : static_cast<audioHandlerBase *>(new audioHandlerRtOutput());
    case radioStreamAudio:
        return input ? static_cast<audioHandlerBase *>(new audioHandlerRadioStreamInput())
                     : static_cast<audioHandlerBase *>(new audioHandlerRadioStreamOutput());
    }
    return nullptr;
}


#endif // AUDIOHANDLER_H
