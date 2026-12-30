#include "connection.h"
#include "protocol.h"

#include <algorithm>
#include <iterator>
#include <CommHistory/DatabaseIO>
#include <CommHistory/Event>
#include <CommHistory/updateslistener.h>
#include <QFile>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QStandardPaths>
#include <TelepathyQt/Constants>

#include "accountname.h"
#include "disappearing.h"
#include "expirer.h"
#include "groupsadaptor.h"
#include "historycalls.h"
#include "historywriter.h"
#include "sharedfiles.h"
#include "messageparts.h"
#include "textchannel.h"

Q_LOGGING_CATEGORY(lcConnection, "telepathy.signal.connection", QtInfoMsg)

namespace {

// The files' contents, to go with their message. Files kept privately (not
// in the gallery) are then removed: commhistoryd keeps its own copy.
QList<LoadedFile> loaded(const QList<SavedFile> &files, bool keep)
{
    QList<LoadedFile> contents;
    for (const SavedFile &saved : files) {
        QFile file(saved.path);
        if (file.open(QIODevice::ReadOnly))
            contents << LoadedFile{QFileInfo(saved.path).fileName(), saved.contentType, file.readAll()};
        if (!keep)
            file.remove();
    }
    return contents;
}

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

Tp::FieldSpec singleField(const QString &name)
{
    Tp::FieldSpec spec;
    spec.name = name;
    spec.max = 1;
    return spec;
}

// Sends what is queued on the bus connection: the bus answers a call only
// after everything queued before it. QtDBus may otherwise drop a signal
// whose object is unregistered right after.
void flush(QDBusConnection bus)
{
    bus.call(QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.DBus"),
                                            QStringLiteral("/org/freedesktop/DBus"),
                                            QStringLiteral("org.freedesktop.DBus"),
                                            QStringLiteral("GetId")));
}

