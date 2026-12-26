#pragma once

#include <QtDBus>

// Stands in for commhistoryd's io.github.sailfish_telepathy.History on a
// test bus, recording the rooms asked for and the messages deleted.
class FakeHistoryService : public QDBusVirtualObject
{
public:
    explicit FakeHistoryService(const QString &address)
        : m_bus(QDBusConnection::connectToBus(address, QStringLiteral("commhistoryd")))
    {
        m_bus.registerService(QStringLiteral("org.nemomobile.CommHistory"));
        m_bus.registerVirtualObject(QStringLiteral("/io/github/sailfish_telepathy/History"), this);
    }

    ~FakeHistoryService() override
    {
        m_bus.unregisterObject(QStringLiteral("/io/github/sailfish_telepathy/History"));
        QDBusConnection::disconnectFromBus(QStringLiteral("commhistoryd"));
    }

    // Each EnsureRoom call's local UID, room and title.
    QList<QStringList> rooms;
    // Each DeleteMessage call's local UID and token.
    QList<QStringList> deletes;

    QString introspect(const QString &) const override { return QString(); }

    bool handleMessage(const QDBusMessage &message, const QDBusConnection &connection) override
    {
        if (message.interface() != QLatin1String("io.github.sailfish_telepathy.History"))
            return false;
        QStringList call;
        for (const QVariant &argument : message.arguments())
            call << argument.toString();
        if (message.member() == QLatin1String("EnsureRoom")) {
            rooms << call;
            connection.send(message.createReply(int(rooms.size())));
            return true;
        }
        if (message.member() == QLatin1String("DeleteMessage")) {
            deletes << call;
            connection.send(message.createReply(true));
            return true;
        }
        return false;
    }

private:
    QDBusConnection m_bus;
};
