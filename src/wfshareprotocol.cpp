#include "wfshareprotocol.h"

#include "radiotransportframe.h"

#include <QCborArray>
#include <QCborValue>

QByteArray wfShareProtocol::encodeMessage(const QString &type, QCborMap fields)
{
    fields.insert(QStringLiteral("type"), type);
    return fields.toCborValue().toCbor();
}

bool wfShareProtocol::decodeMessage(const QByteArray &payload, QString *type, QCborMap *fields)
{
    QCborParserError error;
    const QCborValue value = QCborValue::fromCbor(payload, &error);
    if (error.error != QCborError::NoError || !value.isMap()) {
        return false;
    }
    const QCborMap map = value.toMap();
    const QCborValue typeValue = map.value(QStringLiteral("type"));
    if (!typeValue.isString()) {
        return false;
    }
    if (type != nullptr) {
        *type = typeValue.toString();
    }
    if (fields != nullptr) {
        *fields = map;
    }
    return true;
}

QByteArray wfShareProtocol::encodeAudioMix(const QString &channel)
{
    QCborMap fields;
    fields.insert(QStringLiteral("channel"), channel);
    return encodeMessage(typeAudioMix(), fields);
}

QString wfShareProtocol::audioMixFromFields(const QCborMap &fields)
{
    const QString channel = fields.value(QStringLiteral("channel")).toString();
    if (channel == QLatin1String("left") || channel == QLatin1String("right") ||
        channel == QLatin1String("sum")) {
        return channel;
    }
    return QString();
}

QByteArray wfShareProtocol::encodeHello(const Hello &hello)
{
    QCborMap fields;
    fields.insert(QStringLiteral("protocol"), hello.protocol);
    fields.insert(QStringLiteral("role"), hello.role);
    fields.insert(QStringLiteral("software"), hello.software);
    if (!hello.manufacturer.isEmpty()) {
        fields.insert(QStringLiteral("manufacturer"), hello.manufacturer);
    }
    if (!hello.radio.isEmpty()) {
        fields.insert(QStringLiteral("radio"), hello.radio);
    }
    if (!hello.radioLink.isEmpty()) {
        fields.insert(QStringLiteral("radioLink"), hello.radioLink);
    }
    fields.insert(QStringLiteral("features"), QCborArray::fromStringList(hello.features));
    if (hello.maxMessage > 0) {
        fields.insert(QStringLiteral("maxMessage"), hello.maxMessage);
    }
    return encodeMessage(typeHello(), fields);
}

QString wfShareProtocol::radioLinkName(connectionType_t type)
{
    switch (type) {
    case connectionLAN:
        return QStringLiteral("lan");
    case connectionWiFi:
        return QStringLiteral("wifi");
    case connectionWAN:
        return QStringLiteral("wan");
    case connectionUSB:
    default:
        return QStringLiteral("serial");
    }
}

bool wfShareProtocol::radioLinkFromName(const QString &name, connectionType_t *type)
{
    static const QList<connectionType_t> types = {connectionUSB, connectionLAN, connectionWiFi, connectionWAN};
    for (connectionType_t candidate : types) {
        if (name.compare(radioLinkName(candidate), Qt::CaseInsensitive) == 0) {
            if (type != nullptr) {
                *type = candidate;
            }
            return true;
        }
    }
    return false;
}

wfShareProtocol::Hello wfShareProtocol::helloFromFields(const QCborMap &fields)
{
    Hello hello;
    hello.protocol = int(fields.value(QStringLiteral("protocol")).toInteger(0));
    hello.role = fields.value(QStringLiteral("role")).toString();
    hello.software = fields.value(QStringLiteral("software")).toString();
    hello.manufacturer = fields.value(QStringLiteral("manufacturer")).toString();
    hello.radio = fields.value(QStringLiteral("radio")).toString();
    hello.radioLink = fields.value(QStringLiteral("radioLink")).toString();
    hello.maxMessage = int(fields.value(QStringLiteral("maxMessage")).toInteger(0));
    hello.features.clear();
    const QCborArray features = fields.value(QStringLiteral("features")).toArray();
    for (const QCborValue &feature : features) {
        if (feature.isString()) {
            hello.features.append(feature.toString());
        }
    }
    return hello;
}

QString wfShareProtocol::describeHello(const Hello &hello)
{
    QStringList about;
    if (!hello.role.isEmpty()) {
        about.append(hello.role);
    }
    const QString radio = QStringList{hello.manufacturer, hello.radio}.join(QLatin1Char(' ')).trimmed();
    if (!radio.isEmpty()) {
        about.append(radio);
    }
    return QStringLiteral("%1%2, protocol %3, features: %4")
        .arg(hello.software.isEmpty() ? QStringLiteral("unknown software") : hello.software)
        .arg(about.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(about.join(QStringLiteral(", "))))
        .arg(hello.protocol)
        .arg(hello.features.isEmpty() ? QStringLiteral("none") : hello.features.join(QStringLiteral(", ")));
}

QStringList wfShareProtocol::localFeatures()
{
    // "fragments": messages may be split over several frames.
    return {QStringLiteral("fragments")};
}