// Whether the history has the message as read. One not stored yet, which
// commhistoryd does shortly after delivery, is not read.
bool isReadInHistory(const QString &token)
{
    CommHistory::Event event;
    return CommHistory::DatabaseIO::instance()->getEventByMessageToken(token, event)
        && event.isValid() && event.isRead();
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
                                   const QString &account, std::unique_ptr<Backend> backend,
                                   Discovery::ReadBook readBook)
    : Tp::BaseConnection(dbusConnection, cmName, protocolName, parameters)
    , m_account(account)
    , m_backend(std::move(backend))
    , m_saveToGallery(saveToGallery(parameters))
{
    // The account's name in Settings is our Signal profile name.
    auto accountName = new AccountName(dbusConnection, account, this);
    connect(accountName, &AccountName::changed, m_backend.get(), &Backend::setProfileName);
    connect(accountName, &AccountName::found, this, [this](const QString &path) {
        m_accountPath = path;
        ensureRooms();
        mergeLinkedChats();
    });
    // The address book's people on Signal join the contact list.
    m_discovery = std::make_unique<Discovery>(
        std::move(readBook), [this](const QStringList &numbers, const QMap<QString, QString> &foundBefore) {
            m_backend->discover(numbers, foundBefore);
        },
        [this](const QList<QPair<QString, BookEntry>> &peers) { onFound(peers); },
        discoveredPath(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation),
                       account));
    // Disappearing messages: erased from the history at their deadline, and
    // from Presage's store once connected.
    m_expirer = new Expirer(
        [this](const QString &token) {
            return !m_accountPath.isEmpty()
                && deleted(this->dbusConnection().call(deleteMessageCall(m_accountPath, token),
                                                 QDBus::Block, 5000));
        },
        [this](const QString &chat, quint64 sentAt) { m_backend->forget(chat, sentAt); },
        expiryPath(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation), account),
        &QDateTime::currentMSecsSinceEpoch, this);
    // Received disappearing messages start their timers once read. Messages
    // marks whole conversations read, which libcommhistory announces as
    // group updates.
    m_disappearing = new Disappearing(
        &isReadInHistory,
        [this](const Expiry &expiry) { m_expirer->add(expiry); },
        unreadPath(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation), account),
        &QDateTime::currentMSecsSinceEpoch, this);
    // Read receipts go when Messages marks the messages read, likewise.
    m_readReceipts = std::make_unique<ReadReceipts>(
        &isReadInHistory,
        [this](const QString &sender, quint64 sentAt) { m_backend->markRead(sender, sentAt); });
    auto updates = new CommHistory::UpdatesListener(this);
    const auto check = [this] {
        m_disappearing->check();
        m_readReceipts->check();
    };
    connect(updates, &CommHistory::UpdatesListener::eventsAdded, this, check);
    connect(updates, &CommHistory::UpdatesListener::eventsUpdated, this, check);
    connect(updates, &CommHistory::UpdatesListener::groupsUpdated, this, check);
    connect(updates, &CommHistory::UpdatesListener::groupsUpdatedFull, this, check);
    // The account page's view of the groups, on the manager's bus name.
    m_groups = new QObject(this);
    new GroupsAdaptor(m_groups, m_backend.get());
    new DevicesAdaptor(m_groups, m_backend.get());
    auto *read = new ReadAdaptor(m_groups);
    connect(m_backend.get(), &Backend::readElsewhere, this,
            [this, read](const QString &author, quint64 sentAt) {
                const QString token = messageToken(author, sentAt);
                m_readReceipts->readElsewhere(token);
                read->announce(token);
            });
    new ShareAdaptor(m_groups, [this](const QString &chat, const QVariantMap &configuration,
                                      const QString &caption) {
        return shareFiles(chat, configuration, caption);
    });
    QDBusConnection(dbusConnection).registerObject(groupsPath(account), m_groups,
                                                   QDBusConnection::ExportAdaptors);
    auto requests = Tp::BaseConnectionRequestsInterface::create(this);
    requests->requestableChannelClasses = {TextChannel::requestableClass(),
                                           TextChannel::roomRequestableClass()};
    plugInterface(requests);
    auto contacts = Tp::BaseConnectionContactsInterface::create();
    contacts->setContactAttributeInterfaces(
        {TP_QT_IFACE_CONNECTION, TP_QT_IFACE_CONNECTION_INTERFACE_SIMPLE_PRESENCE,
         TP_QT_IFACE_CONNECTION_INTERFACE_ALIASING,
         TP_QT_IFACE_CONNECTION_INTERFACE_CONTACT_INFO,
         TP_QT_IFACE_CONNECTION_INTERFACE_CONTACT_LIST,
         TP_QT_IFACE_CONNECTION_INTERFACE_AVATARS});
    contacts->setGetContactAttributesCallback(
        Tp::memFun(this, &SignalConnection::contactAttributes));
    plugInterface(contacts);
    m_presence = Tp::BaseConnectionSimplePresenceInterface::create();
    m_presence->setStatuses(presenceStatuses());
    m_presence->setSetPresenceCallback(Tp::memFun(this, &SignalConnection::setPresence));
    plugInterface(m_presence);
    m_aliasing = Tp::BaseConnectionAliasingInterface::create();
    plugInterface(m_aliasing);
    m_contactInfo = Tp::BaseConnectionContactInfoInterface::create();
    // Names come from Signal profiles: announced, never set.
    m_contactInfo->setContactInfoFlags(Tp::ContactInfoFlagPush);
    m_contactInfo->setSupportedFields(
        {singleField(QStringLiteral("n")), singleField(QStringLiteral("fn"))});
    plugInterface(m_contactInfo);
    // Profile pictures come from Signal profiles: announced, never set here.
    m_avatars = Tp::BaseConnectionAvatarsInterface::create();
    m_avatars->setAvatarDetails(Tp::AvatarSpec(
        {QStringLiteral("image/jpeg"), QStringLiteral("image/png")}, 0, 0, 0, 0, 0, 0, 0));
    m_avatars->setGetKnownAvatarTokensCallback(
        [this](const Tp::UIntList &handles, Tp::DBusError *) {
            Tp::AvatarTokenMap tokens;
            for (const uint handle : handles) {
                const auto picture = m_pictures.constFind(handle);
                if (picture != m_pictures.constEnd())
                    tokens.insert(handle, picture->first);
            }
            return tokens;
        });
    m_avatars->setRequestAvatarsCallback([this](const Tp::UIntList &handles, Tp::DBusError *) {
        for (const uint handle : handles) {
            const auto picture = m_pictures.constFind(handle);
            if (picture != m_pictures.constEnd())
                m_avatars->avatarRetrieved(handle, picture->first, picture->second,
                                           avatarType(picture->second));
        }
    });
    plugInterface(m_avatars);
    m_contactList = Tp::BaseConnectionContactListInterface::create();
    // The list is the peers in the Signal store, which Telepathy cannot change.
    m_contactList->setCanChangeContactList(false);
    m_contactList->setContactListPersists(true);
    m_contactList->setDownloadAtConnection(true);
    m_contactList->setGetContactListAttributesCallback(
        Tp::memFun(this, &SignalConnection::contactListAttributes));
    plugInterface(m_contactList);

    setConnectCallback(Tp::memFun(this, &SignalConnection::doConnect));
    setCreateChannelCallback(Tp::memFun(this, &SignalConnection::channelFor));
    setInspectHandlesCallback(Tp::memFun(this, &SignalConnection::inspectHandles));
    setRequestHandlesCallback(Tp::memFun(this, &SignalConnection::requestHandles));
    connect(m_backend.get(), &Backend::connected, this, &SignalConnection::onBackendConnected);
    connect(m_backend.get(), &Backend::failed, this, &SignalConnection::onBackendFailed);
    connect(m_backend.get(), &Backend::messageReceived, this,
            &SignalConnection::onMessageReceived);
    connect(m_backend.get(), &Backend::sentElsewhere, this, &SignalConnection::onSentElsewhere);
    connect(m_backend.get(), &Backend::reactedElsewhere, this,
            &SignalConnection::onReactedElsewhere);
    connect(m_backend.get(), &Backend::typing, this, &SignalConnection::onTyping);
    connect(m_backend.get(), &Backend::sendFailed, this, &SignalConnection::onSendFailed);
    connect(m_backend.get(), &Backend::receiptReceived, this, &SignalConnection::onReceipt);
    connect(m_backend.get(), &Backend::peerNamed, this, &SignalConnection::onPeerNamed);
    connect(m_backend.get(), &Backend::avatarReceived, this, &SignalConnection::onAvatarReceived);
    connect(m_backend.get(), &Backend::peersListed, this, &SignalConnection::onPeersListed);
    connect(m_backend.get(), &Backend::discovered, this,
            [this](const QMap<QString, QString> &found) { m_discovery->discovered(found); });
    connect(m_backend.get(), &Backend::linked, this,
            [this](const QMap<QString, QString> &chats) {
                m_chats = chats;
                mergeLinkedChats();
            });
    connect(m_backend.get(), &Backend::groupTitled, this, &SignalConnection::onGroupTitled);
    connect(m_backend.get(), &Backend::groupPictureReceived, this,
            [this](const QString &group, const QString &, const QByteArray &picture) {
                m_groupPictures.insert(group, picture);
                if (TextChannel *room = existingRoom(group))
                    room->setPicture(picture);
            });
    connect(m_backend.get(), &Backend::groupsListed, this, [this](const QList<GroupEntry> &groups) {
        m_joined.clear();
        std::copy_if(groups.cbegin(), groups.cend(), std::back_inserter(m_joined),
                     [](const GroupEntry &group) { return group.membership == GroupEntry::Membership::Member; });
        for (const GroupEntry &group : std::as_const(m_joined)) {
            if (!group.title.isEmpty() && m_titles.value(group.id) != group.title)
                onGroupTitled(group.id, group.title);
            if (TextChannel *room = existingRoom(group.id)) {
                room->setDescription(group.description);
                room->setMembers(handlesOf(group.members));
                room->setMemberRoles(rolesOf(group.roles), titlesOf(group.titles));
            }
        }
        ensureRooms();
    });
    connect(m_backend.get(), &Backend::timerChanged, this, &SignalConnection::onTimerChanged);
    connect(m_backend.get(), &Backend::reacted, this, &SignalConnection::onReacted);
    connect(m_backend.get(), &Backend::messageEdited, this, &SignalConnection::onMessageEdited);
    connect(m_backend.get(), &Backend::editedElsewhere, this, &SignalConnection::onEditedElsewhere);
    // commhistoryd removes a message deleted for everyone from the history.
    connect(m_backend.get(), &Backend::messageDeleted, this,
            [this](const QString &sender, quint64 sentAt) {
                if (!m_accountPath.isEmpty())
                    this->dbusConnection().asyncCall(
                        deleteMessageCall(m_accountPath, messageToken(sender, sentAt)));
            });
    connect(m_backend.get(), &Backend::sentExpiring, this,
            [this](const QString &chat, quint64 sentAt, uint timer) {
                Expiry expiry;
                expiry.token = messageToken(chat, sentAt);
                expiry.chat = chat;
                expiry.sentAt = sentAt;
                expiry.expiresAt = QDateTime::currentMSecsSinceEpoch() + qint64(timer) * 1000;
                m_expirer->add(expiry);
            });
    // BaseConnection emits disconnected() for the D-Bus Disconnect method.
    connect(this, &Tp::BaseConnection::disconnected, this,
            &SignalConnection::onDisconnectRequested);
}

