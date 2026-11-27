#include "connection.h"

#include <TelepathyQt/Constants>

#include "messageparts.h"
#include "textchannel.h"

namespace {

QString channelKey(const char *property)
{
    return TP_QT_IFACE_CHANNEL + QLatin1Char('.') + QLatin1String(property);
}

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
    setCreateChannelCallback(Tp::memFun(this, &SignalConnection::channelFor));
    setInspectHandlesCallback(Tp::memFun(this, &SignalConnection::inspectHandles));
    connect(m_backend.get(), &Backend::connected, this, &SignalConnection::onBackendConnected);
    connect(m_backend.get(), &Backend::failed, this, &SignalConnection::onBackendFailed);
    connect(m_backend.get(), &Backend::messageReceived, this,
            &SignalConnection::onMessageReceived);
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
    setSelfContact(Handles::Self, m_account);
    setStatus(Tp::ConnectionStatusConnected, Tp::ConnectionStatusReasonRequested);
    m_presence->setPresences(
        {{Handles::Self, presence(Tp::ConnectionPresenceTypeAvailable, Available)}});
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
    return Handles::Self;
}

Tp::ContactAttributesMap SignalConnection::contactAttributes(const Tp::UIntList &handles,
                                                             const QStringList &,
                                                             Tp::DBusError *error)
{
    Tp::ContactAttributesMap attributes;
    for (const uint handle : handles) {
        const QString id = idFor(handle);
        if (id.isEmpty()) {
            error->set(TP_QT_ERROR_INVALID_HANDLE, QStringLiteral("Unknown contact handle"));
            return Tp::ContactAttributesMap();
        }
        attributes[handle][TP_QT_IFACE_CONNECTION + QLatin1String("/contact-id")] = id;
    }
    return attributes;
}

void SignalConnection::onMessageReceived(const IncomingMessage &message)
{
    // Held back until expiry is implemented (milestone 6): commhistory would
    // keep a disappearing message forever.
    if (message.expireTimer > 0)
        return;
    const QPair<QString, quint64> key(message.sender, message.sentAt);
    if (m_delivered.contains(key))
        return;
    const uint sender = m_handles.ensure(message.sender);
    const QVariantMap request{
        {channelKey("ChannelType"), TP_QT_IFACE_CHANNEL_TYPE_TEXT},
        {channelKey("TargetHandleType"), uint(Tp::HandleTypeContact)},
        {channelKey("TargetHandle"), sender},
        {channelKey("InitiatorHandle"), sender},
    };
    bool yours = false;
    Tp::DBusError error;
    const Tp::BaseChannelPtr channel = ensureChannel(request, yours, false, &error);
    if (channel.isNull())
        return;
    static_cast<TextChannel *>(channel.data())
        ->receive(incomingParts(message, sender, QDateTime::currentDateTimeUtc()));
    m_delivered.insert(key);
}

Tp::BaseChannelPtr SignalConnection::channelFor(const QVariantMap &request, Tp::DBusError *error)
{
    const uint target =
        request.value(channelKey("TargetHandle")).toUInt();
    const QString targetID = m_handles.id(target);
    if (targetID.isEmpty()) {
        error->set(TP_QT_ERROR_INVALID_HANDLE, QStringLiteral("Unknown contact handle"));
        return Tp::BaseChannelPtr();
    }
    const uint initiator =
        request.value(channelKey("InitiatorHandle"), selfHandle())
            .toUInt();
    return Tp::BaseChannelPtr(new TextChannel(this, target, targetID, initiator, idFor(initiator)));
}

QString SignalConnection::idFor(uint handle) const
{
    return handle == selfHandle() ? selfID() : m_handles.id(handle);
}

QStringList SignalConnection::inspectHandles(uint handleType, const Tp::UIntList &handles,
                                             Tp::DBusError *error)
{
    QStringList ids;
    for (const uint handle : handles) {
        const QString id = handleType == Tp::HandleTypeContact ? idFor(handle) : QString();
        if (id.isEmpty()) {
            error->set(TP_QT_ERROR_INVALID_HANDLE, QStringLiteral("Unknown contact handle"));
            return QStringList();
        }
        ids << id;
    }
    return ids;
}
