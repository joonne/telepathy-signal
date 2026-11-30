#include "accountname.h"

#include <QDBusArgument>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusVariant>

namespace {

const QString SignalAccounts = QStringLiteral("/org/freedesktop/Telepathy/Account/signal/signal/");
const QString AccountManager = QStringLiteral("org.freedesktop.Telepathy.AccountManager");
const QString AccountInterface = QStringLiteral("org.freedesktop.Telepathy.Account");
const QString DisplayName = QStringLiteral("DisplayName");

QDBusMessage propertiesCall(const QString &path, const QString &method, const QString &interface)
{
    QDBusMessage call = QDBusMessage::createMethodCall(
        AccountManager, path, QStringLiteral("org.freedesktop.DBus.Properties"), method);
    call << interface;
    return call;
}

} // namespace

std::optional<QString> ownAccount(const QHash<QString, QVariantMap> &accounts,
                                  const QString &number)
{
    std::optional<QString> found;
    for (auto account = accounts.constBegin(); account != accounts.constEnd(); ++account) {
        if (!account.key().startsWith(SignalAccounts)
            || account.value().value(QStringLiteral("account")).toString() != number)
            continue;
        if (found)
            return std::nullopt;
        found = account.key();
    }
    return found;
}

AccountName::AccountName(const QDBusConnection &bus, const QString &number, QObject *parent)
    : QObject(parent)
    , m_bus(bus)
    , m_number(number)
{
    // Asynchronous: Mission Control may be waiting for this connection.
    QDBusMessage call = propertiesCall(QStringLiteral("/org/freedesktop/Telepathy/AccountManager"),
                                       QStringLiteral("Get"), AccountManager);
    call << QStringLiteral("ValidAccounts");
    auto watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(call), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, &AccountName::onValidAccounts);
}

void AccountName::onValidAccounts(QDBusPendingCallWatcher *call)
{
    call->deleteLater();
    const QDBusPendingReply<QDBusVariant> reply = *call;
    if (reply.isError())
        return;
    const auto paths = qdbus_cast<QList<QDBusObjectPath>>(reply.value().variant());
    for (const QDBusObjectPath &path : paths) {
        if (!path.path().startsWith(SignalAccounts))
            continue;
        ++m_pending;
        auto watcher = new QDBusPendingCallWatcher(
            m_bus.asyncCall(propertiesCall(path.path(), QStringLiteral("GetAll"), AccountInterface)),
            this);
        connect(watcher, &QDBusPendingCallWatcher::finished, this,
                [this, path](QDBusPendingCallWatcher *account) { onAccount(path.path(), account); });
    }
}

void AccountName::onAccount(const QString &path, QDBusPendingCallWatcher *call)
{
    call->deleteLater();
    const QDBusPendingReply<QVariantMap> reply = *call;
    if (!reply.isError()) {
        const QVariantMap properties = reply.value();
        m_parameters.insert(path, qdbus_cast<QVariantMap>(properties.value(QStringLiteral("Parameters"))));
        m_displayNames.insert(path, properties.value(DisplayName).toString());
    }
    if (--m_pending == 0)
        choose();
}

void AccountName::choose()
{
    const std::optional<QString> account = ownAccount(m_parameters, m_number);
    if (!account)
        return;
    m_bus.connect(AccountManager, *account, AccountInterface,
                  QStringLiteral("AccountPropertyChanged"), this,
                  SLOT(onAccountPropertyChanged(QVariantMap)));
    Q_EMIT found(*account);
    Q_EMIT changed(m_displayNames.value(*account));
}

void AccountName::onAccountPropertyChanged(const QVariantMap &properties)
{
    if (properties.contains(DisplayName))
        Q_EMIT changed(properties.value(DisplayName).toString());
}