// tp-qt keeps a connection's bus name after the connection is gone.
SignalConnection::~SignalConnection()
{
    qCInfo(lcConnection) << "destroyed" << uniqueName() << "status" << status();
    // Mission Control follows a connection by its status: one that goes away
    // still connected would look alive to it for good.
    if (status() != Tp::ConnectionStatusDisconnected)
        setStatus(Tp::ConnectionStatusDisconnected, Tp::ConnectionStatusReasonNetworkError);
    flush(dbusConnection());
    dbusConnection().unregisterObject(groupsPath(m_account));
    if (isRegistered()) {
        dbusConnection().unregisterObject(objectPath());
        dbusConnection().unregisterService(busName());
    }
}

void SignalConnection::doConnect(Tp::DBusError *)
{
    qCInfo(lcConnection) << "connecting" << uniqueName();
    setStatus(Tp::ConnectionStatusConnecting, Tp::ConnectionStatusReasonRequested);
    m_backend->found(m_discovery->foundBefore());
    m_backend->start();
}

// Messages opens a group as one only when the history has its room, which
// commhistoryd makes when someone first writes there: ask it for it now.
void SignalConnection::ensureRooms()
{
    if (m_accountPath.isEmpty())
        return;
    for (const GroupEntry &group : std::as_const(m_joined)) {
        QDBusMessage ensure = QDBusMessage::createMethodCall(
            QStringLiteral("org.nemomobile.CommHistory"),
            QStringLiteral("/io/github/sailfish_telepathy/History"),
            QStringLiteral("io.github.sailfish_telepathy.History"), QStringLiteral("EnsureRoom"));
        ensure << m_accountPath << group.id << group.title;
        dbusConnection().asyncCall(ensure);
    }
}

// A person written to at a linked ID before the link was known has a
// conversation there too: it joins the one the chat is kept under, and their
// messages anywhere take the chat's tokens, as do those waiting to be read
// or to disappear.
void SignalConnection::mergeLinkedChats()
{
    if (m_accountPath.isEmpty())
        return;
    for (auto link = m_chats.constBegin(); link != m_chats.constEnd(); ++link) {
        HistoryWriter().mergeChat(m_accountPath, link.key(), link.value());
        relinkTokens(m_accountPath, link.key(), link.value(), this, [](bool ok) {
            if (!ok)
                qCWarning(lcConnection) << "giving linked messages the chat's tokens failed";
        });
        m_expirer->relink(link.key(), link.value());
        m_disappearing->relink(link.key(), link.value());
        m_readReceipts->relink(link.key(), link.value());
    }
}

void SignalConnection::onBackendConnected()
{
    qCInfo(lcConnection) << "connected" << uniqueName();
    setSelfContact(Handles::Self, m_account);
    setStatus(Tp::ConnectionStatusConnected, Tp::ConnectionStatusReasonRequested);
    m_expirer->setOnline(true);
    // Joined groups get their conversations (ensureRooms) from the list.
    m_backend->listGroups();
    // Until the back end lists the peers in the store.
    m_contactList->setContactListState(Tp::ContactListStateWaiting);
    m_presence->setPresences(
        {{Handles::Self, presence(Tp::ConnectionPresenceTypeAvailable, Available)}});
}

void SignalConnection::onBackendFailed(Backend::Failure failure)
{
    qCInfo(lcConnection) << "backend failed" << uniqueName() << int(failure) << "status" << status();
    m_expirer->setOnline(false);
    setStatus(Tp::ConnectionStatusDisconnected, reasonFor(failure));
    flush(dbusConnection());
    // Lets the connection manager release this connection.
    Q_EMIT disconnected();
}

void SignalConnection::onDisconnectRequested()
{
    qCInfo(lcConnection) << "disconnect requested" << uniqueName() << "status" << status();
    if (status() == Tp::ConnectionStatusDisconnected)
        return;
    m_expirer->setOnline(false);
    m_backend->stop();
    setStatus(Tp::ConnectionStatusDisconnected, Tp::ConnectionStatusReasonRequested);
}

uint SignalConnection::setPresence(const QString &, const QString &, Tp::DBusError *)
{
    return Handles::Self;
}

