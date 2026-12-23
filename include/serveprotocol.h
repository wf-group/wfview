#ifndef SERVEPROTOCOL_H
#define SERVEPROTOCOL_H

#include <QSettings>
#include <QString>

// How wfserver's clients reach it. One at a time: the services share the
// radio's audio devices, each in its own format.
enum class ServeProtocol {
    Native,         // the radio maker's own network protocol
    WfShare,        // wfshare calls through a PBX
    WfShareDirect   // wfshare calls straight to this computer
};

namespace serveProtocol {

// The value of ServeProtocol in the settings file.
inline QString key(ServeProtocol protocol)
{
    switch (protocol) {
    case ServeProtocol::WfShare:
        return QStringLiteral("wfshare");
    case ServeProtocol::WfShareDirect:
        return QStringLiteral("wfshare-direct");
    case ServeProtocol::Native:
        break;
    }
    return QStringLiteral("native");
}

inline bool parse(const QString &text, ServeProtocol *protocol)
{
    const QString wanted = text.trimmed().toLower();
    for (const ServeProtocol candidate :
         { ServeProtocol::Native, ServeProtocol::WfShare, ServeProtocol::WfShareDirect }) {
        if (wanted == key(candidate)) {
            *protocol = candidate;
            return true;
        }
    }
    return false;
}

// Reads the choice from the settings' current group ("Server"). Settings files
// from before ServeProtocol have a switch for each kind of wfshare instead.
// Those are also used for an unknown value; *known says if there was one.
inline ServeProtocol read(const QSettings &settings, bool *known = nullptr)
{
    ServeProtocol protocol = ServeProtocol::Native;
    const bool found = parse(settings.value(QStringLiteral("ServeProtocol")).toString(), &protocol);
    if (known != nullptr) {
        *known = found;
    }
    if (found) {
        return protocol;
    }
    if (settings.value(QStringLiteral("WfShareDirectEnabled"), false).toBool()) {
        return ServeProtocol::WfShareDirect;
    }
    if (settings.value(QStringLiteral("WfShareEnabled"), false).toBool()) {
        return ServeProtocol::WfShare;
    }
    return ServeProtocol::Native;
}

} // namespace serveProtocol

#endif // SERVEPROTOCOL_H
