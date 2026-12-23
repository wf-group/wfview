#ifdef BUILD_WFSERVER

#include "serverwizard.h"
#include "serveprotocol.h"

#include <iostream>
#include <memory>
#include <string>
#include <utility>

#include <QCoreApplication>
#include <QSettings>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QStandardPaths>
#include <QHostInfo>
#include <QHostAddress>
#include <QAbstractSocket>
#include <QNetworkInterface>
#include <QSerialPortInfo>
#include <QUuid>
#include <QFontMetrics>
#include <QFont>

#include "audiodevices.h"
#include "wfviewtypes.h"
#include "icomudpbase.h" // passcode()
#include "lancodecs.h"
#include "serverlisten.h"

namespace {

QString prompt(const QString& msg)
{
    std::cout << msg.toStdString() << std::flush;
    std::string line;
    if (!std::getline(std::cin, line)) {
        std::cout << "\nInput closed, aborting.\n";
        std::exit(1);
    }
    return QString::fromStdString(line).trimmed();
}

bool isPrintableAscii(const QString& s)
{
    for (QChar c : s) {
        if (c.unicode() < 0x20 || c.unicode() > 0x7E) return false;
    }
    return true;
}

QString promptConstrained(const QString& msg, int maxLen, bool allowSpaces)
{
    while (true) {
        QString s = prompt(msg);
        if (s.isEmpty()) {
            std::cout << "Value required.\n";
            continue;
        }
        if (s.length() > maxLen) {
            std::cout << "Too long (max " << maxLen << " characters).\n";
            continue;
        }
        if (!isPrintableAscii(s)) {
            std::cout << "Only printable ASCII characters allowed.\n";
            continue;
        }
        if (!allowSpaces && s.contains(' ')) {
            std::cout << "Spaces are not allowed.\n";
            continue;
        }
        return s;
    }
}

QString promptConstrainedDefault(const QString& msg, const QString& def, int maxLen, bool allowSpaces)
{
    while (true) {
        QString s = prompt(QString("%1 [%2]: ").arg(msg, def));
        if (s.isEmpty()) {
            s = def;
        }
        if (s.isEmpty()) {
            std::cout << "Value required.\n";
            continue;
        }
        if (s.length() > maxLen) {
            std::cout << "Too long (max " << maxLen << " characters).\n";
            continue;
        }
        if (!isPrintableAscii(s)) {
            std::cout << "Only printable ASCII characters allowed.\n";
            continue;
        }
        if (!allowSpaces && s.contains(' ')) {
            std::cout << "Spaces are not allowed.\n";
            continue;
        }
        return s;
    }
}

bool promptYesNo(const QString& msg, bool def)
{
    const QString suffix = def ? QStringLiteral(" [Y/n]: ") : QStringLiteral(" [y/N]: ");
    while (true) {
        const QString s = prompt(msg + suffix);
        if (s.isEmpty()) {
            return def;
        }
        if (s.compare("y", Qt::CaseInsensitive) == 0 || s.compare("yes", Qt::CaseInsensitive) == 0) {
            return true;
        }
        if (s.compare("n", Qt::CaseInsensitive) == 0 || s.compare("no", Qt::CaseInsensitive) == 0) {
            return false;
        }
        std::cout << "Please enter y or n.\n";
    }
}

int promptPort(const QString& label, int def)
{
    while (true) {
        QString s = prompt(QString("  %1 [%2]: ").arg(label).arg(def));
        if (s.isEmpty()) return def;
        bool ok = false;
        int v = s.toInt(&ok);
        if (ok && v > 0 && v < 65536) return v;
        std::cout << "Enter a valid port number (1-65535).\n";
    }
}

// One of the audio formats the radio itself offers on its network port.
quint8 promptLanAudioFormat(const QString& header, manufacturersType_t manufacturer, bool tx, quint8 def)
{
    const QList<lanCodecInfo> codecs = lanRadioCodecs(manufacturer, tx);
    int defaultIndex = 0;
    std::cout << header.toStdString() << "\n";
    for (int i = 0; i < codecs.size(); ++i) {
        std::cout << "  [" << i << "] " << codecs[i].label << "\n";
        if (codecs[i].codec == def) defaultIndex = i;
    }
    while (true) {
        const QString s = prompt(QString("Enter selection [%1]: ").arg(defaultIndex));
        if (s.isEmpty()) return codecs[defaultIndex].codec;
        bool ok = false;
        const int v = s.toInt(&ok);
        if (ok && v >= 0 && v < codecs.size()) return codecs[v].codec;
        std::cout << "Invalid selection.\n";
    }
}

QString manufacturerName(manufacturersType_t manufacturer)
{
    switch (manufacturer) {
    case manufIcom:
        return QStringLiteral("Icom");
    case manufKenwood:
        return QStringLiteral("Kenwood");
    case manufYaesu:
        return QStringLiteral("Yaesu");
    default:
        return QStringLiteral("Icom");
    }
}

manufacturersType_t normalizeManufacturer(int value)
{
    switch (value) {
    case manufIcom:
    case manufKenwood:
    case manufYaesu:
        return static_cast<manufacturersType_t>(value);
    default:
        return manufIcom;
    }
}

manufacturersType_t promptManufacturer(manufacturersType_t existingManufacturer, bool replaceAll)
{
    const manufacturersType_t defaultManufacturer = replaceAll ? manufIcom : existingManufacturer;

    std::cout << "\nRadio manufacturer:\n";
    std::cout << "  [0] Icom\n";
    std::cout << "  [1] Kenwood\n";
    std::cout << "  [2] Yaesu\n";
    if (!replaceAll) {
        std::cout << "  [K] keep current (" << manufacturerName(existingManufacturer).toStdString() << ")\n";
    }

    while (true) {
        const QString s = prompt(QString("Enter selection [%1]: ").arg(static_cast<int>(defaultManufacturer)));
        if (s.isEmpty()) {
            return defaultManufacturer;
        }
        if (!replaceAll && s.compare("k", Qt::CaseInsensitive) == 0) {
            return existingManufacturer;
        }

        bool ok = false;
        const int value = s.toInt(&ok);
        if (ok && value >= static_cast<int>(manufIcom) && value <= static_cast<int>(manufYaesu)) {
            return static_cast<manufacturersType_t>(value);
        }

        std::cout << "Enter 0, 1, or 2.\n";
    }
}

int defaultControlPort(manufacturersType_t manufacturer)
{
    switch (manufacturer) {
    case manufKenwood:
        return 60000;
    case manufYaesu:
        return 50000;
    case manufIcom:
    default:
        return 50001;
    }
}

int defaultCivPort(manufacturersType_t manufacturer)
{
    switch (manufacturer) {
    case manufYaesu:
        return 50001;
    case manufIcom:
    case manufKenwood:
    default:
        return 50002;
    }
}

int defaultAudioPort(manufacturersType_t manufacturer)
{
    switch (manufacturer) {
    case manufKenwood:
        return 60001;
    case manufYaesu:
        return 50002;
    case manufIcom:
    default:
        return 50003;
    }
}

int defaultScopePort(manufacturersType_t manufacturer)
{
    switch (manufacturer) {
    case manufYaesu:
        return 50003;
    case manufIcom:
    case manufKenwood:
    default:
        return 50004;
    }
}

QString resolveSettingsPath(const QString& settingsFile)
{
    if (settingsFile.isNull() || settingsFile.isEmpty()) {
        QSettings probe;
        return probe.fileName();
    }
    QFileInfo info(settingsFile);
    if (info.isAbsolute()) return settingsFile;
    QString path = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (path.isEmpty()) path = QDir::homePath();
    return path + "/" + info.fileName();
}

QSettings* openSettings(const QString& settingsFile)
{
    auto withUtf8Codec = [](QSettings* settings) {
#if (QT_VERSION < QT_VERSION_CHECK(6,0,0))
        settings->setIniCodec("UTF-8");
#endif
        return settings;
    };

    if (settingsFile.isNull() || settingsFile.isEmpty()) {
        return new QSettings();
    }
    QFileInfo info(settingsFile);
    if (info.isAbsolute()) {
        return withUtf8Codec(new QSettings(settingsFile, QSettings::IniFormat));
    }
    QString path = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (path.isEmpty()) path = QDir::homePath();
    return withUtf8Codec(new QSettings(path + "/" + info.fileName(), QSettings::IniFormat));
}

int selectFromList(const QString& header, const QStringList& items)
{
    std::cout << header.toStdString() << "\n";
    for (int i = 0; i < items.size(); ++i) {
        std::cout << "  [" << i << "] " << items[i].toStdString() << "\n";
    }
    while (true) {
        QString s = prompt("Enter selection number: ");
        bool ok = false;
        int v = s.toInt(&ok);
        if (ok && v >= 0 && v < items.size()) return v;
        std::cout << "Invalid selection.\n";
    }
}

// Returns -2 if user entered "Q" to re-pick audio system.
int selectAudioDevice(const QString& header, const QStringList& items, const QString& footer = QString())
{
    std::cout << header.toStdString() << "\n";
    for (int i = 0; i < items.size(); ++i) {
        std::cout << "  [" << i << "] " << items[i].toStdString() << "\n";
    }
    std::cout << "  [Q] Re-select audio backend\n";
    if (!footer.isEmpty()) {
        std::cout << footer.toStdString() << "\n";
    }
    while (true) {
        QString s = prompt("Enter selection number (or Q): ");
        if (s.compare("q", Qt::CaseInsensitive) == 0) return -2;
        bool ok = false;
        int v = s.toInt(&ok);
        if (ok && v >= 0 && v < items.size()) return v;
        std::cout << "Invalid selection.\n";
    }
}

QString selectListenAddress(const QString& existingAddress, bool replaceAll)
{
    struct ListenOption {
        QString label;
        QString value;
    };

    QList<ListenOption> options;
    QList<ListenOption> ipv6Options;
    QStringList seen;
    const QList<QNetworkInterface> interfaces = QNetworkInterface::allInterfaces();
    for (const QNetworkInterface& netInterface : interfaces) {
        const QNetworkInterface::InterfaceFlags flags = netInterface.flags();
        if (!(flags & QNetworkInterface::IsUp) ||
            !(flags & QNetworkInterface::IsRunning) ||
            (flags & QNetworkInterface::IsLoopBack)) {
            continue;
        }

        const QList<QNetworkAddressEntry> entries = netInterface.addressEntries();
        for (const QNetworkAddressEntry& entry : entries) {
            const QHostAddress address = entry.ip();
            if (address.isLoopback() || address.isNull()) {
                continue;
            }

            const QString value = address.toString();
            if (seen.contains(value))
                continue;

            seen.append(value);
            ListenOption option{
                QStringLiteral("%1 (%2)").arg(netInterface.humanReadableName(), value),
                value
            };
            if (address.protocol() == QAbstractSocket::IPv4Protocol)
                options.append(option);
            else if (address.protocol() == QAbstractSocket::IPv6Protocol)
                ipv6Options.append(option);
        }
    }
    for (const ListenOption& option : std::as_const(ipv6Options))
        options.append(option);

    options.prepend({ QStringLiteral("all IPv6 interfaces (::)"), serverListen::allIPv6() });
    options.prepend({ QStringLiteral("all IPv4 interfaces (0.0.0.0)"), serverListen::allIPv4() });
    options.prepend({ QStringLiteral("all interfaces, IPv4 and IPv6"), serverListen::allInterfaces() });

    std::cout << "\nServer listen interface.\n";
    std::cout << "  [A] automatic (prefer a non-loopback IPv4 interface, then IPv6)\n";
    for (int i = 0; i < options.size(); ++i) {
        std::cout << "  [" << i << "] " << options[i].label.toStdString() << "\n";
    }
    if (!replaceAll) {
        const QString current = existingAddress.trimmed().isEmpty()
                                    ? QStringLiteral("automatic")
                                    : existingAddress.trimmed();
        std::cout << "  [K] keep current (" << current.toStdString() << ")\n";
    }

    while (true) {
        const QString s = prompt("Enter selection: ");
        if (s.isEmpty() || s.compare("a", Qt::CaseInsensitive) == 0) {
            return QString();
        }
        if (!replaceAll && s.compare("k", Qt::CaseInsensitive) == 0) {
            return existingAddress;
        }
        if (s.compare(serverListen::allInterfaces(), Qt::CaseInsensitive) == 0) {
            return serverListen::allInterfaces();
        }

        bool ok = false;
        const int v = s.toInt(&ok);
        if (ok && v >= 0 && v < options.size()) {
            return options[v].value;
        }

        QHostAddress manual(s);
        if (!manual.isNull() && !manual.isLoopback()) {
            return manual.toString();
        }

        std::cout << "Invalid selection. Enter A, a listed number, \"any\", or an IPv4/IPv6 address.\n";
    }
}

} // namespace