Tp::ContactAttributesMap SignalConnection::contactAttributes(const Tp::UIntList &handles,
                                                             const QStringList &interfaces,
                                                             Tp::DBusError *error)
{
    const bool withPresence = interfaces.contains(TP_QT_IFACE_CONNECTION_INTERFACE_SIMPLE_PRESENCE);
    const Tp::SimpleContactPresences presences =
        withPresence ? m_presence->getPresences(handles) : Tp::SimpleContactPresences();
    Tp::ContactAttributesMap attributes;
    for (const uint handle : handles) {
        const QString id = idFor(handle);
        if (id.isEmpty()) {
            error->set(TP_QT_ERROR_INVALID_HANDLE, QStringLiteral("Unknown contact handle"));
            return Tp::ContactAttributesMap();
        }
        attributes[handle][TP_QT_IFACE_CONNECTION + QLatin1String("/contact-id")] = id;
        if (withPresence)
            attributes[handle][TP_QT_IFACE_CONNECTION_INTERFACE_SIMPLE_PRESENCE
                               + QLatin1String("/presence")] =
                QVariant::fromValue(presences.value(handle));
        const auto name = m_names.constFind(handle);
        // Aliasing always gives an alias: the contact's ID until they are named.
        if (interfaces.contains(TP_QT_IFACE_CONNECTION_INTERFACE_ALIASING))
            attributes[handle][TP_QT_IFACE_CONNECTION_INTERFACE_ALIASING
                               + QLatin1String("/alias")] = aliasOf(handle, id);
        if ((name != m_names.constEnd() || m_book.contains(handle))
            && interfaces.contains(TP_QT_IFACE_CONNECTION_INTERFACE_CONTACT_INFO))
            attributes[handle][TP_QT_IFACE_CONNECTION_INTERFACE_CONTACT_INFO
                               + QLatin1String("/info")] = QVariant::fromValue(infoOf(handle));
        const auto picture = m_pictures.constFind(handle);
        if (picture != m_pictures.constEnd()
            && interfaces.contains(TP_QT_IFACE_CONNECTION_INTERFACE_AVATARS))
            attributes[handle][TP_QT_IFACE_CONNECTION_INTERFACE_AVATARS
                               + QLatin1String("/token")] = picture->first;
        if (interfaces.contains(TP_QT_IFACE_CONNECTION_INTERFACE_CONTACT_LIST)) {
            const uint state =
                m_listed.contains(handle) ? Tp::SubscriptionStateYes : Tp::SubscriptionStateNo;
            attributes[handle][TP_QT_IFACE_CONNECTION_INTERFACE_CONTACT_LIST
                               + QLatin1String("/subscribe")] = state;
            attributes[handle][TP_QT_IFACE_CONNECTION_INTERFACE_CONTACT_LIST
                               + QLatin1String("/publish")] = state;
        }
    }
    return attributes;
}

void SignalConnection::onMessageReceived(const IncomingMessage &message)
{
    const QPair<QString, quint64> key(message.sender, message.sentAt);
    if (m_delivered.contains(key))
        return;
    const uint sender = m_handles.ensure(message.sender);
    list(sender, message.sender);
    TextChannel *channel = message.group.isEmpty()
        ? channelWith(sender)
        : roomWith(m_rooms.ensure(message.group), sender);
    if (!channel)
        return;
    channel->receive(withFiles(
        incomingParts(message, sender, QDateTime::currentDateTimeUtc(), nameOf(sender)),
        loaded(message.files, m_saveToGallery)));
    m_delivered.insert(key);
    m_unacknowledged.insert(messageToken(message.sender, message.sentAt), key);
    m_readReceipts->received(messageToken(message.sender, message.sentAt), message.sender, message.sentAt);
    awaitReading(message);
}

// Our message sent on another device shows as ours, as if sent here.
void SignalConnection::onSentElsewhere(const IncomingMessage &message)
{
    const Tp::MessagePartList parts =
        sentElsewhereParts(message, selfHandle(), selfID(), QDateTime::currentDateTimeUtc());
    const QString token = parts[0].value(QStringLiteral("message-token")).variant().toString();
    if (m_sentElsewhere.contains(token))
        return;
    TextChannel *channel = message.group.isEmpty()
        ? channelWith(m_handles.ensure(message.sender))
        : roomWith(m_rooms.ensure(message.group), selfHandle());
    if (!channel)
        return;
    channel->receive(withFiles(parts, loaded(message.files, m_saveToGallery)));
    m_sentElsewhere.insert(token);
}

// A disappearing message's timer starts once it is read.
void SignalConnection::awaitReading(const IncomingMessage &message)
{
    if (message.expireTimer == 0)
        return;
    Unread unread;
    unread.token = messageToken(message.sender, message.sentAt);
    unread.chat = message.group.isEmpty() ? message.sender : message.group;
    unread.sentAt = message.sentAt;
    unread.timer = message.expireTimer;
    m_disappearing->received(unread);
}

// commhistoryd edits the original in place and marks it edited.
void SignalConnection::onMessageEdited(const IncomingMessage &edit)
{
    const uint sender = m_handles.ensure(edit.sender);
    TextChannel *channel = edit.group.isEmpty() ? channelWith(sender)
                                                : roomWith(m_rooms.ensure(edit.group), sender);
    if (!channel)
        return;
    channel->receive(editParts(edit, sender, QDateTime::currentDateTimeUtc(), nameOf(sender)));
    awaitReading(edit);
}

// Our edit made on another device changes our message where it is kept.
void SignalConnection::onEditedElsewhere(const IncomingMessage &edit)
{
    TextChannel *channel = edit.group.isEmpty()
        ? channelWith(m_handles.ensure(edit.sender))
        : roomWith(m_rooms.ensure(edit.group), selfHandle());
    if (!channel)
        return;
    channel->receive(editedElsewhereParts(edit, selfHandle(), selfID(), QDateTime::currentDateTimeUtc()));
}

