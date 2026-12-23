#ifndef CLIENTPTT_H
#define CLIENTPTT_H

#include <QByteArray>
#include <QList>

#include "icomptt.h"
#include "wfviewtypes.h"

// Remembers which network client keyed which radio, so that a server can
// return the radio to receive if that client goes away.
//
// "Silent" here means that no network packets arrive from the client. It has
// nothing to do with whether there is any audio.
class clientPtt
{
public:
    // A keyed client is taken as lost after this long without a packet.
    static constexpr qint64 lostClientMs = 5000;
    // Kenwood's protocol has no heartbeat. The limit applies only to a client
    // that was still sending this long after it keyed the radio.
    static constexpr qint64 provenSenderMs = 2000;

    // What to send to the radio to end a transmission.
    struct Unkey {
        const void *radio;
        QByteArray command;
    };

    // Data from a client, on its way to the radio.
    void command(manufacturersType_t manufacturer, const void *client, const void *radio,
                 const QByteArray &data, qint64 nowMs)
    {
        const char end = manufacturer == manufIcom ? char(0xfd) : ';';
        const QList<QByteArray> parts = data.split(end);
        for (const QByteArray &part : parts) {
            const Ptt ptt = parse(manufacturer, part);
            if (ptt.kind == icomPtt::Kind::Off)
                remove(radio, ptt.control);
            else if (ptt.kind == icomPtt::Kind::On)
                add(client, radio, ptt, nowMs, manufacturer != manufKenwood);
        }
    }

    // Anything arrived from this client.
    void heard(const void *client, qint64 nowMs)
    {
        for (Entry &e : entries) {
            if (e.client != client)
                continue;
            e.lastHeard = nowMs;
            if (nowMs - e.keyedAt >= provenSenderMs)
                e.limited = true;
        }
    }

    // The client logged out or its connection ended.
    QList<Unkey> takeClient(const void *client)
    {
        return take([client](const Entry &e) { return e.client == client; });
    }

    // Clients that went silent while keyed.
    QList<Unkey> takeLost(qint64 nowMs)
    {
        return take([nowMs](const Entry &e) { return e.limited && nowMs - e.lastHeard >= lostClientMs; });
    }

    QList<Unkey> takeAll()
    {
        return take([](const Entry &) { return true; });
    }

    bool isEmpty() const { return entries.isEmpty(); }

private:
    // Yaesu radios have two PTT controls, and each must be turned off itself.
    enum class Control { Ptt, Mox };

    struct Ptt {
        icomPtt::Kind kind = icomPtt::Kind::None;
        Control control = Control::Ptt;
        QByteArray unkey;
    };

    struct Entry {
        const void *client;
        const void *radio;
        Control control;
        QByteArray unkey;
        qint64 keyedAt;
        qint64 lastHeard;
        bool limited;
    };

    // part: one command, without its terminator.
    static Ptt parse(manufacturersType_t manufacturer, const QByteArray &part)
    {
        Ptt ptt;
        if (manufacturer == manufIcom) {
            const qsizetype preamble = part.lastIndexOf(char(0xfe));
            if (preamble < 0)
                return ptt;
            QByteArray frame = QByteArray("\xfe\xfe") + part.mid(preamble + 1) + char(0xfd);
            ptt.kind = icomPtt::parseFrame(frame);
            if (ptt.kind == icomPtt::Kind::On) {
                frame[frame.size() - 2] = char(0);
                ptt.unkey = frame;
            }
            return ptt;
        }

        const QByteArray text = part.trimmed().toUpper();
        const bool hasDigit = text.size() == 3 && text.at(2) >= '0' && text.at(2) <= '9';
        if (manufacturer == manufKenwood) {
            // TX, TX0 (mic), TX1 (data) and TX2 (tune) all transmit.
            if (text == "TX" || (text.startsWith("TX") && hasDigit))
                ptt.kind = icomPtt::Kind::On;
            else if (text == "RX")
                ptt.kind = icomPtt::Kind::Off;
            ptt.unkey = "RX;";
        } else if (manufacturer == manufYaesu && hasDigit && (text.startsWith("TX") || text.startsWith("MX"))) {
            // Without a digit these ask for the state.
            ptt.kind = text.at(2) == '0' ? icomPtt::Kind::Off : icomPtt::Kind::On;
            ptt.control = text.startsWith("MX") ? Control::Mox : Control::Ptt;
            ptt.unkey = text.left(2) + "0;";
        }
        return ptt;
    }

    void add(const void *client, const void *radio, const Ptt &ptt, qint64 nowMs, bool limited)
    {
        for (const Entry &e : entries) {
            // Repeated by the same client: it is still the same transmission.
            if (e.client == client && e.radio == radio && e.control == ptt.control)
                return;
        }
        // The last client to key the radio is the one that has to stay.
        remove(radio, ptt.control);
        entries.append({ client, radio, ptt.control, ptt.unkey, nowMs, nowMs, limited });
    }

    // Any client may unkey the radio.
    void remove(const void *radio, Control control)
    {
        for (qsizetype i = entries.size() - 1; i >= 0; --i) {
            if (entries.at(i).radio == radio && entries.at(i).control == control)
                entries.removeAt(i);
        }
    }

    template <typename Match> QList<Unkey> take(Match match)
    {
        QList<Unkey> taken;
        for (qsizetype i = entries.size() - 1; i >= 0; --i) {
            if (match(entries.at(i))) {
                taken.append({ entries.at(i).radio, entries.at(i).unkey });
                entries.removeAt(i);
            }
        }
        return taken;
    }

    QList<Entry> entries;
};

#endif // CLIENTPTT_H
