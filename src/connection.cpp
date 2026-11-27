#include "connection.h"

#include <TelepathyQt/Constants>

namespace {

const uint SelfHandle = 1;

const QString Available = QStringLiteral("available");
const QString Offline = QStringLiteral("offline");

Tp::SimpleStatusSpec statusSpec(Tp::ConnectionPresenceType type)
{
    Tp::SimpleStatusSpec spec;
    spec.type = type;
    spec.maySetOnSelf = true;
    spec.canHaveMessage = false;
    return spec;
}

// Signal has no presence: the account is available while connected.
Tp::SimpleStatusSpecMap presenceStatuses()
{
    return {{Available, statusSpec(Tp::ConnectionPresenceTypeAvailable)},
            {Offline, statusSpec(Tp::ConnectionPresenceTypeOffline)}};
}

Tp::SimplePresence presence(Tp::ConnectionPresenceType type, const QString &status)
{
    Tp::SimplePresence result;
    result.type = type;
    result.status = status;
    return result;
}

Tp::ConnectionStatusReason reasonFor(Backend::Failure failure)
{
    switch (failure) {
    case Backend::Failure::NotRegistered:
        return Tp::ConnectionStatusReasonAuthenticationFailed;
    case Backend::Failure::Unreachable:
        return Tp::ConnectionStatusReasonNetworkError;
    }
    return Tp::ConnectionStatusReasonNoneSpecified;
}

} // namespace

SignalConnection::SignalConnection(const QDBusConnection &dbusConnection, const QString &cmName,
                                   const QString &protocolName, const QVariantMap &parameters,
                                   const QString &account, std::unique_ptr<Backend> backend)
    : Tp::BaseConnection(dbusConnection, cmName, protocolName, parameters)
    , m_account(account)
    , m_backend(std::move(backend))
{
    plugInterface(Tp::BaseConnectionRequestsInterface::create(this));
    auto contacts = Tp::BaseConnectionContactsInterface::create();
    contacts->setGetContactAttributesCallback(
        Tp::memFun(this, &SignalConnection::contactAttributes));
    plugInterface(contacts);
    m_presence = Tp::BaseConnectionSimplePresenceInterface::create();
    m_presence->setStatuses(presenceStatuses());
    m_presence->setSetPresenceCallback(Tp::memFun(this, &SignalConnection::setPresence));
    plugInterface(m_presence);

    setConnectCallback(Tp::memFun(this, &SignalConnection::doConnect));
    connect(m_backend.get(), &Backend::connected, this, &SignalConnection::onBackendConnected);
    connect(m_backend.get(), &Backend::failed, this, &SignalConnection::onBackendFailed);
    // BaseConnection emits disconnected() for the D-Bus Disconnect method.
    connect(this, &Tp::BaseConnection::disconnected, this,
            &SignalConnection::onDisconnectRequested);
}

// tp-qt keeps a connection's bus name after the connection is gone.
SignalConnection::~SignalConnection()
{
    if (isRegistered()) {
        dbusConnection().unregisterObject(objectPath());
        dbusConnection().unregisterService(busName());
    }
}

void SignalConnection::doConnect(Tp::DBusError *)
{
    setStatus(Tp::ConnectionStatusConnecting, Tp::ConnectionStatusReasonRequested);
    m_backend->start();
}

void SignalConnection::onBackendConnected()
{
    setSelfContact(SelfHandle, m_account);
    setStatus(Tp::ConnectionStatusConnected, Tp::ConnectionStatusReasonRequested);
    m_presence->setPresences(
        {{SelfHandle, presence(Tp::ConnectionPresenceTypeAvailable, Available)}});
}

void SignalConnection::onBackendFailed(Backend::Failure failure)
{
    setStatus(Tp::ConnectionStatusDisconnected, reasonFor(failure));
    // Lets the connection manager release this connection.
    Q_EMIT disconnected();
}

void SignalConnection::onDisconnectRequested()
{
    if (status() == Tp::ConnectionStatusDisconnected)
        return;
    m_backend->stop();
    setStatus(Tp::ConnectionStatusDisconnected, Tp::ConnectionStatusReasonRequested);
}

uint SignalConnection::setPresence(const QString &, const QString &, Tp::DBusError *)
{
    return SelfHandle;
}

Tp::ContactAttributesMap SignalConnection::contactAttributes(const Tp::UIntList &handles,
                                                             const QStringList &,
                                                             Tp::DBusError *error)
{
    Tp::ContactAttributesMap attributes;
    for (const uint handle : handles) {
        if (handle != SelfHandle || selfID().isEmpty()) {
            error->set(TP_QT_ERROR_INVALID_HANDLE, QStringLiteral("Unknown contact handle"));
            return Tp::ContactAttributesMap();
        }
        attributes[handle][TP_QT_IFACE_CONNECTION + QLatin1String("/contact-id")] = selfID();
    }
    return attributes;
}