Tp::BaseChannelPtr SignalConnection::channelFor(const QVariantMap &request, Tp::DBusError *error)
{
    // tp-qt passes a request by TargetID on unchanged.
    if (request.value(channelKey("TargetHandleType")).toUInt() == Tp::HandleTypeRoom)
        return roomFor(request, error);
    const uint target = request.contains(channelKey("TargetHandle"))
        ? request.value(channelKey("TargetHandle")).toUInt()
        : requestHandles(Tp::HandleTypeContact,
                         {request.value(channelKey("TargetID")).toString()}, error)
              .value(0);
    const QString targetID = m_handles.id(target);
    if (targetID.isEmpty()) {
        error->set(TP_QT_ERROR_INVALID_HANDLE, QStringLiteral("Unknown contact handle"));
        return Tp::BaseChannelPtr();
    }
    const uint initiator =
        request.value(channelKey("InitiatorHandle"), selfHandle())
            .toUInt();
    return Tp::BaseChannelPtr(new TextChannel(
        this, Tp::HandleTypeContact, target, targetID, initiator, idFor(initiator),
        [this, targetID](const QString &text, const std::optional<QuoteToSend> &quote) {
            return send(targetID, text, quote);
        },
        [this, targetID](const ReactionToSend &reaction) { return react(targetID, reaction); },
        [this, targetID](quint64 targetSentAt, const QString &text,
                         const std::optional<QuoteToSend> &quote) {
            return edit(targetID, targetSentAt, text, quote);
        },
        [this, targetID](const QString &token) { return deleteOurs(targetID, token, false); },
        [this](const QString &token) { onAcknowledged(token); },
        [this, targetID](bool started) { m_backend->sendTyping(targetID, started); }));
}

Tp::BaseChannelPtr SignalConnection::roomFor(const QVariantMap &request, Tp::DBusError *error)
{
    // tp-qt passes a request by TargetID on unchanged.
    const uint room = request.contains(channelKey("TargetHandle"))
        ? request.value(channelKey("TargetHandle")).toUInt()
        : requestHandles(Tp::HandleTypeRoom, {request.value(channelKey("TargetID")).toString()},
                         error)
              .value(0);
    const QString group = m_rooms.id(room);
    if (group.isEmpty()) {
        error->set(TP_QT_ERROR_INVALID_HANDLE, QStringLiteral("Unknown room handle"));
        return Tp::BaseChannelPtr();
    }
    const uint initiator = request.value(channelKey("InitiatorHandle"), selfHandle()).toUInt();
    auto channel = new TextChannel(
        this, Tp::HandleTypeRoom, room, group, initiator, idFor(initiator),
        [this, group](const QString &text, const std::optional<QuoteToSend> &quote) {
            return sendToGroup(group, text, quote);
        },
        [this, group](const ReactionToSend &reaction) { return reactInGroup(group, reaction); },
        [this, group](quint64 targetSentAt, const QString &text,
                      const std::optional<QuoteToSend> &quote) {
            return editInGroup(group, targetSentAt, text, quote);
        },
        [this, group](const QString &token) { return deleteOurs(group, token, true); },
        [this](const QString &token) { onAcknowledged(token); },
        [this, group](bool started) { m_backend->sendTyping(group, started); });
    channel->setTitle(m_titles.value(group));
    channel->setPicture(m_groupPictures.value(group));
    for (const GroupEntry &joined : std::as_const(m_joined)) {
        if (joined.id == group) {
            channel->setDescription(joined.description);
            channel->setMembers(handlesOf(joined.members));
            channel->setMemberRoles(rolesOf(joined.roles), titlesOf(joined.titles));
        }
    }
    return Tp::BaseChannelPtr(channel);
}

void SignalConnection::onGroupTitled(const QString &group, const QString &title)
{
    m_titles.insert(group, title);
    if (TextChannel *room = existingRoom(group))
        room->setTitle(title);
}

TextChannel *SignalConnection::existingRoom(const QString &group)
{
    const QVariantMap request{
        {channelKey("ChannelType"), TP_QT_IFACE_CHANNEL_TYPE_TEXT},
        {channelKey("TargetHandleType"), uint(Tp::HandleTypeRoom)},
        {channelKey("TargetHandle"), m_rooms.ensure(group)},
    };
    Tp::DBusError error;
    // Every channel of this connection comes from channelFor().
    return static_cast<TextChannel *>(getExistingChannel(request, &error).data());
}

Tp::HandleOwnerMap SignalConnection::rolesOf(const QHash<QString, uint> &roles)
{
    Tp::HandleOwnerMap handles;
    for (auto role = roles.cbegin(); role != roles.cend(); ++role)
        handles.insert(m_handles.ensure(role.key()), role.value());
    return handles;
}

Tp::HandleIdentifierMap SignalConnection::titlesOf(const QHash<QString, QString> &titles)
{
    Tp::HandleIdentifierMap handles;
    for (auto title = titles.cbegin(); title != titles.cend(); ++title)
        handles.insert(m_handles.ensure(title.key()), title.value());
    return handles;
}

Tp::UIntList SignalConnection::handlesOf(const QStringList &peers)
{
    Tp::UIntList handles;
    for (const QString &peer : peers)
        handles << m_handles.ensure(peer);
    return handles;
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
        const QString id = handleType == Tp::HandleTypeContact ? idFor(handle)
            : handleType == Tp::HandleTypeRoom              ? m_rooms.id(handle)
                                                            : QString();
        if (id.isEmpty()) {
            error->set(TP_QT_ERROR_INVALID_HANDLE, QStringLiteral("Unknown contact handle"));
            return QStringList();
        }
        ids << id;
    }
    return ids;
}

