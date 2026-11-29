#pragma once

#include <QtDBus>

// Stands in for Mission Control's accounts on a test bus.

inline QVariantMap accountParameters(const QString &number)
{
    return {{QStringLiteral("account"), number}};
}

inline const QString AccountManager = QStringLiteral("org.freedesktop.Telepathy.AccountManager");
inline const QString AccountInterface = QStringLiteral("org.freedesktop.Telepathy.Account");

// Mission Control's accounts, as telepathy-signal reads them.
class FakeMissionControl : public QDBusVirtualObject
{
public:
    explicit FakeMissionControl(const QString &address)
        : m_bus(QDBusConnection::connectToBus(address, QStringLiteral("mission-control")))
    {
        m_bus.registerService(AccountManager);
        m_bus.registerVirtualObject(QStringLiteral("/org/freedesktop/Telepathy"), this,
                                    QDBusConnection::SubPath);
    }

    ~FakeMissionControl() override
    {
        m_bus.unregisterObject(QStringLiteral("/org/freedesktop/Telepathy"),
                               QDBusConnection::UnregisterTree);
        QDBusConnection::disconnectFromBus(QStringLiteral("mission-control"));
    }

    void add(const QString &path, const QString &number, const QString &displayName)
    {
        m_accounts.insert(path, {{QStringLiteral("Parameters"), accountParameters(number)},
                                 {QStringLiteral("DisplayName"), displayName}});
    }

    void rename(const QString &path, const QString &displayName)
    {
        m_accounts[path][QStringLiteral("DisplayName")] = displayName;
        announce(path, {{QStringLiteral("DisplayName"), displayName}});
    }

    void announce(const QString &path, const QVariantMap &changed)
    {
        QDBusMessage signal =
            QDBusMessage::createSignal(path, AccountInterface, QStringLiteral("AccountPropertyChanged"));
        signal << changed;
        m_bus.send(signal);
    }

    QString introspect(const QString &) const override { return QString(); }

    bool handleMessage(const QDBusMessage &message, const QDBusConnection &connection) override
    {
        const QString interface = message.arguments().value(0).toString();
        if (message.member() == QLatin1String("Get") && interface == AccountManager) {
            QList<QDBusObjectPath> paths;
            for (const QString &path : m_accounts.keys())
                paths << QDBusObjectPath(path);
            connection.send(message.createReply(
                QVariant::fromValue(QDBusVariant(QVariant::fromValue(paths)))));
            return true;
        }
        if (message.member() == QLatin1String("GetAll") && interface == AccountInterface
            && m_accounts.contains(message.path())) {
            connection.send(message.createReply(m_accounts.value(message.path())));
            return true;
        }
        return false;
    }

private:
    QDBusConnection m_bus;
    QHash<QString, QVariantMap> m_accounts;
};

