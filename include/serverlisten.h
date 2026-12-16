#ifndef SERVERLISTEN_H
#define SERVERLISTEN_H

#include <QHostAddress>
#include <QString>

// ServerListenAddress normally holds one interface address, or is empty for
// automatic selection. These values select every interface instead.
namespace serverListen {

// Every IPv4 and IPv6 interface (a dual-stack socket).
inline QString allInterfaces() { return QStringLiteral("any"); }
// Every IPv4 interface only.
inline QString allIPv4() { return QStringLiteral("0.0.0.0"); }
// Every IPv6 interface only.
inline QString allIPv6() { return QStringLiteral("::"); }

// The address to bind for a stored wildcard value, or a null address if the
// value does not select every interface.
inline QHostAddress wildcardAddress(const QString& value)
{
    const QString v = value.trimmed();
    if (v.compare(allInterfaces(), Qt::CaseInsensitive) == 0)
        return QHostAddress(QHostAddress::Any);

    const QHostAddress parsed(v);
    if (parsed.isNull())
        return QHostAddress();
    if (parsed == QHostAddress(QHostAddress::AnyIPv4))
        return QHostAddress(QHostAddress::AnyIPv4);
    if (parsed == QHostAddress(QHostAddress::AnyIPv6))
        return QHostAddress(QHostAddress::AnyIPv6);
    return QHostAddress();
}

inline bool isWildcard(const QString& value)
{
    return !wildcardAddress(value).isNull();
}

// Readable name of a stored wildcard value, or an empty string.
inline QString wildcardDescription(const QString& value)
{
    const QHostAddress address = wildcardAddress(value);
    if (address.isNull())
        return QString();
    if (address.protocol() == QAbstractSocket::IPv4Protocol)
        return QStringLiteral("all IPv4 interfaces (0.0.0.0)");
    if (address.protocol() == QAbstractSocket::IPv6Protocol)
        return QStringLiteral("all IPv6 interfaces (::)");
    return QStringLiteral("all interfaces, IPv4 and IPv6");
}

} // namespace serverListen

#endif // SERVERLISTEN_H