Tp::UIntList SignalConnection::requestHandles(uint handleType, const QStringList &ids,
                                              Tp::DBusError *error)
{
    Tp::UIntList handles;
    for (const QString &id : ids) {
        if (handleType == Tp::HandleTypeRoom) {
            const std::optional<QString> group = parseGroupId(id);
            if (!group) {
                error->set(TP_QT_ERROR_INVALID_HANDLE, QStringLiteral("Not a Signal group ID"));
                return Tp::UIntList();
            }
            handles << m_rooms.ensure(*group);
            continue;
        }
        const std::optional<QString> peer =
            handleType == Tp::HandleTypeContact ? parsePeer(id) : std::nullopt;
        if (!peer) {
            error->set(TP_QT_ERROR_INVALID_HANDLE, QStringLiteral("Not a Signal contact ID"));
            return Tp::UIntList();
        }
        handles << m_handles.ensure(m_chats.value(*peer, *peer));
    }
    return handles;
}

// tp-qt compares a requested TargetID as given; peers are matched by their
// canonical ACI or PNI.
bool SignalConnection::matchChannel(const Tp::BaseChannelPtr &channel,
                                    const QVariantMap &request, Tp::DBusError *error)
{
    if (request.contains(channelKey("TargetHandle")) || !request.contains(channelKey("TargetID")))
        return Tp::BaseConnection::matchChannel(channel, request, error);
    const QString targetID = request.value(channelKey("TargetID")).toString();
    const std::optional<QString> canonicalID =
        request.value(channelKey("TargetHandleType")).toUInt() == Tp::HandleTypeRoom
        ? parseGroupId(targetID)
        : parsePeer(targetID);
    if (!canonicalID)
        return false;
    QVariantMap canonical = request;
    canonical[channelKey("TargetID")] = m_chats.value(*canonicalID, *canonicalID);
    return Tp::BaseConnection::matchChannel(channel, canonical, error);
}

QString SignalConnection::send(const QString &recipient, const QString &text,
                               const std::optional<QuoteToSend> &quote)
{
    OutgoingMessage message;
    message.recipient = recipient;
    message.sentAt = nextSentAt();
    message.text = text;
    message.quote = fromUs(quote);
    m_backend->send(message);
    return messageToken(recipient, message.sentAt);
}

bool SignalConnection::shareFiles(const QString &chat, const QVariantMap &configuration,
                                  const QString &caption)
{
    const std::optional<QString> peer = parsePeer(chat);
    const std::optional<QString> group = peer ? std::nullopt : parseGroupId(chat);
    if (!peer && !group)
        return false;
    QVariant resources = configuration.value(QStringLiteral("resources"));
    if (resources.userType() == qMetaTypeId<QDBusArgument>())
        resources = qdbus_cast<QVariantList>(resources.value<QDBusArgument>());
    const QList<SharedFile> files = sharedFiles(resources.toList());
    if (files.isEmpty())
        return false;

    const QString target = peer ? *peer : *group;
    const quint64 sentAt = nextSentAt();
    if (group)
        m_groupSends.insert(sentAt, *group);
    m_backend->sendFiles(target, sentAt, files, caption);
    // commhistoryd may not watch a channel opened for this yet: store the
    // message ourselves, and name the event in the announcement.
    SentMessage sent;
    sent.account = m_accountPath;
    sent.chat = target;
    sent.text = sharedText(caption, files);
    sent.sentAt = sentAt;
    sent.token = messageToken(target, sentAt);
    const std::optional<int> eventId =
        m_accountPath.isEmpty() ? std::nullopt : HistoryWriter().storeSent(sent);
    TextChannel *channel = peer ? channelWith(m_handles.ensure(*peer))
                                : roomWith(m_rooms.ensure(*group), selfHandle());
    if (channel)
        channel->announceSent(sentParts(sent.text, sentAt, eventId), sent.token);
    return true;
}

QString SignalConnection::sendToGroup(const QString &group, const QString &text,
                                      const std::optional<QuoteToSend> &quote)
{
    OutgoingMessage message;
    message.group = group;
    message.sentAt = nextSentAt();
    m_groupSends.insert(message.sentAt, group);
    message.text = text;
    message.quote = fromUs(quote);
    m_backend->send(message);
    return messageToken(group, message.sentAt);
}

// A reaction to our own message names no sender: it is from us.
QString SignalConnection::react(const QString &peer, const ReactionToSend &reaction)
{
    const quint64 sentAt = nextSentAt();
    m_backend->sendReaction(peer, sentAt, fromUs(reaction));
    return messageToken(peer, sentAt);
}

QString SignalConnection::reactInGroup(const QString &group, const ReactionToSend &reaction)
{
    const quint64 sentAt = nextSentAt();
    m_groupSends.insert(sentAt, group);
    m_backend->sendReaction(group, sentAt, fromUs(reaction));
    return messageToken(group, sentAt);
}

QString SignalConnection::edit(const QString &peer, quint64 targetSentAt, const QString &text,
                               const std::optional<QuoteToSend> &quote)
{
    const quint64 sentAt = nextSentAt();
    m_backend->sendEdit(peer, sentAt, targetSentAt, text, fromUs(quote));
    return messageToken(peer, sentAt);
}

QString SignalConnection::editInGroup(const QString &group, quint64 targetSentAt,
                                      const QString &text, const std::optional<QuoteToSend> &quote)
{
    const quint64 sentAt = nextSentAt();
    m_groupSends.insert(sentAt, group);
    m_backend->sendEdit(group, sentAt, targetSentAt, text, fromUs(quote));
    return messageToken(group, sentAt);
}

// Signal's apps delete for everyone only our message from the last day:
// refused at once otherwise, so that the history keeps it.
QString SignalConnection::deleteOurs(const QString &chat, const QString &token, bool group)
{
    static const quint64 maxAge = 24 * 60 * 60 * 1000;
    const std::optional<quint64> target = sentAtIn(token, chat);
    const quint64 sentAt = nextSentAt();
    if (!target || *target > sentAt || sentAt - *target > maxAge)
        return QString();
    if (group)
        m_groupSends.insert(sentAt, chat);
    m_backend->sendDelete(chat, sentAt, *target);
    return messageToken(chat, sentAt);
}

