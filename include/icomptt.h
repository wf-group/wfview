#ifndef ICOMPTT_H
#define ICOMPTT_H

#include <QByteArray>

// Recognizes the CI-V PTT command (0x1C 0x00), which wfview has to act on
// itself when the radio is keyed with RTS or DTR, or has no such command.
namespace icomPtt {

enum class Kind { None, Query, On, Off };

// command: the bytes between the addresses and the final FD, with or without
// the command 29 (receiver) prefix.
inline Kind parseCommand(const QByteArray &command)
{
    const int start = (command.size() > 2 && quint8(command.at(0)) == 0x29) ? 2 : 0;
    const int size = command.size() - start;
    if ((size != 2 && size != 3) || quint8(command.at(start)) != 0x1c || command.at(start + 1) != 0)
        return Kind::None;
    if (size == 2)
        return Kind::Query;
    return command.at(start + 2) ? Kind::On : Kind::Off;
}

// frame: one complete frame, FE FE to from command... FD.
inline Kind parseFrame(const QByteArray &frame)
{
    if (frame.size() < 7 || quint8(frame.at(0)) != 0xfe || quint8(frame.at(1)) != 0xfe
        || quint8(frame.at(frame.size() - 1)) != 0xfd)
        return Kind::None;
    return parseCommand(frame.mid(4, frame.size() - 5));
}

// A reply to frame, as the radio would send it.
inline QByteArray reply(const QByteArray &frame, const QByteArray &body)
{
    QByteArray out("\xfe\xfe");
    out.append(frame.at(3));
    out.append(frame.at(2));
    out.append(body);
    out.append(char(0xfd));
    return out;
}

inline QByteArray statusReply(const QByteArray &query, bool transmitting)
{
    return reply(query, query.mid(4, query.size() - 5) + QByteArray(1, char(transmitting ? 1 : 0)));
}

} // namespace icomPtt

#endif // ICOMPTT_H