namespace serverwizard {

int run(const QString& settingsFile)
{
    const QString resolvedPath = resolveSettingsPath(settingsFile);
    std::unique_ptr<QSettings> existing(openSettings(settingsFile));

    std::cout << "\n=== wfserver interactive setup wizard ===\n";
    std::cout << "Settings file: " << resolvedPath.toStdString() << "\n\n";

    const bool hasExistingSettings = QFileInfo::exists(resolvedPath) ||
                                     !existing->allKeys().isEmpty() ||
                                     !existing->childGroups().isEmpty();
    bool replaceAll = true;
    if (hasExistingSettings) {
        std::cout << "Existing configuration found.\n";
        while (true) {
            const QString c = prompt("Choose [M]odify existing, [R]eplace all, or [Q]uit [M]: ");
            if (c.isEmpty() || c.compare("m", Qt::CaseInsensitive) == 0) {
                replaceAll = false;
                break;
            }
            if (c.compare("r", Qt::CaseInsensitive) == 0) {
                replaceAll = true;
                break;
            }
            if (c.compare("q", Qt::CaseInsensitive) == 0) {
                std::cout << "Aborted. No changes made.\n";
                return 1;
            }
            std::cout << "Invalid selection.\n";
        }
    }
    if (replaceAll) {
        std::cout << "WARNING: replace mode will ERASE any existing configuration at the\n";
        std::cout << "above path and replace it with the values you enter here.\n";
        if (!promptYesNo("Continue in replace mode?", false)) {
            std::cout << "Aborted. No changes made.\n";
            return 1;
        }
    }

    const int existingAudioSystem = existing->value("AudioSystem", 0).toInt();
    const manufacturersType_t existingManufacturer =
        normalizeManufacturer(existing->value("Manufacturer", static_cast<int>(manufIcom)).toInt());
    int existingNumRadios = existing->beginReadArray("Radios");
    existing->setArrayIndex(0);
    const QString existingSerialPort = existing->value("SerialPortRadio", "auto").toString();
    const quint32 existingBaud = existing->value("SerialPortBaud", 115200).toUInt();
    const int existingPttType = existing->value("PTTType", int(pttCIV)).toInt();
    const bool existingForceRts = existing->value("ForceRTSasPTT", existingPttType == int(pttRTS)).toBool();
    const QString existingRigName = existing->value("RigName", "IC-7300").toString();
    const QVariant existingCivVariant = existing->value("RigCIVuInt");
    const int existingWaterfallFormat = existing->value("WaterfallFormat", 0).toInt();
    const QString existingRxName = existing->value("AudioInput", "default").toString();
    const QString existingTxName = existing->value("AudioOutput", "default").toString();
    const QString existingGuid = existing->value("GUID", QUuid::createUuid().toString()).toString();
    const bool existingLan = existing->value("Connection", "serial").toString().trimmed()
                                 .compare("lan", Qt::CaseInsensitive) == 0;
    const QString existingLanAddress = existing->value("LanAddress", QString()).toString();
    const QVariant existingLanControlPort = existing->value("LanControlPort");
    const QVariant existingLanSerialPort = existing->value("LanSerialPort");
    const QVariant existingLanAudioPort = existing->value("LanAudioPort");
    const QVariant existingLanScopePort = existing->value("LanScopePort");
    const QString existingLanUsername = existing->value("LanUsername", QString()).toString();
    const QString existingLanPassword = existing->value("LanPassword", QString()).toString();
    const bool existingLanAdmin = existing->value("LanAdminLogin", false).toBool();
    const quint8 existingLanRxCodec = lanCodecFromKey(existing->value("LanRxAudioFormat").toString());
    const quint8 existingLanTxCodec = lanCodecFromKey(existing->value("LanTxAudioFormat").toString());
    existing->endArray();
    Q_UNUSED(existingNumRadios)
    existing->beginGroup("Server");
    const int existingControlPort = existing->value("ServerControlPort", 50001).toInt();
    const int existingCivPort = existing->value("ServerCivPort", 50002).toInt();
    const int existingAudioPort = existing->value("ServerAudioPort", 50003).toInt();
    const int existingScopePort = existing->value("ServerScopePort", 50004).toInt();
    const QString existingListenAddress = existing->value("ServerListenAddress", QString()).toString();
    const ServeProtocol existingProtocol = serveProtocol::read(*existing);
    const QString existingWfShareHost = existing->value("WfShareHost", "pbx.wfshare.org").toString();
    const int existingWfSharePort = existing->value("WfSharePort", 4569).toInt();
    const QString existingWfShareUsername = existing->value("WfShareUsername", "").toString();
    const QString existingWfSharePassword = existing->value("WfSharePassword", "").toString();
    const int existingWfShareDirectPort = existing->value("WfShareDirectPort", 4569).toInt();
    existing->beginReadArray("Users");
    existing->setArrayIndex(0);
    const QString existingUsername = existing->value("Username", "user").toString();
    const QString existingEncodedPassword = existing->value("Password", "").toString();
    const int existingUserType = existing->value("UserType", 0).toInt();
    existing->endArray();
    existing->endGroup();

    const manufacturersType_t manufacturer = promptManufacturer(existingManufacturer, replaceAll);
    const QString manufacturerLabel = manufacturerName(manufacturer);

    // --- Radio connection ---
    // A network radio (for example an IC-705 on Wi-Fi) is reached over its own
    // LAN interface and re-served from here. Its audio comes over the network
    // too, so the serial port, PTT and sound device questions are skipped.
    std::cout << "\nHow is the radio connected to this computer?\n";
    std::cout << "  [0] Serial / USB\n";
    std::cout << "  [1] Network (the radio's own LAN or Wi-Fi interface)\n";
    bool lanRadio = !replaceAll && existingLan;
    while (true) {
        QString s = prompt(QString("Enter selection [%1]: ").arg(lanRadio ? 1 : 0));
        if (s.isEmpty()) break;
        if (s == QLatin1String("0")) { lanRadio = false; break; }
        if (s == QLatin1String("1")) { lanRadio = true; break; }
        std::cout << "Enter 0 or 1.\n";
    }

    QString lanAddress = replaceAll ? QString() : existingLanAddress;
    auto lanPortDefault = [&](const QVariant &existingValue, int fallback) {
        return (!replaceAll && existingValue.isValid()) ? existingValue.toInt() : fallback;
    };
    int lanControlPort = lanPortDefault(existingLanControlPort, defaultControlPort(manufacturer));
    int lanSerialPort = lanPortDefault(existingLanSerialPort, defaultCivPort(manufacturer));
    int lanAudioPort = lanPortDefault(existingLanAudioPort, defaultAudioPort(manufacturer));
    int lanScopePort = lanPortDefault(existingLanScopePort, defaultScopePort(manufacturer));
    QString lanUsername = replaceAll ? QString() : existingLanUsername;
    QString lanPassword = replaceAll ? QString() : existingLanPassword;
    bool lanAdmin = replaceAll ? false : existingLanAdmin;
    quint8 lanRxCodec = replaceAll ? lanCodecDefault : existingLanRxCodec;
    quint8 lanTxCodec = replaceAll ? lanCodecDefault : existingLanTxCodec;
    if (lanRadio) {
        std::cout << "\nNetwork radio connection (the radio's own network settings):\n";
        while (true) {
            QString s = prompt(lanAddress.isEmpty()
                                   ? QStringLiteral("Radio hostname or IP address: ")
                                   : QString("Radio hostname or IP address [%1]: ").arg(lanAddress));
            if (!s.isEmpty()) lanAddress = s.trimmed();
            if (!lanAddress.isEmpty()) break;
            std::cout << "Value required.\n";
        }
        lanControlPort = promptPort("Radio control port", lanControlPort);
        if (manufacturer == manufIcom) {
            lanSerialPort = promptPort("Radio CI-V port", lanSerialPort);
            lanAudioPort = promptPort("Radio audio port", lanAudioPort);
        } else if (manufacturer == manufYaesu) {
            lanSerialPort = promptPort("Radio CAT port", lanSerialPort);
            lanAudioPort = promptPort("Radio audio port", lanAudioPort);
            lanScopePort = promptPort("Radio scope port", lanScopePort);
        }
        lanUsername = promptConstrainedDefault("Radio network username", lanUsername, 32, false);
        QString newPassword = prompt(lanPassword.isEmpty()
                                         ? QStringLiteral("Radio network password: ")
                                         : QStringLiteral("Radio network password [keep current]: "));
        if (!newPassword.isEmpty()) {
            lanPassword = newPassword;
        } else if (lanPassword.isEmpty()) {
            std::cout << "Value required.\n";
            lanPassword = promptConstrained("Radio network password: ", 64, false);
        }
        if (manufacturer == manufIcom) {
            std::cout << "\nReceive audio format from the radio. With a 2ch format, a radio with two\n";
            std::cout << "receivers (IC-7610, IC-9700) sends main on the left and sub on the right, and\n";
            std::cout << "a wfshare client can choose to hear either one or both. 2ch uses twice the\n";
            std::cout << "bandwidth between the radio and this computer.\n";
            lanRxCodec = promptLanAudioFormat("Receive audio format:", manufacturer, false, lanRxCodec);
            lanTxCodec = promptLanAudioFormat("\nTransmit audio format to the radio:", manufacturer, true, lanTxCodec);
        }
        if (manufacturer == manufKenwood) {
            // The login names the account type; the radio refuses a wrong one.
            lanAdmin = promptYesNo("Is this user an administrator on the radio (KNS admin account)?", lanAdmin);
        }
    }

    QString serialPort = replaceAll ? QStringLiteral("auto") : existingSerialPort;
    quint32 baud = replaceAll ? quint32(115200) : existingBaud;
    bool forceRTSasPTT = false;
    pttType_t pttType = pttCIV;
    if (!replaceAll) {
        forceRTSasPTT = existingForceRts;
        pttType = static_cast<pttType_t>(existingPttType);
    }
    audioType audioSystem = replaceAll ? qtAudio : normalizeAudioType(existingAudioSystem);
    QString rxName = replaceAll ? QStringLiteral("default") : existingRxName;
    QString txName = replaceAll ? QStringLiteral("default") : existingTxName;

    if (!lanRadio) {
    // --- Serial port ---
    QStringList portLabels;
    QStringList portPaths;
    const auto available = QSerialPortInfo::availablePorts();
    for (const QSerialPortInfo& p : available) {
        QString path;
#if defined(Q_OS_LINUX) || defined(Q_OS_MAC)
        path = "/dev/" + p.portName();
#else
        path = p.portName();
#endif
        QString label = QString("%1  [%2 %3 S/N:%4]")
                            .arg(path, p.manufacturer(), p.description(), p.serialNumber());
        portLabels.append(label);
        portPaths.append(path);
    }
    const int autoIdx = -2;
    const int manualIdx = -3;

    std::cout << "\nAvailable serial ports:\n";
    for (int i = 0; i < portLabels.size(); ++i) {
        std::cout << "  [" << i << "] " << portLabels[i].toStdString() << "\n";
    }
    std::cout << "  [A] auto  (wfserver auto-detects a serial radio at startup)\n";
    std::cout << "  [M] Enter a serial port path manually\n";
    if (!replaceAll) {
        std::cout << "  [K] keep current (" << existingSerialPort.toStdString() << ")\n";
    }
    int portIdx = -1;
    while (portIdx == -1) {
        QString s = prompt("Enter selection: ");
        if (!replaceAll && (s.isEmpty() || s.compare("k", Qt::CaseInsensitive) == 0)) {
            portIdx = -4;
            break;
        }
        if (s.compare("a", Qt::CaseInsensitive) == 0) { portIdx = autoIdx; break; }
        if (s.compare("m", Qt::CaseInsensitive) == 0) { portIdx = manualIdx; break; }
        bool ok = false;
        int v = s.toInt(&ok);
        if (ok && v >= 0 && v < portLabels.size()) { portIdx = v; break; }
        std::cout << "Invalid selection.\n";
    }
    if (portIdx == -4) {
        serialPort = existingSerialPort;
    } else if (portIdx == autoIdx) {
        serialPort = "auto";
    } else if (portIdx == manualIdx) {
        while (serialPort.isEmpty()) {
            serialPort = prompt("Enter serial port path (e.g. /dev/ttyUSB0 or COM3): ");
            if (serialPort.isEmpty()) std::cout << "Value required.\n";
        }
    } else {
        serialPort = portPaths[portIdx];
    }

    // --- Baud rate ---
    std::cout << "\nCommon baud rates: 4800, 9600, 19200, 38400, 57600, 115200\n";
    const quint32 defaultBaud = baud;
    baud = 0;
    while (baud == 0) {
        QString s = prompt(QString("Enter baud rate [%1]: ").arg(defaultBaud));
        if (s.isEmpty()) { baud = defaultBaud; break; }
        bool ok = false;
        quint32 v = s.toUInt(&ok);
        if (ok && v > 0) baud = v;
        else std::cout << "Enter a positive integer.\n";
    }

    // --- PTT type ---
    std::cout << "\nPTT method -- use RTS for older radios (ex. IC-718),\n";
    std::cout << "and use CI-V for more modern radios (ex. IC-7300).\n";
    while (true) {
        const QString currentPtt = forceRTSasPTT ? QStringLiteral("RTS") : QStringLiteral("CI-V");
        QString s = prompt(QString("Enter 'rts' or 'civ' [%1]: ").arg(currentPtt));
        if (s.isEmpty()) {
            break;
        }
        if (s.compare("civ", Qt::CaseInsensitive) == 0
            || s.compare("ci-v", Qt::CaseInsensitive) == 0) {
            forceRTSasPTT = false;
            pttType = pttCIV;
            break;
        }
        if (s.compare("rts", Qt::CaseInsensitive) == 0) {
            forceRTSasPTT = true;
            pttType = pttRTS;
            break;
        }
        std::cout << "Please enter 'rts' or 'civ'.\n";
    }

    // --- Audio backend + devices (loopable) ---
    // Menu values match the audioType enum (qtAudio=0, portAudio=1, rtAudio=2).
    while (true) {
        int menu;
        while (true) {
            QString s = prompt(QString("\nAudio backend -- [0] Qt  [1] Port Audio  [2] RT Audio [%1]: ")
                                   .arg(static_cast<int>(audioSystem)));
            if (s.isEmpty()) { menu = static_cast<int>(audioSystem); break; }
            bool ok = false;
            menu = s.toInt(&ok);
            if (ok && menu >= 0 && menu <= 2) break;
            std::cout << "Enter 0, 1, or 2.\n";
        }
        audioSystem = static_cast<audioType>(menu);

        audioDevices devs(audioSystem, QFontMetrics(QFont()));
        devs.enumerate();
        QStringList ins = devs.getInputs();
        QStringList outs = devs.getOutputs();

        if (ins.isEmpty() || outs.isEmpty()) {
            std::cout << "This audio backend reported no "
                      << (ins.isEmpty() ? "input" : "output")
                      << " devices. Please choose another backend.\n";
            continue;
        }

        if (!replaceAll && !existingRxName.isEmpty() && !existingTxName.isEmpty() &&
            promptYesNo(QString("Keep current audio devices (%1 / %2)?")
                            .arg(existingRxName, existingTxName), true)) {
            rxName = existingRxName;
            txName = existingTxName;
        } else {
            int ri = selectAudioDevice("\nAvailable audio INPUT devices:", ins,
                "Note: The audio input should be the radio's receive audio.");
            if (ri == -2) continue;
            int ro = selectAudioDevice("\nAvailable audio OUTPUT devices:", outs,
                "Note: The audio output should go to the radio's transmit audio input.");
            if (ro == -2) continue;

            rxName = devs.getInputName(ri);
            txName = devs.getOutputName(ro);
        }
        break;
    }
    } // !lanRadio
    if (lanRadio) {
        // PTT for a network radio always goes through the radio's command channel.
        forceRTSasPTT = false;
        pttType = pttCIV;
    }

    // --- Rig name ---
    const QString rigExample = manufacturer == manufKenwood
                                   ? QStringLiteral("TS-890")
                                   : (manufacturer == manufYaesu ? QStringLiteral("FT-710") : QStringLiteral("IC-7300"));
    std::cout << "\nRig name (recommended: the radio model number, e.g. "
              << rigExample.toStdString() << ").\n";
    std::cout << "No spaces, printable ASCII, max 16 characters.\n";
    QString rigName = replaceAll
                          ? promptConstrained("Rig name: ", 16, false)
                          : promptConstrainedDefault("Rig name", existingRigName, 16, false);

    int civAddr = -1; // -1 => auto (do not write)
    if (manufacturer == manufIcom) {
        // --- CI-V address ---
        std::cout << "\nCI-V address.\n";
        std::cout << "It is strongly recommended to enable CI-V Transceive on the radio\n";
        std::cout << "and then set the CI-V address in wfserver to auto. To manually\n";
        std::cout << "define the CI-V address, type it here. You may type it as an integer\n";
        std::cout << "(ie, \"152\"), or a hexadecimal value (ie, \"0x98\" or \"h98\").\n";
        while (true) {
            const QString civDefaultText = (!replaceAll && existingCivVariant.isValid())
                                               ? existingCivVariant.toString()
                                               : QStringLiteral("auto");
            QString s = prompt(QString("CI-V address [%1]: ").arg(civDefaultText));
            if (s.isEmpty() || s.compare("auto", Qt::CaseInsensitive) == 0) {
                if (!replaceAll && existingCivVariant.isValid() && s.isEmpty()) {
                    civAddr = existingCivVariant.toInt();
                } else {
                    civAddr = -1;
                }
                break;
            }
            QString norm = s;
            int base = 10;
            if (norm.startsWith("0x", Qt::CaseInsensitive)) {
                norm = norm.mid(2);
                base = 16;
            } else if (norm.startsWith("h", Qt::CaseInsensitive)) {
                norm = norm.mid(1);
                base = 16;
            }
            bool ok = false;
            int v = norm.toInt(&ok, base);
            if (ok && v >= 0 && v <= 255) {
                civAddr = v;
                break;
            }
            std::cout << "Enter a value 0-255 (decimal, 0xNN, or hNN), or 'auto'.\n";
        }
    }

    const int manufacturerDefaultControlPort = defaultControlPort(manufacturer);
    const int manufacturerDefaultCivPort = defaultCivPort(manufacturer);
    const int manufacturerDefaultAudioPort = defaultAudioPort(manufacturer);
    const int manufacturerDefaultScopePort = defaultScopePort(manufacturer);
    const int baseControlPort = replaceAll ? manufacturerDefaultControlPort : existingControlPort;
    const int baseCivPort = replaceAll ? manufacturerDefaultCivPort : existingCivPort;
    const int baseAudioPort = replaceAll ? manufacturerDefaultAudioPort : existingAudioPort;
    const int baseScopePort = replaceAll ? manufacturerDefaultScopePort : existingScopePort;

    // --- Waterfall format ---
    std::cout << "\nWaterfall format:\n";
    std::cout << "  [0] chunk format, serial-style\n";
    std::cout << "  [1] combined format, network-style"
              << (lanRadio ? " (recommended for a network radio)" : "") << "\n";
    // A network radio defaults to the network-style format when its network
    // connection is new; a choice already made for it is kept.
    int waterfallFormat = replaceAll ? 0 : existingWaterfallFormat;
    if (lanRadio && (replaceAll || !existingLan)) {
        waterfallFormat = 1;
    }
    while (true) {
        QString s = prompt(QString("Enter selection [%1]: ").arg(waterfallFormat));
        if (s.isEmpty()) { break; }
        bool ok = false;
        int v = s.toInt(&ok);
        if (ok && (v == 0 || v == 1)) { waterfallFormat = v; break; }
        std::cout << "Enter 0 or 1.\n";
    }

    // --- How clients connect ---
    std::cout << "\nHow will clients connect to this server? (one at a time)\n";
    std::cout << "  [0] " << manufacturerLabel.toStdString() << " network protocol (wfview and other software)\n";
    std::cout << "  [1] wfshare through a PBX (pbx.wfshare.org or your own Asterisk)\n";
    std::cout << "  [2] wfshare direct to this computer\n";
    int protocolChoice = replaceAll ? 0 : int(existingProtocol);
    while (true) {
        QString s = prompt(QString("Enter selection [%1]: ").arg(protocolChoice));
        if (s.isEmpty()) {
            break;
        }
        bool ok = false;
        int v = s.toInt(&ok);
        if (ok && v >= 0 && v <= 2) {
            protocolChoice = v;
            break;
        }
        std::cout << "Enter 0, 1, or 2.\n";
    }
    const auto protocol = static_cast<ServeProtocol>(protocolChoice);

    // --- Network ports ---
    int controlPort = baseControlPort;
    int civPort = baseCivPort;
    int audioPort = baseAudioPort;
    int scopePort = baseScopePort;
    QString listenAddress = replaceAll ? QString() : existingListenAddress;
    if (protocol == ServeProtocol::Native) {
        std::cout << "\nNetwork ports (UDP, press Enter to accept defaults):\n";
        controlPort = promptPort("Control port", baseControlPort);
        if (manufacturer == manufIcom) {
            civPort = promptPort("CI-V port", baseCivPort);
        } else if (manufacturer == manufYaesu) {
            civPort = promptPort("CAT port", baseCivPort);
        }
        audioPort = promptPort("Audio port", baseAudioPort);
        if (manufacturer == manufYaesu) {
            scopePort = promptPort("Scope port", baseScopePort);
        }
        listenAddress = selectListenAddress(existingListenAddress, replaceAll);
    }

    // --- wfshare ---
    int wfShareDirectPort = replaceAll ? 4569 : existingWfShareDirectPort;
    if (protocol == ServeProtocol::WfShareDirect) {
        wfShareDirectPort = promptPort("wfshare direct listen port", wfShareDirectPort);
        std::cout << "Direct mode uses the server user accounts configured below for authentication.\n";
    }
    QString wfShareHost = replaceAll ? QStringLiteral("pbx.wfshare.org") : existingWfShareHost;
    int wfSharePort = replaceAll ? 4569 : existingWfSharePort;
    QString wfShareUsername = replaceAll ? QString() : existingWfShareUsername;
    QString wfSharePassword = replaceAll ? QString() : existingWfSharePassword;
    if (protocol == ServeProtocol::WfShare) {
        QString host = prompt(QString("wfshare host [%1]: ").arg(wfShareHost));
        if (!host.isEmpty()) {
            wfShareHost = host;
        }
        wfSharePort = promptPort("wfshare port", wfSharePort);
        wfShareUsername = promptConstrainedDefault("wfshare username", wfShareUsername, 32, false);
        QString passwordPrompt = wfSharePassword.isEmpty()
                                     ? QStringLiteral("wfshare password: ")
                                     : QStringLiteral("wfshare password [keep current]: ");
        QString newPassword = prompt(passwordPrompt);
        if (!newPassword.isEmpty()) {
            wfSharePassword = newPassword;
        } else if (wfSharePassword.isEmpty()) {
            std::cout << "Value required.\n";
            wfSharePassword = promptConstrained("wfshare password: ", 64, false);
        }
    }

    // --- Admin user ---
    // A PBX checks its callers itself; wfserver's accounts are not used then.
    const bool needsUser = protocol != ServeProtocol::WfShare;
    QString username;
    QString password;
    QString encodedPassword = existingEncodedPassword;
    if (needsUser) {
        std::cout << "\nCreate the initial admin user account.\n";
        std::cout << "(Additional users can be added later by editing the settings file.)\n";
        std::cout << "Printable ASCII only, 16 character max for each field.\n";
        username = replaceAll
                       ? promptConstrained("Username: ", 16, false)
                       : promptConstrainedDefault("Username", existingUsername, 16, false);
        if (!replaceAll && !encodedPassword.isEmpty()) {
            QString p = prompt("Password [keep current]: ");
            if (p.isEmpty()) {
                password = QStringLiteral("<unchanged>");
            } else {
                password = p;
                QByteArray encoded;
                passcode(password, encoded);
                encodedPassword = QString(encoded);
            }
        } else {
            password = promptConstrained("Password: ", 16, false);
            QByteArray encoded;
            passcode(password, encoded);
            encodedPassword = QString(encoded);
        }
    }

    // --- Review ---
    auto backendLabel = [](audioType t) -> const char* {
        switch (t) { case qtAudio: return "Qt"; case portAudio: return "Port Audio";
                     case rtAudio: return "RT Audio"; default: return "?"; }
    };
    std::cout << "\n--- Review ---\n";
    std::cout << "Settings file: " << resolvedPath.toStdString() << "\n";
    std::cout << "\n[General]\n";
    std::cout << "  AudioSystem      = " << static_cast<int>(audioSystem)
              << "  (" << backendLabel(audioSystem) << ")\n";
    std::cout << "  Manufacturer     = " << static_cast<int>(manufacturer)
              << "  (" << manufacturerLabel.toStdString() << ")\n";
    std::cout << "\n[Radios]\n";
    std::cout << "  Connection       = " << (lanRadio ? "lan" : "serial") << "\n";
    if (lanRadio) {
        std::cout << "  LanAddress       = " << lanAddress.toStdString() << "\n";
        std::cout << "  LanControlPort   = " << lanControlPort << "\n";
        if (manufacturer != manufKenwood) {
            std::cout << "  LanSerialPort    = " << lanSerialPort << "\n";
            std::cout << "  LanAudioPort     = " << lanAudioPort << "\n";
        }
        if (manufacturer == manufYaesu) {
            std::cout << "  LanScopePort     = " << lanScopePort << "\n";
        }
        std::cout << "  LanUsername      = " << lanUsername.toStdString() << "\n";
        if (manufacturer == manufIcom) {
            std::cout << "  LanRxAudioFormat = " << lanCodecKey(lanRxCodec).toStdString() << "\n";
            std::cout << "  LanTxAudioFormat = " << lanCodecKey(lanTxCodec).toStdString() << "\n";
        }
        if (manufacturer == manufKenwood) {
            std::cout << "  LanAdminLogin    = " << (lanAdmin ? "true" : "false") << "\n";
        }
    }
    std::cout << "  SerialPortRadio  = " << serialPort.toStdString() << "\n";
    std::cout << "  SerialPortBaud   = " << baud << "\n";
    std::cout << "  PTTType          = " << static_cast<int>(pttType)
              << "  (" << (forceRTSasPTT ? "RTS" : "CI-V") << ")\n";
    std::cout << "  ForceRTSasPTT    = " << (forceRTSasPTT ? "true" : "false") << "\n";
    std::cout << "  AudioInput       = " << rxName.toStdString() << "\n";
    std::cout << "  AudioOutput      = " << txName.toStdString() << "\n";
    std::cout << "  RigName          = " << rigName.toStdString() << "\n";
    if (manufacturer == manufIcom) {
        std::cout << "  RigCIVuInt       = "
                  << (civAddr < 0 ? std::string("<NONE> (auto)") : std::to_string(civAddr)) << "\n";
    }
    std::cout << "  WaterfallFormat  = " << waterfallFormat << "\n";
    std::cout << "\n[Server]\n";
    std::cout << "  ServeProtocol    = " << serveProtocol::key(protocol).toStdString() << "\n";
    if (protocol == ServeProtocol::Native) {
        std::cout << "  ServerControlPort= " << controlPort << "\n";
        if (manufacturer == manufIcom) {
            std::cout << "  ServerCivPort    = " << civPort << "\n";
        } else if (manufacturer == manufYaesu) {
            std::cout << "  ServerCatPort    = " << civPort << "\n";
        }
        std::cout << "  ServerAudioPort  = " << audioPort << "\n";
        if (manufacturer == manufYaesu) {
            std::cout << "  ServerScopePort  = " << scopePort << "\n";
        }
        std::cout << "  ServerListenAddr = "
                  << (listenAddress.trimmed().isEmpty() ? "automatic"
                      : serverListen::isWildcard(listenAddress) ? serverListen::wildcardDescription(listenAddress).toStdString()
                      : listenAddress.toStdString()) << "\n";
    } else if (protocol == ServeProtocol::WfShare) {
        std::cout << "  WfShareHost      = " << wfShareHost.toStdString() << "\n";
        std::cout << "  WfSharePort      = " << wfSharePort << "\n";
        std::cout << "  WfShareUsername  = " << wfShareUsername.toStdString() << "\n";
    } else {
        std::cout << "  WfShareDirectPort= " << wfShareDirectPort << "\n";
    }
    if (needsUser) {
        std::cout << "  Users\\1\\Username = " << username.toStdString() << "  (UserType=0)\n";
        std::cout << "  Users\\1\\Password = " << encodedPassword.toStdString();
        if (password == QStringLiteral("<unchanged>")) {
            std::cout << "  (unchanged)\n";
        } else {
            std::cout << "  (decodes as " << password.toStdString() << ")\n";
        }
    }

    QString confirm = prompt("\nSave these settings? (y/N): ");
    if (confirm.compare("y", Qt::CaseInsensitive) != 0) {
        std::cout << "Aborted. No changes made.\n";
        return 1;
    }

    // --- Write settings ---
    QSettings* s = openSettings(settingsFile);
    if (replaceAll) {
        s->clear();
    }

    s->setValue("AudioSystem", static_cast<int>(audioSystem));
    s->setValue("Manufacturer", static_cast<int>(manufacturer));

    auto writeRadioValues = [&](const QString& prefix) {
        if (civAddr >= 0) {
            s->setValue(prefix + "RigCIVuInt", civAddr);
        } else {
            s->remove(prefix + "RigCIVuInt");
        }
        s->setValue(prefix + "PTTType", static_cast<int>(pttType));
        s->setValue(prefix + "ForceRTSasPTT", forceRTSasPTT);
        s->setValue(prefix + "SerialPortRadio", serialPort);
        s->setValue(prefix + "RigName", rigName);
        s->setValue(prefix + "SerialPortBaud", baud);
        s->setValue(prefix + "AudioInput", rxName);
        s->setValue(prefix + "AudioOutput", txName);
        s->setValue(prefix + "WaterfallFormat", waterfallFormat);
        s->setValue(prefix + "GUID", replaceAll ? QUuid::createUuid().toString() : existingGuid);
        s->setValue(prefix + "Connection", lanRadio ? QStringLiteral("lan") : QStringLiteral("serial"));
        if (lanRadio) {
            s->setValue(prefix + "LanAddress", lanAddress);
            s->setValue(prefix + "LanControlPort", lanControlPort);
            s->setValue(prefix + "LanSerialPort", lanSerialPort);
            s->setValue(prefix + "LanAudioPort", lanAudioPort);
            s->setValue(prefix + "LanScopePort", lanScopePort);
            s->setValue(prefix + "LanUsername", lanUsername);
            s->setValue(prefix + "LanPassword", lanPassword);
            s->setValue(prefix + "LanAdminLogin", lanAdmin);
            if (manufacturer == manufIcom) {
                s->setValue(prefix + "LanRxAudioFormat", lanCodecKey(lanRxCodec));
                s->setValue(prefix + "LanTxAudioFormat", lanCodecKey(lanTxCodec));
            } else {
                s->remove(prefix + "LanRxAudioFormat");
                s->remove(prefix + "LanTxAudioFormat");
            }
        }
    };

    if (replaceAll) {
        s->beginWriteArray("Radios");
        s->setArrayIndex(0);
        writeRadioValues(QString());
        s->endArray();
    } else {
        writeRadioValues(QStringLiteral("Radios/1/"));
    }

    s->beginGroup("Server");
    s->setValue("ServerEnabled", true);
    s->setValue("ServeProtocol", serveProtocol::key(protocol));
    s->setValue("ServerControlPort", controlPort);
    s->setValue("ServerCivPort", civPort);
    s->setValue("ServerAudioPort", audioPort);
    s->setValue("ServerScopePort", scopePort);
    s->setValue("ServerListenAddress", listenAddress);
    s->remove("WfShareEnabled");         // replaced by ServeProtocol
    s->remove("WfShareDirectEnabled");
    s->setValue("WfShareHost", wfShareHost);
    s->setValue("WfSharePort", wfSharePort);
    s->setValue("WfShareUsername", wfShareUsername);
    s->setValue("WfSharePassword", wfSharePassword);
    s->setValue("WfShareDirectPort", wfShareDirectPort);
    s->remove("WfShareStationId");
    if (!s->contains("WfShareAudioFormats")) {
        // Audio formats the station accepts, best first; remove any the PBX cannot carry.
        s->setValue("WfShareAudioFormats", QStringLiteral("opus,slin16,slin,ulaw"));
    }

    if (!needsUser) {
        // Accounts already in the file stay as they are.
    } else if (replaceAll) {
        s->beginWriteArray("Users");
        s->setArrayIndex(0);
        s->setValue("Username", username);
        s->setValue("Password", encodedPassword);
        s->setValue("UserType", existingUserType);
        s->endArray();
    } else {
        s->setValue("Users/1/Username", username);
        s->setValue("Users/1/Password", encodedPassword);
        s->setValue("Users/1/UserType", existingUserType);
    }

    s->endGroup();
    s->sync();
    QString writtenPath = s->fileName();
    delete s;

    std::cout << "\nSettings saved to: " << writtenPath.toStdString() << "\n";
    return 0;
}

} // namespace serverwizard

#endif // BUILD_WFSERVER