// A quote of our own message names no sender: it is from us.
std::optional<QuoteToSend> SignalConnection::fromUs(std::optional<QuoteToSend> quote) const
{
    if (quote && quote->author.isEmpty())
        quote->author = selfID();
    return quote;
}

ReactionToSend SignalConnection::fromUs(ReactionToSend reaction) const
{
    if (reaction.targetAuthor.isEmpty())
        reaction.targetAuthor = selfID();
    return reaction;
}

// The timestamp identifies the message to Signal, so keep it unique.
quint64 SignalConnection::nextSentAt()
{
    m_lastSentAt = qMax(quint64(QDateTime::currentMSecsSinceEpoch()), m_lastSentAt + 1);
    return m_lastSentAt;
}

void SignalConnection::onSendFailed(const QString &recipient, quint64 sentAt,
                                    Backend::SendFailure failure)
{
    const Tp::DeliveryStatus status = failure == Backend::SendFailure::Permanent
        ? Tp::DeliveryStatusPermanentlyFailed
        : Tp::DeliveryStatusTemporarilyFailed;
    // A failed group send names the group.
    if (m_groupSends.value(sentAt) == recipient) {
        const uint room = m_rooms.ensure(recipient);
        reportInRoom(recipient, sentAt, room, recipient, status);
        return;
    }
    reportDelivery(recipient, sentAt, status);
}

void SignalConnection::onReceipt(const QString &recipient, quint64 sentAt,
                                 Backend::Receipt receipt)
{
    const Tp::DeliveryStatus status =
        receipt == Backend::Receipt::Read ? Tp::DeliveryStatusRead : Tp::DeliveryStatusDelivered;
    // Each member's phone sends receipts for a group message: the first of
    // each kind marks it.
    const auto group = m_groupSends.constFind(sentAt);
    if (group != m_groupSends.constEnd()) {
        if (m_groupReported.contains({sentAt, uint(status)}))
            return;
        m_groupReported.insert({sentAt, uint(status)});
        reportInRoom(*group, sentAt, m_handles.ensure(recipient), recipient, status);
        return;
    }
    reportDelivery(recipient, sentAt, status);
}

void SignalConnection::reportInRoom(const QString &group, quint64 sentAt, uint reporter,
                                    const QString &reporterId, Tp::DeliveryStatus status)
{
    TextChannel *room = roomWith(m_rooms.ensure(group), reporter);
    if (!room)
        return;
    room->receive(deliveryReport(messageToken(group, sentAt), reporter, reporterId, status));
}

Tp::ContactAttributesMap SignalConnection::contactListAttributes(const QStringList &interfaces,
                                                                 bool, Tp::DBusError *error)
{
    return contactAttributes(Tp::UIntList(m_listed.values()),
                             interfaces + QStringList{TP_QT_IFACE_CONNECTION_INTERFACE_CONTACT_LIST},
                             error);
}

void SignalConnection::onPeersListed(const QStringList &peers)
{
    // Listed again, as when a linked device gets the main phone's
    // contacts: the new peers join the list as they would by writing.
    if (m_contactList->contactListState() == Tp::ContactListStateSuccess) {
        for (const QString &peer : peers)
            list(m_handles.ensure(peer), peer);
        return;
    }
    for (const QString &peer : peers)
        m_listed.insert(m_handles.ensure(peer));
    m_contactList->setContactListState(Tp::ContactListStateSuccess);
    m_discovery->connected();
}

void SignalConnection::onFound(const QList<QPair<QString, BookEntry>> &peers)
{
    for (const auto &peer : peers) {
        const uint handle = m_handles.ensure(peer.first);
        m_book.insert(handle, peer.second);
        if (!m_listed.contains(handle)) {
            list(handle, peer.first);
            continue;
        }
        m_contactInfo->contactInfoChanged(handle, infoOf(handle));
        Tp::AliasPair changed;
        changed.handle = handle;
        changed.alias = aliasOf(handle, peer.first);
        m_aliasing->aliasesChanged({changed});
    }
}

// The Signal profile's name, else the address book's, else the ID.
QString SignalConnection::aliasOf(uint handle, const QString &id) const
{
    const QString name = nameOf(handle);
    return name.isEmpty() ? id : name;
}

// The Signal profile's name, else the address book's; empty when neither
// names the peer.
QString SignalConnection::nameOf(uint handle) const
{
    const auto name = m_names.constFind(handle);
    if (name != m_names.constEnd())
        return alias(*name);
    const auto entry = m_book.constFind(handle);
    if (entry != m_book.constEnd())
        return alias(PeerName{entry->given, entry->family});
    return QString();
}

// The address book's name and number join the peer to its person there,
// so they win over the Signal profile's name.
Tp::ContactInfoFieldList SignalConnection::infoOf(uint handle) const
{
    const auto entry = m_book.constFind(handle);
    if (entry != m_book.constEnd())
        return contactInfo(*entry);
    const auto name = m_names.constFind(handle);
    return name == m_names.constEnd() ? Tp::ContactInfoFieldList() : contactInfo(*name);
}

void SignalConnection::list(uint peer, const QString &id)
{
    if (m_listed.contains(peer))
        return;
    m_listed.insert(peer);
    Tp::ContactSubscriptions mutual;
    mutual.subscribe = Tp::SubscriptionStateYes;
    mutual.publish = Tp::SubscriptionStateYes;
    m_contactList->contactsChangedWithID({{peer, mutual}}, {{peer, id}}, {});
}

// Messages shows no timer of its own: the change is told as a silent line.
void SignalConnection::onTimerChanged(const TimerChange &change)
{
    const QPair<QString, quint64> key(change.sender, change.sentAt);
    if (m_delivered.contains(key))
        return;
    const uint sender = m_handles.ensure(change.sender);
    TextChannel *channel = change.group.isEmpty()
        ? channelWith(sender)
        : roomWith(m_rooms.ensure(change.group), sender);
    if (!channel)
        return;
    channel->receive(noticeParts(messageToken(change.sender, change.sentAt), sender, change.sender,
                                 change.sentAt, timerText(change.timer),
                                 QDateTime::currentDateTimeUtc()));
    m_delivered.insert(key);
}

// A reaction names the message it reacts to as the history keeps it, for
// commhistoryd to keep it there. Its silent line from the reactor quotes the
// start of that message, unless the chat's messages disappear: the quote
// would outlive them.
void SignalConnection::onReacted(const Reaction &reaction)
{
    const QPair<QString, quint64> key(reaction.sender, reaction.sentAt);
    if (m_delivered.contains(key))
        return;
    const uint sender = m_handles.ensure(reaction.sender);
    TextChannel *channel = reaction.group.isEmpty()
        ? channelWith(sender)
        : roomWith(m_rooms.ensure(reaction.group), sender);
    if (!channel)
        return;
    channel->receive(reactionParts(reaction, messageToken(reaction.sender, reaction.sentAt),
                                   sender, reaction.sender));
    m_delivered.insert(key);
}

// Our reaction made on another device, from us under our token in the chat;
// commhistoryd keeps it as ours and adds no line.
void SignalConnection::onReactedElsewhere(const Reaction &reaction)
{
    const QString token = messageToken(
        reaction.group.isEmpty() ? reaction.sender : reaction.group, reaction.sentAt);
    if (m_sentElsewhere.contains(token))
        return;
    TextChannel *channel = reaction.group.isEmpty()
        ? channelWith(m_handles.ensure(reaction.sender))
        : roomWith(m_rooms.ensure(reaction.group), selfHandle());
    if (!channel)
        return;
    channel->receive(reactionParts(reaction, token, selfHandle(), selfID()));
    m_sentElsewhere.insert(token);
}

// Typing shows only in a chat already open: it opens none.
void SignalConnection::onTyping(const QString &sender, const QString &group, bool started)
{
    const uint contact = m_handles.ensure(sender);
    const bool room = !group.isEmpty();
    const QVariantMap request{
        {channelKey("ChannelType"), TP_QT_IFACE_CHANNEL_TYPE_TEXT},
        {channelKey("TargetHandleType"), uint(room ? Tp::HandleTypeRoom : Tp::HandleTypeContact)},
        {channelKey("TargetHandle"), room ? m_rooms.ensure(group) : contact},
    };
    Tp::DBusError error;
    const Tp::BaseChannelPtr channel = getExistingChannel(request, &error);
    if (channel)
        static_cast<TextChannel *>(channel.data())->typing(contact, started);
}

// A reaction, on the message as the history keeps it: its header alone, as
// commhistoryd tells of it in its own words.
Tp::MessagePartList SignalConnection::reactionParts(const Reaction &reaction, const QString &token,
                                                    uint sender, const QString &senderId) const
{
    const QStringList targets = reactionTargets(reaction);
    QString target = targets.value(0);
    for (const QString &token : targets) {
        if (HistoryWriter().text(token)) {
            target = token;
            break;
        }
    }
    return withReaction({noticeHeader(token, sender, senderId, reaction.sentAt,
                                      QDateTime::currentDateTimeUtc())},
                        target, reaction.emoji);
}

void SignalConnection::onAvatarReceived(const QString &peer, const QString &token,
                                        const QByteArray &picture)
{
    const uint handle = m_handles.ensure(peer);
    const auto known = m_pictures.constFind(handle);
    if (known != m_pictures.constEnd() && known->first == token)
        return;
    m_pictures.insert(handle, qMakePair(token, picture));
    m_avatars->avatarUpdated(handle, token);
}

void SignalConnection::onPeerNamed(const QString &peer, const PeerName &name)
{
    const uint handle = m_handles.ensure(peer);
    m_names.insert(handle, name);
    Tp::AliasPair changed;
    changed.handle = handle;
    changed.alias = alias(name);
    m_aliasing->aliasesChanged({changed});
    m_contactInfo->contactInfoChanged(handle, infoOf(handle));
}

void SignalConnection::reportDelivery(const QString &recipient, quint64 sentAt,
                                      Tp::DeliveryStatus status)
{
    const uint peer = m_handles.ensure(recipient);
    TextChannel *channel = channelWith(peer);
    if (!channel)
        return;
    channel->receive(deliveryReport(messageToken(recipient, sentAt), peer, recipient, status));
}

void SignalConnection::onAcknowledged(const QString &token)
{
    const QPair<QString, quint64> message = m_unacknowledged.take(token);
    if (!message.first.isEmpty())
        m_backend->acknowledge(message.first, message.second);
}

// The group's room, announced as an incoming one if it is not open.
TextChannel *SignalConnection::roomWith(uint room, uint sender)
{
    const QVariantMap request{
        {channelKey("ChannelType"), TP_QT_IFACE_CHANNEL_TYPE_TEXT},
        {channelKey("TargetHandleType"), uint(Tp::HandleTypeRoom)},
        {channelKey("TargetHandle"), room},
        {channelKey("InitiatorHandle"), sender},
    };
    bool yours = false;
    Tp::DBusError error;
    const Tp::BaseChannelPtr channel = ensureChannel(request, yours, false, &error);
    return static_cast<TextChannel *>(channel.data());
}

// The peer's channel, announced as an incoming one if it is not open.
TextChannel *SignalConnection::channelWith(uint peer)
{
    const QVariantMap request{
        {channelKey("ChannelType"), TP_QT_IFACE_CHANNEL_TYPE_TEXT},
        {channelKey("TargetHandleType"), uint(Tp::HandleTypeContact)},
        {channelKey("TargetHandle"), peer},
        {channelKey("InitiatorHandle"), peer},
    };
    bool yours = false;
    Tp::DBusError error;
    const Tp::BaseChannelPtr channel = ensureChannel(request, yours, false, &error);
    // Every channel of this connection comes from channelFor().
    return static_cast<TextChannel *>(channel.data());
}
