#include <QtTest>

#include <TelepathyQt/BaseConnection>
#include <TelepathyQt/BaseConnectionManager>
#include <TelepathyQt/ChannelFactory>
#include <TelepathyQt/Connection>
#include <TelepathyQt/Contact>
#include <TelepathyQt/ContactFactory>
#include <TelepathyQt/ContactManager>
#include <TelepathyQt/PendingReady>
#include <TelepathyQt/Constants>
#include <TelepathyQt/Types>

#include <memory>

#include <CommHistory/DatabaseIO>
#include <CommHistory/Event>
#include <CommHistory/EventModel>
#include <CommHistory/Group>
#include <CommHistory/GroupModel>
#include <CommHistory/Recipient>

#include "backend.h"
#include "discovery.h"
#include "handles.h"
#include "messageparts.h"
#include "protocol.h"
#include "fakehistoryservice.h"
#include "fakemissioncontrol.h"
#include "testbus.h"

namespace {

const QString Account = QStringLiteral("+358401234567");

struct SentEdit
{
    QString chat;
    quint64 sentAt = 0;
    quint64 targetSentAt = 0;
    QString text;
    std::optional<QuoteToSend> quote;
};

struct SentDelete
{
    QString chat;
    quint64 sentAt = 0;
    quint64 targetSentAt = 0;
};

struct SentReaction
{
    QString chat;
    quint64 sentAt = 0;
    ReactionToSend reaction;
};

class FakeBackend : public Backend
{
public:
    void start() override { ++starts; }
    void stop() override { ++stops; }
    void send(const OutgoingMessage &message) override { sent << message; }
    void markRead(const QString &sender, quint64 sentAt) override
    {
        markedRead << qMakePair(sender, sentAt);
    }
    void acknowledge(const QString &sender, quint64 sentAt) override
    {
        acknowledged << qMakePair(sender, sentAt);
    }
    void setProfileName(const QString &displayName) override { profileNames << displayName; }
    void listGroups() override { ++groupLists; }
    void discover(const QStringList &numbers, const QMap<QString, QString> &) override
    {
        discovering.append(numbers);
    }
    void found(const QMap<QString, QString> &found) override
    {
        handedOver << found;
        startsWhenHandedOver << starts;
    }
    void forget(const QString &chat, quint64 sentAt) override { forgotten << qMakePair(chat, sentAt); }
    void sendFiles(const QString &chat, quint64 sentAt, const QList<SharedFile> &files,
                   const QString &caption) override
    {
        sharedChats << chat;
        sharedAt << sentAt;
        shared << files;
        captions << caption;
    }
    void acceptInvitation(const QString &group) override { accepted << group; }
    void declineInvitation(const QString &group) override { declined << group; }
    void listDevices() override { ++deviceLists; }
    void linkDevice(const QString &url) override { linking << url; }
    void unlinkDevice(uint id) override { unlinked << id; }
    void sendTyping(const QString &chat, bool started) override { typed << qMakePair(chat, started); }
    void sendReaction(const QString &chat, quint64 sentAt, const ReactionToSend &reaction) override
    {
        reactions << SentReaction{chat, sentAt, reaction};
    }
    void sendEdit(const QString &chat, quint64 sentAt, quint64 targetSentAt, const QString &text,
                  const std::optional<QuoteToSend> &quote) override
    {
        edits << SentEdit{chat, sentAt, targetSentAt, text, quote};
    }
    void sendDelete(const QString &chat, quint64 sentAt, quint64 targetSentAt) override
    {
        deletes << SentDelete{chat, sentAt, targetSentAt};
    }

    int starts = 0;
    int stops = 0;
    QList<OutgoingMessage> sent;
    QList<SentReaction> reactions;
    QList<SentEdit> edits;
    QList<SentDelete> deletes;
    QList<QPair<QString, quint64>> acknowledged;
    QList<QPair<QString, quint64>> markedRead;
    QList<QPair<QString, bool>> typed;
    QStringList profileNames;
    int groupLists = 0;
    QList<QStringList> discovering;
    QList<QMap<QString, QString>> handedOver;
    QList<int> startsWhenHandedOver;
    QList<QPair<QString, quint64>> forgotten;
    QStringList sharedChats;
    QList<quint64> sharedAt;
    QList<QList<SharedFile>> shared;
    QStringList captions;
    QStringList accepted;
    QStringList declined;
    int deviceLists = 0;
    QStringList linking;
    QList<uint> unlinked;
};

// Records the connection's StatusChanged D-Bus signals.
class StatusRecorder : public QObject
{
    Q_OBJECT

public:
    QList<QPair<uint, uint>> changes;

public Q_SLOTS:
    void statusChanged(uint status, uint reason) { changes.append({status, reason}); }
};

// Records the interfaces whose properties an object announced changed.
class PropertiesRecorder : public QObject
{
    Q_OBJECT

public:
    QStringList interfaces;

public Q_SLOTS:
    void propertiesChanged(const QString &interface, const QVariantMap &, const QStringList &)
    {
        interfaces.append(interface);
    }
};

// Records the connection's Requests.NewChannels D-Bus signals.
class ChannelRecorder : public QObject
{
    Q_OBJECT

public:
    Tp::ChannelDetailsList channels;

public Q_SLOTS:
    void newChannels(const QDBusMessage &message)
    {
        channels << qdbus_cast<Tp::ChannelDetailsList>(message.arguments().value(0));
    }
};

// Records a channel's Messages.MessageSent and MessageReceived D-Bus signals.
class MessageRecorder : public QObject
{
    Q_OBJECT

public:
    QStringList sentTokens;
    Tp::MessagePartListList sent;
    Tp::MessagePartListList received;

public Q_SLOTS:
    void messageSent(const QDBusMessage &message)
    {
        sent << qdbus_cast<Tp::MessagePartList>(message.arguments().value(0));
        sentTokens << message.arguments().value(2).toString();
    }
    void messageReceived(const QDBusMessage &message)
    {
        received << qdbus_cast<Tp::MessagePartList>(message.arguments().value(0));
    }
};

// Records the connection's AliasesChanged and ContactInfoChanged D-Bus signals.
class NameRecorder : public QObject
{
    Q_OBJECT

public:
    Tp::AliasPairList aliases;
    QList<QPair<uint, Tp::ContactInfoFieldList>> infos;

public Q_SLOTS:
    void aliasesChanged(const QDBusMessage &message)
    {
        aliases << qdbus_cast<Tp::AliasPairList>(message.arguments().value(0));
    }
    void contactInfoChanged(const QDBusMessage &message)
    {
        infos << qMakePair(message.arguments().value(0).toUInt(),
                           qdbus_cast<Tp::ContactInfoFieldList>(message.arguments().value(1)));
    }
};

// Records the connection's ContactList.ContactsChangedWithID D-Bus signals.
class ContactListRecorder : public QObject
{
    Q_OBJECT

public:
    QList<Tp::ContactSubscriptionMap> changes;
    QList<Tp::HandleIdentifierMap> identifiers;

public Q_SLOTS:
    void contactsChanged(const QDBusMessage &message)
    {
        changes << qdbus_cast<Tp::ContactSubscriptionMap>(message.arguments().value(0));
        identifiers << qdbus_cast<Tp::HandleIdentifierMap>(message.arguments().value(1));
    }
};

// Records the Groups interface's GroupsChanged D-Bus signals.
// Pictures announced with AvatarRetrieved(contact, token, picture, type).
class AvatarRecorder : public QObject
{
    Q_OBJECT

public:
    QList<QDBusMessage> retrieved;

public Q_SLOTS:
    void avatarRetrieved(const QDBusMessage &message) { retrieved << message; }
};

class GroupsRecorder : public QObject
{
    Q_OBJECT

public:
    QList<QVariantList> changes;

public Q_SLOTS:
    void groupsChanged(const QDBusMessage &message)
    {
        changes << qdbus_cast<QVariantList>(message.arguments().value(0));
    }
};

// Records the Devices interface's D-Bus signals.
class ChatStateRecorder : public QObject
{
    Q_OBJECT

public:
    QList<QPair<uint, uint>> states;

public Q_SLOTS:
    void onChatStateChanged(uint contact, uint state) { states << qMakePair(contact, state); }
};

class ReadRecorder : public QObject
{
    Q_OBJECT

public:
    QStringList tokens;

public Q_SLOTS:
    void onReadElsewhere(const QString &token) { tokens << token; }
};

class DevicesRecorder : public QObject
{
    Q_OBJECT

public:
    QList<QVariantList> changes;
    QList<bool> linked;

public Q_SLOTS:
    void devicesChanged(const QDBusMessage &message)
    {
        changes << qdbus_cast<QVariantList>(message.arguments().value(0));
    }
    void deviceLinked(bool ok) { linked << ok; }
};

const QString Alice = QStringLiteral("1d4a6a5e-0e2f-4c2b-9a51-6a0f7e1c2b3d");

IncomingMessage messageFrom(const QString &sender, quint64 sentAt, const QString &text)
{
    IncomingMessage message;
    message.sender = sender;
    message.sentAt = sentAt;
    message.text = text;
    return message;
}

const QString Bob = QStringLiteral("7f3c9b2a-5d1e-4f60-8b7a-2c9d0e4f1a6b");
const QString Group = QStringLiteral("0123456789abcdef").repeated(4);

IncomingMessage groupMessageFrom(const QString &sender, quint64 sentAt, const QString &text)
{
    IncomingMessage message = messageFrom(sender, sentAt, text);
    message.group = Group;
    return message;
}

} // namespace

class TestConnection : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        // The connection keeps disappearing messages' state in the data folder.
        QStandardPaths::setTestModeEnabled(true);
        QDir(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
             + QStringLiteral("/telepathy-signal"))
            .removeRecursively();
        Tp::registerTypes();
    }

    void init()
    {
        m_bus = std::make_unique<TestBus>();
        m_backend = nullptr;
        m_account.clear();
        m_book.clear();
        QFile::remove(discoveredPath(
            QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation), Account));
        m_protocol = Tp::SharedPtr<SignalProtocol>(new SignalProtocol(
            m_bus->connection(), QStringLiteral("signal"),
            [this](const QString &account, bool saveToGallery) {
                auto backend = std::make_unique<FakeBackend>();
                m_backend = backend.get();
                m_account = account;
                m_saveToGallery = saveToGallery;
                return std::unique_ptr<Backend>(std::move(backend));
            },
            [this] { return m_book; }));
        Tp::DBusError error;
        m_connection = m_protocol->createConnection({{QStringLiteral("account"), Account}}, &error);
        QVERIFY2(!m_connection.isNull(), qPrintable(error.message()));
        QVERIFY2(m_connection->registerObject(&error), qPrintable(error.message()));
    }

    void cleanup()
    {
        m_connection.reset();
        m_protocol.reset();
        m_bus.reset();
    }

    void connectStartsTheBackendForTheAccount()
    {
        QCOMPARE(callConnection(QStringLiteral("Connect")).type(), QDBusMessage::ReplyMessage);

        QCOMPARE(m_connection->status(), uint(Tp::ConnectionStatusConnecting));
        QVERIFY(m_backend);
        QCOMPARE(m_backend->starts, 1);
        QCOMPARE(m_account, Account);
    }

    // The account's name in Settings is our Signal profile name.
    void accountNameReachesTheBackend()
    {
        FakeMissionControl missionControl(m_bus->address());
        missionControl.add(QStringLiteral("/org/freedesktop/Telepathy/Account/signal/signal/signal_21"),
                           Account, QStringLiteral("Ada Lovelace"));
        Tp::DBusError error;

        const Tp::BaseConnectionPtr connection =
            m_protocol->createConnection({{QStringLiteral("account"), Account}}, &error);

        QVERIFY(!connection.isNull());
        QTRY_COMPARE(m_backend->profileNames, QStringList{QStringLiteral("Ada Lovelace")});
    }

    void noProfileNameLeavesTheProfileAlone()
    {
        QCOMPARE(m_backend->profileNames, QStringList());
    }

    void backendConnectedMakesTheAccountTheSelfContact()
    {
        callConnection(QStringLiteral("Connect"));

        Q_EMIT m_backend->connected();

        QCOMPARE(m_connection->status(), uint(Tp::ConnectionStatusConnected));
        QCOMPARE(m_connection->selfID(), Account);
        QVERIFY(m_connection->selfHandle() != 0);
    }

    void backendFailureDisconnectsWithReason_data()
    {
        QTest::addColumn<Backend::Failure>("failure");
        QTest::addColumn<uint>("reason");
        QTest::newRow("not registered")
            << Backend::Failure::NotRegistered << uint(Tp::ConnectionStatusReasonAuthenticationFailed);
        QTest::newRow("unreachable")
            << Backend::Failure::Unreachable << uint(Tp::ConnectionStatusReasonNetworkError);
    }

    void backendFailureDisconnectsWithReason()
    {
        QFETCH(Backend::Failure, failure);
        QFETCH(uint, reason);
        StatusRecorder recorder;
        QVERIFY(recordStatusChanges(&recorder));
        callConnection(QStringLiteral("Connect"));

        Q_EMIT m_backend->failed(failure);

        QTRY_COMPARE(recorder.changes.size(), 2);
        QCOMPARE(recorder.changes.last(), qMakePair(uint(Tp::ConnectionStatusDisconnected), reason));
    }

    // Mission Control follows a connection by its status, not its bus name:
    // one that goes away must say so, however it goes.
    void destroyedConnectionAnnouncesItIsDisconnected()
    {
        // By any sender: the connection releases its bus name right after the
        // signal, and QtDBus may then drop it for a match on that name.
        StatusRecorder recorder;
        QVERIFY(m_bus->connection().connect(QString(), m_connection->objectPath(),
                                            TP_QT_IFACE_CONNECTION, QStringLiteral("StatusChanged"),
                                            &recorder, SLOT(statusChanged(uint, uint))));
        connectAndGoOnline();
        QTRY_COMPARE(recorder.changes.size(), 2);

        m_connection.reset();

        QTRY_COMPARE(recorder.changes.size(), 3);
        QCOMPARE(recorder.changes.last(),
                 qMakePair(uint(Tp::ConnectionStatusDisconnected),
                           uint(Tp::ConnectionStatusReasonNetworkError)));
    }

    void disconnectStopsTheBackend()
    {
        StatusRecorder recorder;
        QVERIFY(recordStatusChanges(&recorder));
        callConnection(QStringLiteral("Connect"));
        Q_EMIT m_backend->connected();

        QCOMPARE(callConnection(QStringLiteral("Disconnect")).type(), QDBusMessage::ReplyMessage);

        QCOMPARE(m_backend->stops, 1);
        QTRY_COMPARE(recorder.changes.size(), 3);
        QCOMPARE(recorder.changes.last(),
                 qMakePair(uint(Tp::ConnectionStatusDisconnected),
                           uint(Tp::ConnectionStatusReasonRequested)));
    }

    void advertisesTheInterfacesMissionControlAndMessagesUse()
    {
        const QStringList interfaces =
            connectionProperty(QStringLiteral("Interfaces")).toStringList();

        QVERIFY(interfaces.contains(TP_QT_IFACE_CONNECTION_INTERFACE_REQUESTS));
        QVERIFY(interfaces.contains(TP_QT_IFACE_CONNECTION_INTERFACE_CONTACTS));
        QVERIFY(interfaces.contains(TP_QT_IFACE_CONNECTION_INTERFACE_SIMPLE_PRESENCE));
    }

    // contactsd names a peer's contact from their alias and vCard.
    void offersNamesAsContactAttributes()
    {
        const QStringList interfaces =
            property(TP_QT_IFACE_CONNECTION_INTERFACE_CONTACTS,
                     QStringLiteral("ContactAttributeInterfaces"))
                .toStringList();

        QVERIFY(interfaces.contains(TP_QT_IFACE_CONNECTION_INTERFACE_ALIASING));
        QVERIFY(interfaces.contains(TP_QT_IFACE_CONNECTION_INTERFACE_CONTACT_INFO));
        const QStringList connectionInterfaces =
            connectionProperty(QStringLiteral("Interfaces")).toStringList();
        QVERIFY(connectionInterfaces.contains(TP_QT_IFACE_CONNECTION_INTERFACE_ALIASING));
        QVERIFY(connectionInterfaces.contains(TP_QT_IFACE_CONNECTION_INTERFACE_CONTACT_INFO));
    }

    // commhistoryd tracks a peer's presence only through contact attributes,
    // and warns that a message might not arrive when it has none.
    void offersPresenceAsAContactAttribute()
    {
        const QStringList interfaces =
            property(TP_QT_IFACE_CONNECTION_INTERFACE_CONTACTS,
                     QStringLiteral("ContactAttributeInterfaces"))
                .toStringList();

        QVERIFY(interfaces.contains(TP_QT_IFACE_CONNECTION_INTERFACE_SIMPLE_PRESENCE));
    }

    void acceptsAvailableAsThePresence()
    {
        callConnection(QStringLiteral("Connect"));
        Q_EMIT m_backend->connected();

        const QDBusMessage reply =
            call(TP_QT_IFACE_CONNECTION_INTERFACE_SIMPLE_PRESENCE, QStringLiteral("SetPresence"),
                 {QStringLiteral("available"), QString()});

        QCOMPARE(reply.type(), QDBusMessage::ReplyMessage);
    }

    void selfIsAvailableOnceConnected()
    {
        callConnection(QStringLiteral("Connect"));
        Q_EMIT m_backend->connected();

        const QDBusMessage reply =
            call(TP_QT_IFACE_CONNECTION_INTERFACE_SIMPLE_PRESENCE, QStringLiteral("GetPresences"),
                 {QVariant::fromValue(Tp::UIntList{m_connection->selfHandle()})});

        const auto presences = qdbus_cast<Tp::SimpleContactPresences>(reply.arguments().value(0));
        QCOMPARE(presences.value(m_connection->selfHandle()).status, QStringLiteral("available"));
    }

    void resolvesTheSelfContact()
    {
        callConnection(QStringLiteral("Connect"));
        Q_EMIT m_backend->connected();
        const uint self = m_connection->selfHandle();

        const QDBusMessage reply =
            call(TP_QT_IFACE_CONNECTION_INTERFACE_CONTACTS, QStringLiteral("GetContactAttributes"),
                 {QVariant::fromValue(Tp::UIntList{self}), QStringList(), true});

        QCOMPARE(reply.type(), QDBusMessage::ReplyMessage);
        const auto attributes = qdbus_cast<Tp::ContactAttributesMap>(reply.arguments().value(0));
        QCOMPARE(attributes.value(self).value(TP_QT_IFACE_CONNECTION + QLatin1String("/contact-id")),
                 QVariant(Account));
    }

    // Mission Control retries after a network error with a new connection,
    // so a failed one must leave the bus.
    void failedConnectionLeavesTheBus()
    {
        auto manager = Tp::BaseConnectionManager::create(m_bus->connection(), QStringLiteral("signal"));
        QVERIFY(manager->addProtocol(m_protocol));
        QVERIFY(manager->registerObject());
        QDBusMessage request = QDBusMessage::createMethodCall(
            TP_QT_CONNECTION_MANAGER_BUS_NAME_BASE + QStringLiteral("signal"),
            TP_QT_CONNECTION_MANAGER_OBJECT_PATH_BASE + QStringLiteral("signal"),
            TP_QT_IFACE_CONNECTION_MANAGER, QStringLiteral("RequestConnection"));
        request << QStringLiteral("signal")
                << QVariantMap{{QStringLiteral("account"), Account}};
        const QDBusMessage reply = m_bus->connection().call(request);
        QCOMPARE(reply.type(), QDBusMessage::ReplyMessage);
        const QString busName = reply.arguments().value(0).toString();
        const QString path = reply.arguments().value(1).value<QDBusObjectPath>().path();
        m_bus->connection().call(QDBusMessage::createMethodCall(
            busName, path, TP_QT_IFACE_CONNECTION, QStringLiteral("Connect")));
        QTRY_VERIFY(m_backend);
        StatusRecorder recorder;
        QVERIFY(m_bus->connection().connect(QString(), path, TP_QT_IFACE_CONNECTION,
                                            QStringLiteral("StatusChanged"), &recorder,
                                            SLOT(statusChanged(uint, uint))));

        Q_EMIT m_backend->failed(Backend::Failure::Unreachable);

        QTRY_VERIFY(!m_bus->connection().interface()->isServiceRegistered(busName));
        // Mission Control learns of it only from the status, which must not be
        // lost as the connection leaves the bus.
        QTRY_COMPARE(recorder.changes.size(), 1);
        QCOMPARE(recorder.changes.last().first, uint(Tp::ConnectionStatusDisconnected));
    }

    void incomingMessageAnnouncesAChannelForTheSender()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));

        Q_EMIT m_backend->messageReceived(messageFrom(Alice, 1764250000123, QStringLiteral("hi")));

        QTRY_COMPARE(recorder.channels.size(), 1);
        const QVariantMap properties = recorder.channels.first().properties;
        QCOMPARE(properties.value(TP_QT_IFACE_CHANNEL + QLatin1String(".ChannelType")).toString(),
                 TP_QT_IFACE_CHANNEL_TYPE_TEXT);
        QCOMPARE(properties.value(TP_QT_IFACE_CHANNEL + QLatin1String(".TargetHandleType")).toUInt(),
                 uint(Tp::HandleTypeContact));
        QCOMPARE(properties.value(TP_QT_IFACE_CHANNEL + QLatin1String(".TargetID")).toString(), Alice);
        QCOMPARE(properties.value(TP_QT_IFACE_CHANNEL + QLatin1String(".Requested")).toBool(), false);
    }

    void incomingMessageIsPendingOnTheChannel()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));

        Q_EMIT m_backend->messageReceived(messageFrom(Alice, 1764250000123, QStringLiteral("hi")));

        QTRY_COMPARE(recorder.channels.size(), 1);
        const Tp::MessagePartListList pending = pendingMessages(recorder.channels.first());
        QCOMPARE(pending.size(), 1);
        QCOMPARE(pending.first().value(0).value(QStringLiteral("message-sender-id")).variant(),
                 QVariant(Alice));
        QCOMPARE(pending.first().value(1).value(QStringLiteral("content")).variant(),
                 QVariant(QStringLiteral("hi")));
    }

    void laterMessageFromTheSameSenderUsesTheSameChannel()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));

        Q_EMIT m_backend->messageReceived(messageFrom(Alice, 1764250000123, QStringLiteral("hi")));
        Q_EMIT m_backend->messageReceived(messageFrom(Alice, 1764250009000, QStringLiteral("again")));

        QTRY_COMPARE(recorder.channels.size(), 1);
        QCOMPARE(pendingMessages(recorder.channels.first()).size(), 2);
    }

    // commhistoryd does not de-duplicate; delivering twice logs two events.
    void sameMessageIsNotDeliveredTwice()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));

        Q_EMIT m_backend->messageReceived(messageFrom(Alice, 1764250000123, QStringLiteral("hi")));
        Q_EMIT m_backend->messageReceived(messageFrom(Alice, 1764250000123, QStringLiteral("hi")));

        QTRY_COMPARE(recorder.channels.size(), 1);
        QCOMPARE(pendingMessages(recorder.channels.first()).size(), 1);
    }

    // A peer typing shows in the chat Telepathy's way, as Haze does for Telegram.
    void aPeerTypingIsTheirChatState()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));
        Q_EMIT m_backend->messageReceived(messageFrom(Alice, 1764250000123, QStringLiteral("hi")));
        QTRY_COMPARE(recorder.channels.size(), 1);
        ChatStateRecorder states;
        QVERIFY(m_bus->connection().connect(
            m_connection->busName(), recorder.channels[0].channel.path(),
            TP_QT_IFACE_CHANNEL_INTERFACE_CHAT_STATE, QStringLiteral("ChatStateChanged"), &states,
            SLOT(onChatStateChanged(uint, uint))));

        Q_EMIT m_backend->typing(Alice, QString(), true);
        Q_EMIT m_backend->typing(Alice, QString(), false);

        QTRY_COMPARE(states.states,
                     (QList<QPair<uint, uint>>{{handleOf(Alice), uint(Tp::ChannelChatStateComposing)},
                                               {handleOf(Alice), uint(Tp::ChannelChatStateActive)}}));
    }

    // A client composing in a chat tells the peer we are typing, and stops.
    void ourTypingGoesToThePeer()
    {
        connectAndGoOnline();
        const QDBusObjectPath chat =
            ensureTextChannel(Alice).arguments().value(1).value<QDBusObjectPath>();

        QCOMPARE(setChatState(chat, Tp::ChannelChatStateComposing).errorName(), QString());
        QCOMPARE(setChatState(chat, Tp::ChannelChatStateActive).errorName(), QString());

        QCOMPARE(m_backend->typed,
                 (QList<QPair<QString, bool>>{{Alice, true}, {Alice, false}}));
    }

    void ourTypingInARoomGoesToTheGroup()
    {
        connectAndGoOnline();
        const QDBusObjectPath room = ensureRoom(Group).arguments().value(1).value<QDBusObjectPath>();

        setChatState(room, Tp::ChannelChatStateComposing);

        QCOMPARE(m_backend->typed, (QList<QPair<QString, bool>>{{Group, true}}));
    }

    // Typing is no message: it opens no conversation.
    void typingInAChatNotOpenOpensNone()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));

        Q_EMIT m_backend->typing(Alice, QString(), true);
        Q_EMIT m_backend->typing(Bob, Group, true);
        Q_EMIT m_backend->messageReceived(messageFrom(Bob, 1764250000123, QStringLiteral("hi")));

        QTRY_COMPARE(recorder.channels.size(), 1);
        QTest::qWait(100);
        QCOMPARE(recorder.channels.size(), 1);
        QCOMPARE(recorder.channels[0].properties.value(channelKey("TargetID")).toString(), Bob);
    }

    // Messages read on Signal Desktop: commhistoryd marks the chat read up to
    // the message with the token, as for telepathy-haze.
    void messageReadElsewhereIsAnnouncedByItsToken()
    {
        connectAndGoOnline();
        ReadRecorder recorder;
        QVERIFY(m_bus->connection().connect(
            m_connection->busName(), QStringLiteral("/io/github/sailfish_telepathy/Signal/358401234567"),
            QStringLiteral("io.github.sailfish_telepathy.Read"), QStringLiteral("ReadElsewhere"),
            &recorder, SLOT(onReadElsewhere(QString))));

        Q_EMIT m_backend->readElsewhere(Alice, 1764250000123);

        QTRY_COMPARE(recorder.tokens, QStringList{messageToken(Alice, 1764250000123)});
    }

    // Our message sent on Signal Desktop: in the peer's chat, from us, under
    // the token our own messages there have, so their receipts find it.
    void messageSentElsewhereIsOursInThePeersChat()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));

        Q_EMIT m_backend->sentElsewhere(messageFrom(Alice, 1764250000123, QStringLiteral("On my way")));

        QTRY_COMPARE(recorder.channels.size(), 1);
        QCOMPARE(recorder.channels.first().properties.value(channelKey("TargetID")).toString(), Alice);
        const Tp::MessagePartListList pending = pendingMessages(recorder.channels.first());
        QCOMPARE(pending.size(), 1);
        const Tp::MessagePart header = pending.first().value(0);
        QCOMPARE(header.value(QStringLiteral("message-sender")).variant().toUInt(), uint(Handles::Self));
        QCOMPARE(header.value(QStringLiteral("message-sender-id")).variant(),
                 QVariant(QStringLiteral("+358401234567")));
        QCOMPARE(header.value(QStringLiteral("message-token")).variant(),
                 QVariant(messageToken(Alice, 1764250000123)));
        QCOMPARE(pending.first().value(1).value(QStringLiteral("content")).variant(),
                 QVariant(QStringLiteral("On my way")));
    }

    void groupMessageSentElsewhereIsOursInTheRoom()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));

        Q_EMIT m_backend->sentElsewhere(groupMessageFrom(Bob, 1764250000123, QStringLiteral("See you all")));

        QTRY_COMPARE(recorder.channels.size(), 1);
        QCOMPARE(recorder.channels.first().properties.value(channelKey("TargetID")).toString(), Group);
        const Tp::MessagePart header = pendingMessages(recorder.channels.first()).value(0).value(0);
        QCOMPARE(header.value(QStringLiteral("message-sender")).variant().toUInt(), uint(Handles::Self));
        QCOMPARE(header.value(QStringLiteral("message-token")).variant(),
                 QVariant(messageToken(Group, 1764250000123)));
    }

    void messageSentElsewhereIsNotShownTwice()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));

        Q_EMIT m_backend->sentElsewhere(messageFrom(Alice, 1764250000123, QStringLiteral("On my way")));
        Q_EMIT m_backend->sentElsewhere(messageFrom(Alice, 1764250000123, QStringLiteral("On my way")));

        QTRY_COMPARE(recorder.channels.size(), 1);
        QCOMPARE(pendingMessages(recorder.channels.first()).size(), 1);
    }

    // Until expiry is implemented, a disappearing message must not land in
    // commhistory, where it would stay forever.
    void groupMessageAnnouncesARoomForTheGroup()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));

        Q_EMIT m_backend->messageReceived(groupMessageFrom(Alice, 1764250000123, QStringLiteral("hi all")));

        QTRY_COMPARE(recorder.channels.size(), 1);
        const QVariantMap properties = recorder.channels.first().properties;
        QCOMPARE(properties.value(channelKey("ChannelType")).toString(), TP_QT_IFACE_CHANNEL_TYPE_TEXT);
        QCOMPARE(properties.value(channelKey("TargetHandleType")).toUInt(), uint(Tp::HandleTypeRoom));
        QCOMPARE(properties.value(channelKey("TargetID")).toString(), Group);
        QCOMPARE(properties.value(channelKey("Requested")).toBool(), false);
    }

    // commhistory stores the member as the message's sender and the group as
    // the conversation.
    void groupMessageIsPendingFromItsSender()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));

        Q_EMIT m_backend->messageReceived(groupMessageFrom(Alice, 1764250000123, QStringLiteral("hi all")));

        QTRY_COMPARE(recorder.channels.size(), 1);
        const Tp::MessagePartListList pending = pendingMessages(recorder.channels.first());
        QCOMPARE(pending.size(), 1);
        QCOMPARE(pending.first().value(0).value(QStringLiteral("message-sender")).variant().toUInt(),
                 handleOf(Alice));
        QCOMPARE(pending.first().value(0).value(QStringLiteral("message-sender-id")).variant(),
                 QVariant(Alice));
        QCOMPARE(pending.first().value(1).value(QStringLiteral("content")).variant(),
                 QVariant(QStringLiteral("hi all")));
    }

    // A group message names its sender as their profile does, for views to
    // show beside it; a sender with no known name gets none (not their ID).
    void groupMessageNamesItsSender()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));

        Q_EMIT m_backend->peerNamed(Alice, PeerName{QStringLiteral("Ada"), QStringLiteral("Lovelace")});
        Q_EMIT m_backend->messageReceived(groupMessageFrom(Alice, 1764250000123, QStringLiteral("hi all")));
        Q_EMIT m_backend->messageReceived(groupMessageFrom(Bob, 1764250000456, QStringLiteral("hey")));

        QTRY_COMPARE(recorder.channels.size(), 1);
        QTRY_COMPARE(pendingMessages(recorder.channels.first()).size(), 2);
        const Tp::MessagePartListList pending = pendingMessages(recorder.channels.first());
        QCOMPARE(pending.at(0).value(0).value(QStringLiteral("sender-nickname")).variant(),
                 QVariant(QStringLiteral("Ada Lovelace")));
        QVERIFY(!pending.at(1).value(0).contains(QStringLiteral("sender-nickname")));
    }

    // commhistoryd reads Title only from a channel with both interfaces.
    void roomCarriesTheGroupTitle()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));
        Q_EMIT m_backend->groupTitled(Group, QStringLiteral("Book club"));

        Q_EMIT m_backend->messageReceived(groupMessageFrom(Alice, 1764250000123, QStringLiteral("hi all")));

        QTRY_COMPARE(recorder.channels.size(), 1);
        const QDBusObjectPath room = recorder.channels.first().channel;
        const QStringList interfaces =
            channelProperty(room, TP_QT_IFACE_CHANNEL, QStringLiteral("Interfaces")).toStringList();
        QVERIFY(interfaces.contains(TP_QT_IFACE_CHANNEL_INTERFACE_ROOM));
        QVERIFY(interfaces.contains(TP_QT_IFACE_CHANNEL_INTERFACE_ROOM_CONFIG));
        QCOMPARE(channelProperty(room, TP_QT_IFACE_CHANNEL_INTERFACE_ROOM, QStringLiteral("RoomName")),
                 QVariant(Group));
        QCOMPARE(channelProperty(room, TP_QT_IFACE_CHANNEL_INTERFACE_ROOM_CONFIG, QStringLiteral("Title")),
                 QVariant(QStringLiteral("Book club")));
    }

    // The groups listed at connect name their rooms: the first message there
    // may be ours from another device, which tells no title, and commhistoryd
    // would take the room's name, its ID, for one.
    void roomOfAListedGroupCarriesItsTitle()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));
        GroupEntry joined;
        joined.id = Group;
        joined.title = QStringLiteral("Book club");
        Q_EMIT m_backend->groupsListed({joined});

        Q_EMIT m_backend->messageReceived(groupMessageFrom(Alice, 1764250000123, QStringLiteral("hi all")));

        QTRY_COMPARE(recorder.channels.size(), 1);
        QCOMPARE(channelProperty(recorder.channels.first().channel,
                                 TP_QT_IFACE_CHANNEL_INTERFACE_ROOM_CONFIG, QStringLiteral("Title")),
                 QVariant(QStringLiteral("Book club")));
    }

    // A group's page lists who is in it: the room's members, us among them.
    void roomOfAListedGroupHasItsMembers()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));
        GroupEntry joined;
        joined.id = Group;
        joined.members = QStringList{Alice};
        Q_EMIT m_backend->groupsListed({joined});

        Q_EMIT m_backend->messageReceived(groupMessageFrom(Alice, 1764250000123, QStringLiteral("hi all")));

        QTRY_COMPARE(recorder.channels.size(), 1);
        QStringList members =
            qdbus_cast<Tp::HandleIdentifierMap>(channelProperty(recorder.channels.first().channel,
                                                                TP_QT_IFACE_CHANNEL_INTERFACE_GROUP,
                                                                QStringLiteral("MemberIdentifiers")))
                .values();
        members.sort();
        QStringList expected{Alice, Account};
        expected.sort();
        QCOMPARE(members, expected);
    }

    // A group's page marks its admins.
    void roomOfAListedGroupHasItsMembersRoles()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));
        GroupEntry joined;
        joined.id = Group;
        joined.members = QStringList{Alice};
        joined.roles = {{Alice, 1}};
        Q_EMIT m_backend->groupsListed({joined});

        Q_EMIT m_backend->messageReceived(groupMessageFrom(Alice, 1764250000123, QStringLiteral("hi all")));

        QTRY_COMPARE(recorder.channels.size(), 1);
        const QDBusObjectPath channel = recorder.channels.first().channel;
        const auto ids = qdbus_cast<Tp::HandleIdentifierMap>(
            channelProperty(channel, TP_QT_IFACE_CHANNEL_INTERFACE_GROUP, QStringLiteral("MemberIdentifiers")));
        const auto roles = qdbus_cast<Tp::HandleOwnerMap>(
            channelProperty(channel, QStringLiteral("org.freedesktop.Telepathy.Channel.Interface.MemberRoles1"),
                            QStringLiteral("Roles")));
        QCOMPARE(roles.size(), 1);
        QCOMPARE(ids.value(roles.firstKey()), Alice);
        QCOMPARE(roles.first(), 1u);
    }

    // A group's page shows the members' titles.
    void roomOfAListedGroupHasItsMembersTitles()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));
        GroupEntry joined;
        joined.id = Group;
        joined.members = QStringList{Alice};
        joined.titles = {{Alice, QStringLiteral(u"🦊 Fox")}};
        Q_EMIT m_backend->groupsListed({joined});

        Q_EMIT m_backend->messageReceived(groupMessageFrom(Alice, 1764250000123, QStringLiteral("hi all")));

        QTRY_COMPARE(recorder.channels.size(), 1);
        const QDBusObjectPath channel = recorder.channels.first().channel;
        const auto ids = qdbus_cast<Tp::HandleIdentifierMap>(
            channelProperty(channel, TP_QT_IFACE_CHANNEL_INTERFACE_GROUP, QStringLiteral("MemberIdentifiers")));
        const auto titles = qdbus_cast<Tp::HandleIdentifierMap>(
            channelProperty(channel, QStringLiteral("org.freedesktop.Telepathy.Channel.Interface.MemberRoles1"),
                            QStringLiteral("Titles")));
        QCOMPARE(titles.size(), 1);
        QCOMPARE(ids.value(titles.firstKey()), Alice);
        QCOMPARE(titles.first(), QStringLiteral(u"🦊 Fox"));
    }

    void roomAnnouncesItsMembersNewRoles()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));
        Q_EMIT m_backend->messageReceived(groupMessageFrom(Alice, 1764250000123, QStringLiteral("hi all")));
        QTRY_COMPARE(recorder.channels.size(), 1);
        PropertiesRecorder changes;
        QVERIFY(m_bus->connection().connect(
            QString(), recorder.channels.first().channel.path(),
            QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("PropertiesChanged"),
            &changes, SLOT(propertiesChanged(QString, QVariantMap, QStringList))));
        GroupEntry joined;
        joined.id = Group;
        joined.members = QStringList{Alice};
        joined.roles = {{Alice, 1}};

        Q_EMIT m_backend->groupsListed({joined});

        QTRY_VERIFY(changes.interfaces.contains(
            QStringLiteral("org.freedesktop.Telepathy.Channel.Interface.MemberRoles1")));
    }

    // A group's page shows what the group is about.
    void roomOfAListedGroupHasItsDescription()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));
        GroupEntry joined;
        joined.id = Group;
        joined.description = QStringLiteral("Weekly reads");
        Q_EMIT m_backend->groupsListed({joined});

        Q_EMIT m_backend->messageReceived(groupMessageFrom(Alice, 1764250000123, QStringLiteral("hi all")));

        QTRY_COMPARE(recorder.channels.size(), 1);
        QCOMPARE(channelProperty(recorder.channels.first().channel,
                                 TP_QT_IFACE_CHANNEL_INTERFACE_ROOM_CONFIG, QStringLiteral("Description")),
                 QVariant(QStringLiteral("Weekly reads")));
    }

    void roomHasItsGroupsPicture()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));
        Q_EMIT m_backend->messageReceived(groupMessageFrom(Alice, 1764250000123, QStringLiteral("hi all")));
        QTRY_COMPARE(recorder.channels.size(), 1);
        const QByteArray png("\x89PNG\r\n\x1a\n picture", 16);

        Q_EMIT m_backend->groupPictureReceived(Group, QStringLiteral("token"), png);

        const Tp::Avatar picture = qdbus_cast<Tp::Avatar>(
            channelProperty(recorder.channels.first().channel,
                            QStringLiteral("org.freedesktop.Telepathy.Channel.Interface.Picture1"),
                            QStringLiteral("Picture")));
        QCOMPARE(picture.avatarData, png);
        QCOMPARE(picture.MIMEType, QStringLiteral("image/png"));
    }

    void roomAnnouncesANewPicture()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));
        Q_EMIT m_backend->messageReceived(groupMessageFrom(Alice, 1764250000123, QStringLiteral("hi all")));
        QTRY_COMPARE(recorder.channels.size(), 1);
        PropertiesRecorder changes;
        QVERIFY(m_bus->connection().connect(
            QString(), recorder.channels.first().channel.path(),
            QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("PropertiesChanged"),
            &changes, SLOT(propertiesChanged(QString, QVariantMap, QStringList))));

        Q_EMIT m_backend->groupPictureReceived(Group, QStringLiteral("token"),
                                               QByteArray("\x89PNG\r\n\x1a\n picture", 16));

        QTRY_VERIFY(changes.interfaces.contains(
            QStringLiteral("org.freedesktop.Telepathy.Channel.Interface.Picture1")));
    }

    void roomOpenedLaterHasItsGroupsPicture()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));
        const QByteArray png("\x89PNG\r\n\x1a\n picture", 16);
        Q_EMIT m_backend->groupPictureReceived(Group, QStringLiteral("token"), png);

        Q_EMIT m_backend->messageReceived(groupMessageFrom(Alice, 1764250000123, QStringLiteral("hi all")));

        QTRY_COMPARE(recorder.channels.size(), 1);
        const Tp::Avatar picture = qdbus_cast<Tp::Avatar>(
            channelProperty(recorder.channels.first().channel,
                            QStringLiteral("org.freedesktop.Telepathy.Channel.Interface.Picture1"),
                            QStringLiteral("Picture")));
        QCOMPARE(picture.avatarData, png);
    }

    void roomMembersFollowTheGroup()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));
        Q_EMIT m_backend->messageReceived(groupMessageFrom(Alice, 1764250000123, QStringLiteral("hi all")));
        QTRY_COMPARE(recorder.channels.size(), 1);
        GroupEntry joined;
        joined.id = Group;
        joined.members = QStringList{Alice};

        Q_EMIT m_backend->groupsListed({joined});

        QStringList members =
            qdbus_cast<Tp::HandleIdentifierMap>(channelProperty(recorder.channels.first().channel,
                                                                TP_QT_IFACE_CHANNEL_INTERFACE_GROUP,
                                                                QStringLiteral("MemberIdentifiers")))
                .values();
        members.sort();
        QStringList expected{Alice, Account};
        expected.sort();
        QCOMPARE(members, expected);
    }

    void roomDescriptionFollowsTheGroup()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));
        Q_EMIT m_backend->messageReceived(groupMessageFrom(Alice, 1764250000123, QStringLiteral("hi all")));
        QTRY_COMPARE(recorder.channels.size(), 1);
        GroupEntry joined;
        joined.id = Group;
        joined.description = QStringLiteral("Weekly reads");

        Q_EMIT m_backend->groupsListed({joined});

        QCOMPARE(channelProperty(recorder.channels.first().channel,
                                 TP_QT_IFACE_CHANNEL_INTERFACE_ROOM_CONFIG, QStringLiteral("Description")),
                 QVariant(QStringLiteral("Weekly reads")));
    }

    void roomTitleFollowsTheGroup()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));
        Q_EMIT m_backend->messageReceived(groupMessageFrom(Alice, 1764250000123, QStringLiteral("hi all")));
        QTRY_COMPARE(recorder.channels.size(), 1);

        Q_EMIT m_backend->groupTitled(Group, QStringLiteral("Book club"));

        QCOMPARE(channelProperty(recorder.channels.first().channel,
                                 TP_QT_IFACE_CHANNEL_INTERFACE_ROOM_CONFIG, QStringLiteral("Title")),
                 QVariant(QStringLiteral("Book club")));
    }

    void roomsAreRequestedByGroupId()
    {
        connectAndGoOnline();

        const QDBusMessage handles =
            call(TP_QT_IFACE_CONNECTION, QStringLiteral("RequestHandles"),
                 {uint(Tp::HandleTypeRoom), QStringList{Group.toUpper()}});
        const uint room = qdbus_cast<Tp::UIntList>(handles.arguments().value(0)).value(0);
        const QDBusMessage ids = call(TP_QT_IFACE_CONNECTION, QStringLiteral("InspectHandles"),
                                      {uint(Tp::HandleTypeRoom), QVariant::fromValue(Tp::UIntList{room})});

        QCOMPARE(ids.arguments().value(0).toStringList(), QStringList{Group});
        QCOMPARE(call(TP_QT_IFACE_CONNECTION, QStringLiteral("RequestHandles"),
                      {uint(Tp::HandleTypeRoom), QStringList{Alice}})
                     .type(),
                 QDBusMessage::ErrorMessage);
    }

    // Messages opens a group with ensureTextChatroom(TargetID): it must get
    // the room that carries the group's messages.
    void ensureRoomReturnsTheRoomOfIncomingMessages()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));
        Q_EMIT m_backend->messageReceived(groupMessageFrom(Alice, 1764250000123, QStringLiteral("hi all")));
        QTRY_COMPARE(recorder.channels.size(), 1);

        const QDBusMessage reply = ensureRoom(Group.toUpper());

        QCOMPARE(reply.errorName(), QString());
        QCOMPARE(reply.arguments().value(1).value<QDBusObjectPath>(),
                 recorder.channels.first().channel);
    }

    void sendingInARoomGoesToTheGroup()
    {
        connectAndGoOnline();
        const QDBusObjectPath room = ensureRoom(Group).arguments().value(1).value<QDBusObjectPath>();

        const QDBusMessage reply = sendText(room, QStringLiteral("hi all"));

        QCOMPARE(reply.errorName(), QString());
        QCOMPARE(m_backend->sent.size(), 1);
        const OutgoingMessage sent = m_backend->sent.first();
        QCOMPARE(sent.group, Group);
        QCOMPARE(sent.text, QStringLiteral("hi all"));
        QCOMPARE(reply.arguments().value(0).toString(),
                 Group + QLatin1Char('/') + QString::number(sent.sentAt));
    }

    void failedGroupSendIsReportedInTheRoom()
    {
        connectAndGoOnline();
        const QDBusObjectPath room = ensureRoom(Group).arguments().value(1).value<QDBusObjectPath>();
        MessageRecorder recorder;
        QVERIFY(recordMessages(room, &recorder));
        const QString token = sendText(room, QStringLiteral("hi all")).arguments().value(0).toString();

        Q_EMIT m_backend->sendFailed(Group, m_backend->sent.first().sentAt,
                                     Backend::SendFailure::Permanent);

        QTRY_COMPARE(recorder.received.size(), 1);
        const Tp::MessagePart header = recorder.received.first().value(0);
        QCOMPARE(header.value(QStringLiteral("delivery-status")).variant().toUInt(),
                 uint(Tp::DeliveryStatusPermanentlyFailed));
        QCOMPARE(header.value(QStringLiteral("delivery-token")).variant().toString(), token);
    }

    // Every member's phone sends receipts for the same message: the first of
    // each kind marks it, and none opens a chat with the member.
    void membersReceiptsMarkTheGroupMessageOnce()
    {
        connectAndGoOnline();
        ChannelRecorder channels;
        QVERIFY(recordNewChannels(&channels));
        const QDBusObjectPath room = ensureRoom(Group).arguments().value(1).value<QDBusObjectPath>();
        MessageRecorder recorder;
        QVERIFY(recordMessages(room, &recorder));
        const QString token = sendText(room, QStringLiteral("hi all")).arguments().value(0).toString();
        const quint64 sentAt = m_backend->sent.first().sentAt;

        Q_EMIT m_backend->receiptReceived(Alice, sentAt, Backend::Receipt::Delivered);
        Q_EMIT m_backend->receiptReceived(Bob, sentAt, Backend::Receipt::Delivered);
        Q_EMIT m_backend->receiptReceived(Bob, sentAt, Backend::Receipt::Read);

        QTRY_COMPARE(recorder.received.size(), 2);
        QTest::qWait(50);
        QCOMPARE(recorder.received.size(), 2);
        QCOMPARE(recorder.received[0].value(0).value(QStringLiteral("delivery-status")).variant().toUInt(),
                 uint(Tp::DeliveryStatusDelivered));
        QCOMPARE(recorder.received[1].value(0).value(QStringLiteral("delivery-status")).variant().toUInt(),
                 uint(Tp::DeliveryStatusRead));
        QCOMPARE(recorder.received[1].value(0).value(QStringLiteral("delivery-token")).variant().toString(),
                 token);
        QCOMPARE(channels.channels.size(), 1);
    }

    // Our own message disappears from the send, as in Signal.
    void expiringSendIsScheduled()
    {
        connectAndGoOnline();

        Q_EMIT m_backend->sentExpiring(Alice, 1764250000125, 3600);

        const QString schedule = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
            + QStringLiteral("/telepathy-signal/") + Account + QStringLiteral("/expiry.json");
        QFile file(schedule);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY(file.readAll().contains(Alice.toLatin1() + "/1764250000125"));
    }

    void timerChangeIsToldInTheChat()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));
        TimerChange change;
        change.sender = Alice;
        change.sentAt = 1764250000126;
        change.timer = 604800;

        Q_EMIT m_backend->timerChanged(change);
        change.group = Group;
        change.sentAt = 1764250000127;
        change.timer = 0;
        Q_EMIT m_backend->timerChanged(change);

        QTRY_COMPARE(recorder.channels.size(), 2);
        const Tp::MessagePartListList chat = pendingMessages(recorder.channels[0]);
        QCOMPARE(chat.size(), 1);
        QCOMPARE(chat[0].value(0).value(QStringLiteral("silent")).variant(), QVariant(true));
        QCOMPARE(chat[0].value(1).value(QStringLiteral("content")).variant(),
                 QVariant(QStringLiteral("Disappearing messages set to 1 week")));
        QCOMPARE(recorder.channels[1].properties.value(channelKey("TargetHandleType")).toUInt(),
                 uint(Tp::HandleTypeRoom));
        QCOMPARE(pendingMessages(recorder.channels[1])[0].value(1).value(QStringLiteral("content")).variant(),
                 QVariant(QStringLiteral("Disappearing messages turned off")));
    }

    void disappearingGroupMessageIsShown()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));
        IncomingMessage disappearing =
            groupMessageFrom(Alice, 1764250000124, QStringLiteral("gone soon"));
        disappearing.expireTimer = 3600;

        Q_EMIT m_backend->messageReceived(disappearing);

        QTRY_COMPARE(recorder.channels.size(), 1);
        QCOMPARE(pendingMessages(recorder.channels.first()).size(), 1);
    }

    void groupAndOneToOneMessagesKeepToTheirOwnChannels()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));

        Q_EMIT m_backend->messageReceived(groupMessageFrom(Alice, 1764250000123, QStringLiteral("hi all")));
        Q_EMIT m_backend->messageReceived(messageFrom(Alice, 1764250009000, QStringLiteral("hi")));
        Q_EMIT m_backend->messageReceived(groupMessageFrom(Bob, 1764250009500, QStringLiteral("hello")));

        QTRY_COMPARE(recorder.channels.size(), 2);
        QCOMPARE(pendingMessages(recorder.channels[0]).size(), 2);
        QCOMPARE(pendingMessages(recorder.channels[1]).size(), 1);
    }

    // Shown, and its timer starts once it is read (milestone 6).
    void disappearingMessageIsShownAndAwaitsReading()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));
        IncomingMessage disappearing = messageFrom(Alice, 1764250000123, QStringLiteral("hi"));
        disappearing.expireTimer = 3600;

        Q_EMIT m_backend->messageReceived(disappearing);

        QTRY_COMPARE(recorder.channels.size(), 1);
        QCOMPARE(pendingMessages(recorder.channels.first()).size(), 1);
        const QString unread = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
            + QStringLiteral("/telepathy-signal/") + Account + QStringLiteral("/unread.json");
        QFile file(unread);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY(file.readAll().contains("1764250000123"));
    }

    // commhistoryd keeps each saved file with its message; one that is gone
    // is left out.
    void savedFilesGoWithTheirMessage()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));
        QTemporaryDir dir;
        const QString path = dir.path() + QStringLiteral("/view.jpg");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("jpeg");
        file.close();
        IncomingMessage message =
            messageFrom(Alice, 1764250000125, QStringLiteral("[image] saved in Pictures/Signal"));
        message.files = {SavedFile{path, QStringLiteral("image/jpeg")},
                         SavedFile{dir.path() + QStringLiteral("/gone.jpg"), QStringLiteral("image/jpeg")}};

        Q_EMIT m_backend->messageReceived(message);

        QTRY_COMPARE(recorder.channels.size(), 1);
        const Tp::MessagePartList parts = pendingMessages(recorder.channels.first()).value(0);
        QCOMPARE(parts.size(), 3);
        QCOMPARE(parts[2].value(QStringLiteral("identifier")).variant(), QVariant(QStringLiteral("view.jpg")));
        QCOMPARE(parts[2].value(QStringLiteral("content-type")).variant(),
                 QVariant(QStringLiteral("image/jpeg")));
        QCOMPARE(parts[2].value(QStringLiteral("content")).variant().toByteArray(), QByteArray("jpeg"));
    }

    // Not saved to the gallery, a file goes with its message and is then
    // gone: commhistoryd keeps its own copy.
    void filesKeptPrivatelyAreGoneOnceTheyGoWithTheirMessage()
    {
        m_connection.reset();
        Tp::DBusError error;
        m_connection = m_protocol->createConnection(
            {{QStringLiteral("account"), Account}, {QStringLiteral("save-to-gallery"), false}}, &error);
        QVERIFY(m_connection->registerObject(&error));
        QVERIFY(!m_saveToGallery);
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));
        QTemporaryDir dir;
        const QString path = dir.path() + QStringLiteral("/view.jpg");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("jpeg");
        file.close();
        IncomingMessage message = messageFrom(Alice, 1764250000126, QStringLiteral("[image]"));
        message.files = {SavedFile{path, QStringLiteral("image/jpeg")}};

        Q_EMIT m_backend->messageReceived(message);

        QTRY_COMPARE(recorder.channels.size(), 1);
        const Tp::MessagePartList parts = pendingMessages(recorder.channels.first()).value(0);
        QCOMPARE(parts.size(), 3);
        QCOMPARE(parts[2].value(QStringLiteral("content")).variant().toByteArray(), QByteArray("jpeg"));
        QVERIFY(!QFile::exists(path));
    }

    // commhistoryd acknowledges a message once it is in the history; only
    // then has it reached the user's phone.
    void storedMessageIsAcknowledgedToTheSender()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));
        Q_EMIT m_backend->messageReceived(messageFrom(Alice, 1764250000123, QStringLiteral("hi")));
        QTRY_COMPARE(recorder.channels.size(), 1);
        const QDBusObjectPath channel = recorder.channels.first().channel;
        const uint id = pendingMessages(channel)
                            .first()
                            .value(0)
                            .value(QStringLiteral("pending-message-id"))
                            .variant()
                            .toUInt();
        QVERIFY(m_backend->acknowledged.isEmpty());

        QCOMPARE(acknowledgePending(channel, {id}).errorName(), QString());

        QCOMPARE(m_backend->acknowledged,
                 (QList<QPair<QString, quint64>>{qMakePair(Alice, quint64(1764250000123))}));
    }

    void resolvesTheSenderOfAMessage()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));
        Q_EMIT m_backend->messageReceived(messageFrom(Alice, 1764250000123, QStringLiteral("hi")));
        QTRY_COMPARE(recorder.channels.size(), 1);
        const uint sender = recorder.channels.first()
                                .properties.value(TP_QT_IFACE_CHANNEL + QLatin1String(".TargetHandle"))
                                .toUInt();

        const QDBusMessage reply =
            call(TP_QT_IFACE_CONNECTION_INTERFACE_CONTACTS, QStringLiteral("GetContactAttributes"),
                 {QVariant::fromValue(Tp::UIntList{sender}), QStringList(), true});

        QCOMPARE(reply.type(), QDBusMessage::ReplyMessage);
        const auto attributes = qdbus_cast<Tp::ContactAttributesMap>(reply.arguments().value(0));
        QCOMPARE(attributes.value(sender).value(TP_QT_IFACE_CONNECTION + QLatin1String("/contact-id")),
                 QVariant(Alice));
    }

    // Signal has no presence: a peer is neither online nor offline.
    void peerPresenceIsUnknown()
    {
        connectAndGoOnline();
        const uint alice =
            qdbus_cast<Tp::UIntList>(call(TP_QT_IFACE_CONNECTION, QStringLiteral("RequestHandles"),
                                          {uint(Tp::HandleTypeContact), QStringList{Alice}})
                                         .arguments()
                                         .value(0))
                .value(0);

        const QDBusMessage reply =
            call(TP_QT_IFACE_CONNECTION_INTERFACE_CONTACTS, QStringLiteral("GetContactAttributes"),
                 {QVariant::fromValue(Tp::UIntList{alice}),
                  QStringList{TP_QT_IFACE_CONNECTION_INTERFACE_SIMPLE_PRESENCE}, true});

        const auto attributes = qdbus_cast<Tp::ContactAttributesMap>(reply.arguments().value(0));
        const auto presence = qdbus_cast<Tp::SimplePresence>(attributes.value(alice).value(
            TP_QT_IFACE_CONNECTION_INTERFACE_SIMPLE_PRESENCE + QLatin1String("/presence")));
        QCOMPARE(presence.status, QStringLiteral("unknown"));
    }

    // People shows a peer's Signal profile picture: Telepathy names it by its
    // token, and contactsd asks for the ones it does not have.
    void aPicturedPeerIsKnownByItsPictureToken()
    {
        connectAndGoOnline();
        Q_EMIT m_backend->avatarReceived(Alice, QStringLiteral("token"),
                                         QByteArray("\xff\xd8\xff\xe0 picture", 12));
        const uint alice = handleOf(Alice);

        const QVariantMap attributes =
            contactAttributes(alice, {TP_QT_IFACE_CONNECTION_INTERFACE_AVATARS});
        const QDBusMessage known =
            call(TP_QT_IFACE_CONNECTION_INTERFACE_AVATARS, QStringLiteral("GetKnownAvatarTokens"),
                 {QVariant::fromValue(Tp::UIntList{alice})});

        QCOMPARE(attributes.value(TP_QT_IFACE_CONNECTION_INTERFACE_AVATARS + QLatin1String("/token"))
                     .toString(),
                 QStringLiteral("token"));
        QCOMPARE(qdbus_cast<Tp::AvatarTokenMap>(known.arguments().value(0)).value(alice),
                 QStringLiteral("token"));
    }

    void aRequestedPictureIsRetrievedWithItsType()
    {
        connectAndGoOnline();
        const QByteArray jpeg("\xff\xd8\xff\xe0 picture", 12);
        Q_EMIT m_backend->avatarReceived(Alice, QStringLiteral("token"), jpeg);
        const uint alice = handleOf(Alice);
        AvatarRecorder recorder;
        QVERIFY(m_bus->connection().connect(m_connection->busName(), m_connection->objectPath(),
                                            TP_QT_IFACE_CONNECTION_INTERFACE_AVATARS,
                                            QStringLiteral("AvatarRetrieved"), &recorder,
                                            SLOT(avatarRetrieved(QDBusMessage))));

        QCOMPARE(call(TP_QT_IFACE_CONNECTION_INTERFACE_AVATARS, QStringLiteral("RequestAvatars"),
                      {QVariant::fromValue(Tp::UIntList{alice})})
                     .type(),
                 QDBusMessage::ReplyMessage);

        QTRY_COMPARE(recorder.retrieved.size(), 1);
        const QVariantList arguments = recorder.retrieved.first().arguments();
        QCOMPARE(arguments.value(0).toUInt(), alice);
        QCOMPARE(arguments.value(1).toString(), QStringLiteral("token"));
        QCOMPARE(arguments.value(2).toByteArray(), jpeg);
        QCOMPARE(arguments.value(3).toString(), QStringLiteral("image/jpeg"));
    }

    void namedPeerHasTheirNameAsAliasAndInfo()
    {
        connectAndGoOnline();
        Q_EMIT m_backend->peerNamed(Alice, PeerName{QStringLiteral("Ada"), QStringLiteral("Lovelace")});

        const uint alice = handleOf(Alice);
        const auto attributes = contactAttributes(
            alice, {TP_QT_IFACE_CONNECTION_INTERFACE_ALIASING,
                    TP_QT_IFACE_CONNECTION_INTERFACE_CONTACT_INFO});

        QCOMPARE(attributes.value(TP_QT_IFACE_CONNECTION_INTERFACE_ALIASING + QLatin1String("/alias")),
                 QVariant(QStringLiteral("Ada Lovelace")));
        const auto info = qdbus_cast<Tp::ContactInfoFieldList>(attributes.value(
            TP_QT_IFACE_CONNECTION_INTERFACE_CONTACT_INFO + QLatin1String("/info")));
        QCOMPARE(info.size(), 2);
        QCOMPARE(info[1].fieldValue, QStringList{QStringLiteral("Ada Lovelace")});
    }

    // Once the roster is listed, the address book's numbers are looked up.
    void theAddressBookIsLookedUpOnceTheRosterIsListed()
    {
        m_book = {BookEntry{QStringLiteral("Ada"), QStringLiteral("Lovelace"), QStringLiteral("07700 900123")}};
        connectAndGoOnline();
        QVERIFY(m_backend->discovering.isEmpty());

        Q_EMIT m_backend->peersListed({});

        QCOMPARE(m_backend->discovering,
                 QList<QStringList>{QStringList{QStringLiteral("07700 900123")}});
    }

    // Before connecting, so a message waiting there from someone who wrote
    // first can repeat the lookup.
    void connectingHandsOverWhatWasFoundBefore()
    {
        const QMap<QString, QString> found{{QStringLiteral("07700 900123"), Bob}};
        QFile cache(discoveredPath(
            QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation), Account));
        QVERIFY(cache.open(QIODevice::WriteOnly));
        cache.write(serializeDiscovered(
            Discovered{QDateTime::currentDateTimeUtc(), found}));
        cache.close();

        callConnection(QStringLiteral("Connect"));

        QCOMPARE(m_backend->handedOver, (QList<QMap<QString, QString>>{found}));
        QCOMPARE(m_backend->startsWhenHandedOver, QList<int>{0});
    }

    // With the address book's name and number, contactsd joins the peer to
    // the address book's person.
    void peopleFoundOnSignalJoinTheContactListWithTheirNameAndNumber()
    {
        m_book = {BookEntry{QStringLiteral("Ada"), QStringLiteral("Lovelace"), QStringLiteral("07700 900123")}};
        connectAndGoOnline();
        Q_EMIT m_backend->peersListed({});

        Q_EMIT m_backend->discovered({{QStringLiteral("07700 900123"), Bob}});

        const QDBusMessage reply =
            call(TP_QT_IFACE_CONNECTION_INTERFACE_CONTACT_LIST,
                 QStringLiteral("GetContactListAttributes"),
                 {QStringList{TP_QT_IFACE_CONNECTION_INTERFACE_CONTACT_INFO}, true});
        const auto list = qdbus_cast<Tp::ContactAttributesMap>(reply.arguments().value(0));
        QCOMPARE(list.keys(), QList<uint>{handleOf(Bob)});
        const auto info = qdbus_cast<Tp::ContactInfoFieldList>(list.value(handleOf(Bob)).value(
            TP_QT_IFACE_CONNECTION_INTERFACE_CONTACT_INFO + QLatin1String("/info")));
        QCOMPARE(info.size(), 3);
        QCOMPARE(info[1].fieldValue, QStringList{QStringLiteral("Ada Lovelace")});
        QCOMPARE(info[2].fieldName, QStringLiteral("tel"));
        QCOMPARE(info[2].fieldValue, QStringList{QStringLiteral("07700 900123")});
    }

    // Not their ACI, which contactsd would keep as a nickname.
    void peopleFoundWithoutAProfileNameAreAliasedByTheAddressBook()
    {
        m_book = {BookEntry{QStringLiteral("Ada"), QStringLiteral("Lovelace"),
                            QStringLiteral("07700 900123")}};
        connectAndGoOnline();
        Q_EMIT m_backend->peersListed({});

        Q_EMIT m_backend->discovered({{QStringLiteral("07700 900123"), Bob}});

        const auto attributes =
            contactAttributes(handleOf(Bob), {TP_QT_IFACE_CONNECTION_INTERFACE_ALIASING});
        QCOMPARE(attributes.value(TP_QT_IFACE_CONNECTION_INTERFACE_ALIASING + QLatin1String("/alias")),
                 QVariant(QStringLiteral("Ada Lovelace")));
    }

    // The address book's name stays: it is what joins the two.
    void aProfileNameDoesNotReplaceTheAddressBooksInfo()
    {
        m_book = {BookEntry{QStringLiteral("Ada"), QStringLiteral("Lovelace"), QStringLiteral("07700 900123")}};
        connectAndGoOnline();
        Q_EMIT m_backend->peersListed({});
        Q_EMIT m_backend->discovered({{QStringLiteral("07700 900123"), Bob}});

        Q_EMIT m_backend->peerNamed(Bob, PeerName{QStringLiteral("Countess"), QString()});

        const auto attributes = contactAttributes(
            handleOf(Bob), {TP_QT_IFACE_CONNECTION_INTERFACE_ALIASING,
                            TP_QT_IFACE_CONNECTION_INTERFACE_CONTACT_INFO});
        QCOMPARE(attributes.value(TP_QT_IFACE_CONNECTION_INTERFACE_ALIASING + QLatin1String("/alias")),
                 QVariant(QStringLiteral("Countess")));
        const auto info = qdbus_cast<Tp::ContactInfoFieldList>(attributes.value(
            TP_QT_IFACE_CONNECTION_INTERFACE_CONTACT_INFO + QLatin1String("/info")));
        QCOMPARE(info.size(), 3);
        QCOMPARE(info[1].fieldValue, QStringList{QStringLiteral("Ada Lovelace")});
    }

    // contactsd syncs only the contacts of a connection with a contact list.
    void offersAContactListThatWaitsForTheBackend()
    {
        QVERIFY(connectionProperty(QStringLiteral("Interfaces"))
                    .toStringList()
                    .contains(TP_QT_IFACE_CONNECTION_INTERFACE_CONTACT_LIST));
        QVERIFY(property(TP_QT_IFACE_CONNECTION_INTERFACE_CONTACTS,
                         QStringLiteral("ContactAttributeInterfaces"))
                    .toStringList()
                    .contains(TP_QT_IFACE_CONNECTION_INTERFACE_CONTACT_LIST));

        connectAndGoOnline();

        QCOMPARE(contactListProperty(QStringLiteral("ContactListState")).toUInt(),
                 uint(Tp::ContactListStateWaiting));
        QCOMPARE(contactListProperty(QStringLiteral("CanChangeContactList")).toBool(), false);
    }

    void listedPeersAreTheContactList()
    {
        connectAndGoOnline();
        Q_EMIT m_backend->peersListed({Alice});
        Q_EMIT m_backend->peerNamed(Alice, PeerName{QStringLiteral("Ada"), QString()});

        QCOMPARE(contactListProperty(QStringLiteral("ContactListState")).toUInt(),
                 uint(Tp::ContactListStateSuccess));
        const QDBusMessage reply =
            call(TP_QT_IFACE_CONNECTION_INTERFACE_CONTACT_LIST,
                 QStringLiteral("GetContactListAttributes"),
                 {QStringList{TP_QT_IFACE_CONNECTION_INTERFACE_ALIASING}, true});
        const auto list = qdbus_cast<Tp::ContactAttributesMap>(reply.arguments().value(0));
        QCOMPARE(list.size(), 1);
        const QVariantMap alice = list.value(handleOf(Alice));
        QCOMPARE(alice.value(TP_QT_IFACE_CONNECTION + QLatin1String("/contact-id")), QVariant(Alice));
        QCOMPARE(alice.value(TP_QT_IFACE_CONNECTION_INTERFACE_ALIASING + QLatin1String("/alias")),
                 QVariant(QStringLiteral("Ada")));
        // Mutual, as contactsd shows only contacts that are not pending requests.
        QCOMPARE(alice.value(TP_QT_IFACE_CONNECTION_INTERFACE_CONTACT_LIST + QLatin1String("/subscribe")),
                 QVariant(uint(Tp::SubscriptionStateYes)));
        QCOMPARE(alice.value(TP_QT_IFACE_CONNECTION_INTERFACE_CONTACT_LIST + QLatin1String("/publish")),
                 QVariant(uint(Tp::SubscriptionStateYes)));
    }

    void newPeerWhoWritesJoinsTheContactList()
    {
        connectAndGoOnline();
        Q_EMIT m_backend->peersListed({});
        ContactListRecorder recorder;
        QVERIFY(m_bus->connection().connect(
            m_connection->busName(), m_connection->objectPath(),
            TP_QT_IFACE_CONNECTION_INTERFACE_CONTACT_LIST, QStringLiteral("ContactsChangedWithID"),
            &recorder, SLOT(contactsChanged(QDBusMessage))));

        Q_EMIT m_backend->messageReceived(messageFrom(Alice, 1700000000001, QStringLiteral("hi")));
        Q_EMIT m_backend->messageReceived(messageFrom(Alice, 1700000000002, QStringLiteral("again")));

        QTRY_COMPARE(recorder.changes.size(), 1);
        const uint alice = handleOf(Alice);
        QCOMPARE(recorder.changes[0].keys(), QList<uint>{alice});
        QCOMPARE(recorder.changes[0].value(alice).subscribe, uint(Tp::SubscriptionStateYes));
        QCOMPARE(recorder.changes[0].value(alice).publish, uint(Tp::SubscriptionStateYes));
        QCOMPARE(recorder.identifiers[0].value(alice), Alice);
        QTest::qWait(50);
        QCOMPARE(recorder.changes.size(), 1);
    }

    // A linked device's contacts come from the main phone after connecting.
    void peersListedLaterJoinTheContactList()
    {
        connectAndGoOnline();
        Q_EMIT m_backend->peersListed({});
        ContactListRecorder recorder;
        QVERIFY(m_bus->connection().connect(
            m_connection->busName(), m_connection->objectPath(),
            TP_QT_IFACE_CONNECTION_INTERFACE_CONTACT_LIST, QStringLiteral("ContactsChangedWithID"),
            &recorder, SLOT(contactsChanged(QDBusMessage))));

        Q_EMIT m_backend->peersListed({Alice});
        Q_EMIT m_backend->peersListed({Alice});

        QTRY_COMPARE(recorder.changes.size(), 1);
        const uint alice = handleOf(Alice);
        QCOMPARE(recorder.changes[0].keys(), QList<uint>{alice});
        QCOMPARE(recorder.identifiers[0].value(alice), Alice);
        QTest::qWait(50);
        QCOMPARE(recorder.changes.size(), 1);
    }

    // What contactsd does: it opens the connection with these features once
    // connected, and imports the roster when the contact list succeeds.
    void contactsdSeesTheNamedRoster()
    {
        connectAndGoOnline();
        const Tp::ContactFactoryPtr contactFactory = Tp::ContactFactory::create(
            Tp::Features() << Tp::Contact::FeatureAlias << Tp::Contact::FeatureAvatarToken
                           << Tp::Contact::FeatureAvatarData << Tp::Contact::FeatureSimplePresence
                           << Tp::Contact::FeatureInfo << Tp::Contact::FeatureLocation
                           << Tp::Contact::FeatureCapabilities);
        const Tp::ConnectionPtr client = Tp::Connection::create(
            m_bus->connection(), m_connection->busName(), m_connection->objectPath(),
            Tp::ChannelFactory::create(m_bus->connection()), contactFactory);
        Tp::PendingReady *ready = client->becomeReady(
            Tp::Features() << Tp::Connection::FeatureCore << Tp::Connection::FeatureConnected
                           << Tp::Connection::FeatureRoster);
        // The roster is ready once the back end lists the peers.
        QTest::qWait(100);
        Q_EMIT m_backend->peersListed({Alice});
        QTRY_VERIFY(ready->isFinished());
        QVERIFY2(!ready->isError(), qPrintable(ready->errorMessage()));
        QVERIFY(client->actualFeatures().contains(Tp::Connection::FeatureRoster));

        Q_EMIT m_backend->peerNamed(Alice, PeerName{QStringLiteral("Ada"), QStringLiteral("Lovelace")});

        QTRY_COMPARE(int(client->contactManager()->state()), int(Tp::ContactListStateSuccess));
        QTRY_COMPARE(client->contactManager()->allKnownContacts().size(), 1);
        const Tp::ContactPtr alice = *client->contactManager()->allKnownContacts().cbegin();
        QCOMPARE(alice->id(), Alice);
        QTRY_COMPARE(alice->alias(), QStringLiteral("Ada Lovelace"));
        QTRY_COMPARE(alice->infoFields().allFields().size(), 2);
    }

    // Names come from Signal profiles: they cannot be set, only announced.
    void contactInfoIsPushedAndReadOnly()
    {
        const uint flags = property(TP_QT_IFACE_CONNECTION_INTERFACE_CONTACT_INFO,
                                    QStringLiteral("ContactInfoFlags"))
                               .toUInt();
        QCOMPARE(flags, uint(Tp::ContactInfoFlagPush));
        const auto fields = qdbus_cast<Tp::FieldSpecs>(
            property(TP_QT_IFACE_CONNECTION_INTERFACE_CONTACT_INFO,
                     QStringLiteral("SupportedFields")));
        QStringList names;
        for (const Tp::FieldSpec &field : fields)
            names << field.name;
        QCOMPARE(names, QStringList({QStringLiteral("n"), QStringLiteral("fn")}));
    }

    void unnamedPeerHasTheirIdAsAlias()
    {
        connectAndGoOnline();

        const uint alice = handleOf(Alice);

        QCOMPARE(contactAttributes(alice, {TP_QT_IFACE_CONNECTION_INTERFACE_ALIASING})
                     .value(TP_QT_IFACE_CONNECTION_INTERFACE_ALIASING + QLatin1String("/alias")),
                 QVariant(Alice));
    }

    void namingAPeerAnnouncesTheirAliasAndInfo()
    {
        connectAndGoOnline();
        NameRecorder recorder;
        QVERIFY(m_bus->connection().connect(
            m_connection->busName(), m_connection->objectPath(),
            TP_QT_IFACE_CONNECTION_INTERFACE_ALIASING, QStringLiteral("AliasesChanged"), &recorder,
            SLOT(aliasesChanged(QDBusMessage))));
        QVERIFY(m_bus->connection().connect(
            m_connection->busName(), m_connection->objectPath(),
            TP_QT_IFACE_CONNECTION_INTERFACE_CONTACT_INFO, QStringLiteral("ContactInfoChanged"),
            &recorder, SLOT(contactInfoChanged(QDBusMessage))));

        Q_EMIT m_backend->peerNamed(Alice, PeerName{QStringLiteral("Ada"), QString()});

        const uint alice = handleOf(Alice);
        QTRY_COMPARE(recorder.aliases.size(), 1);
        QCOMPARE(recorder.aliases[0].handle, alice);
        QCOMPARE(recorder.aliases[0].alias, QStringLiteral("Ada"));
        QTRY_COMPARE(recorder.infos.size(), 1);
        QCOMPARE(recorder.infos[0].first, alice);
        QCOMPARE(recorder.infos[0].second.size(), 2);
    }

    // The account page lists the groups and answers invitations here.
    void listingGroupsAsksTheBackend()
    {
        connectAndGoOnline();

        const QDBusMessage reply = callGroups(QStringLiteral("ListGroups"), {});

        QCOMPARE(reply.errorName(), QString());
        QCOMPARE(reply.arguments().value(0).toList(), QVariantList());
        QVERIFY(m_backend->groupLists > 0);
    }

    void reportedGroupsAreAnnouncedAndListed()
    {
        connectAndGoOnline();
        GroupsRecorder recorder;
        QVERIFY(m_bus->connection().connect(
            m_connection->busName(), QStringLiteral("/io/github/sailfish_telepathy/Signal/358401234567"),
            QStringLiteral("io.github.sailfish_telepathy.Signal.Groups"),
            QStringLiteral("GroupsChanged"), &recorder, SLOT(groupsChanged(QDBusMessage))));
        GroupEntry invitation;
        invitation.id = Group;
        invitation.title = QStringLiteral("Book club");
        invitation.membership = GroupEntry::Membership::Invited;

        Q_EMIT m_backend->groupsListed({invitation});

        QTRY_COMPARE(recorder.changes.size(), 1);
        const QVariantMap announced = qdbus_cast<QVariantMap>(recorder.changes[0].value(0));
        QCOMPARE(announced.value(QStringLiteral("id")).toString(), Group);
        QCOMPARE(announced.value(QStringLiteral("title")).toString(), QStringLiteral("Book club"));
        QCOMPARE(announced.value(QStringLiteral("membership")).toInt(), 1);
        const QVariantList listed =
            qdbus_cast<QVariantList>(callGroups(QStringLiteral("ListGroups"), {}).arguments().value(0));
        QCOMPARE(listed.size(), 1);
    }

    void invitationsAreAnsweredThroughTheBackend()
    {
        connectAndGoOnline();

        callGroups(QStringLiteral("Accept"), {Group.toUpper()});
        callGroups(QStringLiteral("Decline"), {Group});
        callGroups(QStringLiteral("Accept"), {Alice});

        QCOMPARE(m_backend->accepted, QStringList{Group});
        QCOMPARE(m_backend->declined, QStringList{Group});
    }

    // The account page lists the devices linked to the account, links one by
    // its QR code and unlinks one here.
    void listingDevicesAsksTheBackend()
    {
        connectAndGoOnline();

        const QDBusMessage reply = callDevices(QStringLiteral("ListDevices"), {});

        QCOMPARE(reply.errorName(), QString());
        QCOMPARE(reply.arguments().value(0).toList(), QVariantList());
        QVERIFY(m_backend->deviceLists > 0);
    }

    void reportedDevicesAreAnnouncedAndListed()
    {
        connectAndGoOnline();
        DevicesRecorder recorder;
        QVERIFY(connectDevices(QStringLiteral("DevicesChanged"), &recorder,
                               SLOT(devicesChanged(QDBusMessage))));
        DeviceEntry desktop;
        desktop.id = 2;
        desktop.name = QStringLiteral("Signal Desktop");
        desktop.created = 1700000050000;
        desktop.lastSeen = 1700000090000;

        Q_EMIT m_backend->devicesListed({desktop});

        QTRY_COMPARE(recorder.changes.size(), 1);
        const QVariantMap announced = qdbus_cast<QVariantMap>(recorder.changes[0].value(0));
        QCOMPARE(announced.value(QStringLiteral("id")).toUInt(), 2u);
        QCOMPARE(announced.value(QStringLiteral("name")).toString(), QStringLiteral("Signal Desktop"));
        QCOMPARE(announced.value(QStringLiteral("created")).toULongLong(), quint64(1700000050000));
        QCOMPARE(announced.value(QStringLiteral("lastSeen")).toULongLong(), quint64(1700000090000));
        const QVariantList listed = qdbus_cast<QVariantList>(
            callDevices(QStringLiteral("ListDevices"), {}).arguments().value(0));
        QCOMPARE(listed.size(), 1);
    }

    void devicesAreLinkedAndUnlinkedThroughTheBackend()
    {
        connectAndGoOnline();
        const QString url = QStringLiteral("sgnl://linkdevice?uuid=a&pub_key=b");

        callDevices(QStringLiteral("LinkDevice"), {url});
        callDevices(QStringLiteral("UnlinkDevice"), {uint(2)});

        QCOMPARE(m_backend->linking, QStringList{url});
        QCOMPARE(m_backend->unlinked, QList<uint>{2});
    }

    void howLinkingWentIsAnnounced()
    {
        connectAndGoOnline();
        DevicesRecorder recorder;
        QVERIFY(connectDevices(QStringLiteral("DeviceLinked"), &recorder, SLOT(deviceLinked(bool))));

        Q_EMIT m_backend->deviceLinked(false);

        QTRY_COMPARE(recorder.linked, QList<bool>{false});
    }

    // The share plugin hands each file over as a map holding its descriptor,
    // name and type, as Sailfish.Share's replaceFileResourcesWithFileDescriptors
    // makes them for MMS.
    void sharedFilesAreSentAndShownInTheChat()
    {
        connectAndGoOnline();
        QTemporaryDir dir;
        QFile file(dir.path() + QStringLiteral("/IMG_0001"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QByteArray::fromHex("89504e470d0a1a0a") + QByteArray("rest of a png"));
        file.close();
        QVERIFY(file.open(QIODevice::ReadOnly));
        ChannelRecorder channels;
        QVERIFY(recordNewChannels(&channels));
        MessageRecorder messages;
        QVERIFY(m_bus->connection().connect(m_connection->busName(), QString(),
                                            TP_QT_IFACE_CHANNEL_INTERFACE_MESSAGES,
                                            QStringLiteral("MessageSent"), &messages,
                                            SLOT(messageSent(QDBusMessage))));
        const QVariantMap configuration{
            {QStringLiteral("resources"),
             QVariantList{QVariantMap{
                 {QStringLiteral("fileDescriptor"),
                  QVariant::fromValue(QDBusUnixFileDescriptor(file.handle()))},
                 {QStringLiteral("name"), QStringLiteral("view.png")},
                 {QStringLiteral("size"), file.size()},
                 {QStringLiteral("type"), QStringLiteral("image/png")}}}}};

        const QDBusMessage reply = callShare({Alice, configuration, QStringLiteral("Katso")});

        QCOMPARE(reply.errorName(), QString());
        QCOMPARE(reply.arguments().value(0).toBool(), true);
        QCOMPARE(m_backend->sharedChats, QStringList{Alice});
        QCOMPARE(m_backend->captions, QStringList{QStringLiteral("Katso")});
        QCOMPARE(m_backend->shared[0].size(), 1);
        QCOMPARE(m_backend->shared[0][0].fileName, QStringLiteral("view.png"));
        QCOMPARE(m_backend->shared[0][0].contentType, QStringLiteral("image/png"));
        QVERIFY(m_backend->shared[0][0].contents.startsWith(QByteArray::fromHex("89504e47")));
        QTRY_COMPARE(messages.sent.size(), 1);
        QCOMPARE(messages.sent[0].value(1).value(QStringLiteral("content")).variant(),
                 QVariant(QStringLiteral("Katso\n[image] view.png")));
        QCOMPARE(messages.sentTokens[0],
                 Alice + QLatin1Char('/') + QString::number(m_backend->sharedAt[0]));
    }

    // Messages opens a group as one only when the history has its room: a
    // group we joined gets it before anyone writes there, from commhistoryd,
    // which makes conversations. Invitations wait.
    void joinedGroupsGetTheirConversation()
    {
        const QString ours = QStringLiteral("/org/freedesktop/Telepathy/Account/signal/signal/signal_21");
        FakeMissionControl missionControl(m_bus->address());
        missionControl.add(ours, Account, QStringLiteral("Ada Lovelace"));
        FakeHistoryService history(m_bus->address());
        m_connection.reset();
        Tp::DBusError error;
        m_connection = m_protocol->createConnection({{QStringLiteral("account"), Account}}, &error);
        QVERIFY(m_connection->registerObject(&error));
        QTRY_COMPARE(m_backend->profileNames.size(), 1);
        connectAndGoOnline();
        QTRY_VERIFY(m_backend->groupLists > 0);
        GroupEntry joined;
        joined.id = Group;
        joined.title = QStringLiteral("Book club");
        GroupEntry invitation;
        invitation.id = QStringLiteral("dd") + Group.mid(2);
        invitation.membership = GroupEntry::Membership::Invited;

        Q_EMIT m_backend->groupsListed({joined, invitation});

        QTRY_COMPARE(history.rooms.size(), 1);
        QCOMPARE(history.rooms.first(), (QStringList{ours, Group, QStringLiteral("Book club")}));
    }

    // commhistoryd may not watch a channel opened for a share yet, and would
    // miss its MessageSent: the share goes into the history first, and the
    // announcement names that event so that nothing is stored twice.
    void sharedFilesGoIntoTheHistory()
    {
        const QString ours = QStringLiteral("/org/freedesktop/Telepathy/Account/signal/signal/signal_21");
        FakeMissionControl missionControl(m_bus->address());
        missionControl.add(ours, Account, QStringLiteral("Ada Lovelace"));
        m_connection.reset();
        Tp::DBusError error;
        m_connection = m_protocol->createConnection({{QStringLiteral("account"), Account}}, &error);
        QVERIFY(m_connection->registerObject(&error));
        QTRY_COMPARE(m_backend->profileNames.size(), 1);
        connectAndGoOnline();
        CommHistory::GroupModel groups;
        CommHistory::Group conversation;
        conversation.setLocalUid(ours);
        conversation.setRecipients(CommHistory::RecipientList() << CommHistory::Recipient(ours, Alice));
        conversation.setChatType(CommHistory::Group::ChatTypeP2P);
        QVERIFY(groups.addGroup(conversation));
        MessageRecorder messages;
        QVERIFY(m_bus->connection().connect(m_connection->busName(), QString(),
                                            TP_QT_IFACE_CHANNEL_INTERFACE_MESSAGES,
                                            QStringLiteral("MessageSent"), &messages,
                                            SLOT(messageSent(QDBusMessage))));
        const QVariantMap configuration{
            {QStringLiteral("resources"),
             QVariantList{QVariantMap{{QStringLiteral("data"), QByteArray("hello")},
                                      {QStringLiteral("name"), QStringLiteral("note.txt")},
                                      {QStringLiteral("type"), QStringLiteral("text/plain")}}}}};

        QVERIFY(callShare({Alice, configuration, QString()}).arguments().value(0).toBool());

        QTRY_COMPARE(messages.sent.size(), 1);
        const QVariant eventId =
            messages.sent[0].value(0).value(QStringLiteral("x-commhistory-event-id")).variant();
        QVERIFY(eventId.isValid());
        CommHistory::EventModel events;
        CommHistory::Event event;
        QVERIFY(events.databaseIO().getEvent(eventId.toInt(), event));
        QCOMPARE(event.groupId(), conversation.id());
        QCOMPARE(event.messageToken(), messages.sentTokens[0]);
        QCOMPARE(event.freeText(), QStringLiteral("[file] note.txt"));
    }

    // A message from Alice in the history, as commhistoryd stores it; its ID.
    int storeFromAlice(quint64 sentAt, const QString &text)
    {
        const QString ours = QStringLiteral("/org/freedesktop/Telepathy/Account/signal/signal/signal_21");
        CommHistory::GroupModel groups;
        CommHistory::Group conversation;
        conversation.setLocalUid(ours);
        conversation.setRecipients(CommHistory::RecipientList() << CommHistory::Recipient(ours, Alice));
        conversation.setChatType(CommHistory::Group::ChatTypeP2P);
        if (!groups.addGroup(conversation))
            return -1;
        CommHistory::EventModel events;
        CommHistory::Event event;
        event.setType(CommHistory::Event::IMEvent);
        event.setDirection(CommHistory::Event::Inbound);
        event.setLocalUid(ours);
        event.setRecipients(CommHistory::Recipient(ours, Alice));
        event.setGroupId(conversation.id());
        event.setFreeText(text);
        event.setMessageToken(Alice + QLatin1Char('/') + QString::number(sentAt));
        event.setStartTime(QDateTime::currentDateTime());
        event.setEndTime(QDateTime::currentDateTime());
        return events.addEvent(event) ? event.id() : -1;
    }

    static CommHistory::Event storedEvent(int id)
    {
        CommHistory::EventModel events;
        CommHistory::Event event;
        events.databaseIO().getEvent(id, event);
        return event;
    }

    // An edit reaches commhistoryd as Telepathy gives one: a silent message
    // superseding the original, which it edits in place and marks edited.
    void anEditSupersedesTheMessageInItsChat()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));

        Q_EMIT m_backend->messageEdited(
            messageFrom(Alice, 1700000000301, QStringLiteral("See you at seven")));

        QTRY_COMPARE(recorder.channels.size(), 1);
        QCOMPARE(recorder.channels.first().properties.value(channelKey("TargetID")).toString(), Alice);
        const Tp::MessagePartListList pending = pendingMessages(recorder.channels.first());
        QCOMPARE(pending.size(), 1);
        QCOMPARE(pending[0].value(0).value(QStringLiteral("supersedes")).variant(),
                 QVariant(Alice + QStringLiteral("/1700000000301")));
        QCOMPARE(pending[0].value(0).value(QStringLiteral("silent")).variant(), QVariant(true));
        QCOMPARE(pending[0].value(1).value(QStringLiteral("content")).variant(),
                 QVariant(QStringLiteral("See you at seven")));
    }

    // A group message's edit goes to the group's conversation, under the
    // name the sender goes by.
    void aGroupEditGoesToTheGroupsRoom()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));

        Q_EMIT m_backend->peerNamed(Alice, PeerName{QStringLiteral("Ada"), QStringLiteral("Lovelace")});
        Q_EMIT m_backend->messageEdited(
            groupMessageFrom(Alice, 1700000000304, QStringLiteral("See you all at seven")));

        QTRY_COMPARE(recorder.channels.size(), 1);
        QCOMPARE(recorder.channels.first().properties.value(channelKey("TargetHandleType")).toUInt(),
                 uint(Tp::HandleTypeRoom));
        const Tp::MessagePartListList pending = pendingMessages(recorder.channels.first());
        QCOMPARE(pending.size(), 1);
        QCOMPARE(pending[0].value(0).value(QStringLiteral("sender-nickname")).variant(),
                 QVariant(QStringLiteral("Ada Lovelace")));
    }

    // An edit whose original is gone is stored in its place: a disappearing
    // one disappears again, its timer starting once it is read.
    void aDisappearingEditAwaitsReading()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));
        IncomingMessage edit = messageFrom(Alice, 1700000000305, QStringLiteral("gone soon"));
        edit.expireTimer = 3600;

        Q_EMIT m_backend->messageEdited(edit);

        QTRY_COMPARE(recorder.channels.size(), 1);
        const QString unread = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
            + QStringLiteral("/telepathy-signal/") + Account + QStringLiteral("/unread.json");
        QFile file(unread);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY(file.readAll().contains("1700000000305"));
    }

    // commhistoryd, which owns the history, removes a message deleted for
    // everyone: our account's, by the sender's token.
    void aDeleteForEveryoneAsksCommhistorydToRemoveTheMessage()
    {
        const QString ours = QStringLiteral("/org/freedesktop/Telepathy/Account/signal/signal/signal_21");
        FakeMissionControl missionControl(m_bus->address());
        missionControl.add(ours, Account, QStringLiteral("Ada Lovelace"));
        FakeHistoryService history(m_bus->address());
        m_connection.reset();
        Tp::DBusError error;
        m_connection = m_protocol->createConnection({{QStringLiteral("account"), Account}}, &error);
        QVERIFY(m_connection->registerObject(&error));
        QTRY_COMPARE(m_backend->profileNames.size(), 1);

        Q_EMIT m_backend->messageDeleted(Alice, 1700000000302);

        QTRY_COMPARE(history.deletes.size(), 1);
        QCOMPARE(history.deletes.first(), (QStringList{ours, Alice + QStringLiteral("/1700000000302")}));
    }

    // commhistoryd tells of a reaction in its own words: it comes silent,
    // as its header alone, with no text of ours.
    void aReactionComesAsItsHeaderAlone()
    {
        QVERIFY(storeFromAlice(1700000000401, QStringLiteral("See you at six")) > 0);
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));
        Reaction reaction;
        reaction.sender = Alice;
        reaction.sentAt = 1700000000402;
        reaction.emoji = QStringLiteral("👍");
        reaction.targetAuthor = Alice;
        reaction.targetSentAt = 1700000000401;

        Q_EMIT m_backend->reacted(reaction);

        QTRY_COMPARE(recorder.channels.size(), 1);
        const Tp::MessagePartListList chat = pendingMessages(recorder.channels[0]);
        QCOMPARE(chat.size(), 1);
        QCOMPARE(chat[0].size(), 1);
        QCOMPARE(chat[0].value(0).value(QStringLiteral("silent")).variant(), QVariant(true));
        QCOMPARE(chat[0].value(0).value(QStringLiteral("x-reaction")).variant(), QVariant(QStringLiteral("👍")));
    }

    // commhistoryd keeps a reaction on the message it names: ours to Alice
    // are in the history under her chat, not under our ID.
    void aReactionNamesTheMessageAsTheHistoryKeepsIt()
    {
        QVERIFY(storeFromAlice(1700000000405, QStringLiteral("On my way")) > 0);
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));
        Reaction reaction;
        reaction.sender = Alice;
        reaction.sentAt = 1700000000406;
        reaction.emoji = QStringLiteral("👍");
        reaction.targetAuthor = Bob;
        reaction.targetSentAt = 1700000000405;

        Q_EMIT m_backend->reacted(reaction);

        QTRY_COMPARE(recorder.channels.size(), 1);
        const Tp::MessagePart header = pendingMessages(recorder.channels[0]).value(0).value(0);
        QCOMPARE(header.value(QStringLiteral("x-reaction-to")).variant(),
                 QVariant(Alice + QStringLiteral("/1700000000405")));
        QCOMPARE(header.value(QStringLiteral("x-reaction")).variant(), QVariant(QStringLiteral("👍")));
    }

    // Our reaction made on Signal Desktop: from us, in the chat it was made
    // in, on the message it names; commhistoryd keeps it as ours.
    void aReactionMadeElsewhereIsOursInTheChat()
    {
        QVERIFY(storeFromAlice(1700000000407, QStringLiteral("Dinner?")) > 0);
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));
        Reaction reaction;
        reaction.sender = Alice;
        reaction.sentAt = 1700000000408;
        reaction.emoji = QStringLiteral("👍");
        reaction.targetAuthor = Alice;
        reaction.targetSentAt = 1700000000407;

        Q_EMIT m_backend->reactedElsewhere(reaction);
        Q_EMIT m_backend->reactedElsewhere(reaction);

        QTRY_COMPARE(recorder.channels.size(), 1);
        QCOMPARE(recorder.channels[0].properties.value(channelKey("TargetID")).toString(), Alice);
        const Tp::MessagePartListList chat = pendingMessages(recorder.channels[0]);
        QCOMPARE(chat.size(), 1);
        const Tp::MessagePart header = chat[0].value(0);
        QCOMPARE(header.value(QStringLiteral("message-sender")).variant().toUInt(), uint(Handles::Self));
        QCOMPARE(header.value(QStringLiteral("message-token")).variant(),
                 QVariant(messageToken(Alice, 1700000000408)));
        QCOMPARE(header.value(QStringLiteral("silent")).variant(), QVariant(true));
        QCOMPARE(header.value(QStringLiteral("x-reaction-to")).variant(),
                 QVariant(messageToken(Alice, 1700000000407)));
        QCOMPARE(header.value(QStringLiteral("x-reaction")).variant(), QVariant(QStringLiteral("👍")));
    }

    void aReactionMadeElsewhereInAGroupIsOursInTheRoom()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));
        Reaction reaction;
        reaction.sender = Bob;
        reaction.group = Group;
        reaction.sentAt = 1700000000410;
        reaction.emoji = QStringLiteral("❤️");
        reaction.targetAuthor = Alice;
        reaction.targetSentAt = 1700000000409;

        Q_EMIT m_backend->reactedElsewhere(reaction);

        QTRY_COMPARE(recorder.channels.size(), 1);
        QCOMPARE(recorder.channels[0].properties.value(channelKey("TargetID")).toString(), Group);
        const Tp::MessagePart header = pendingMessages(recorder.channels[0]).value(0).value(0);
        QCOMPARE(header.value(QStringLiteral("message-sender")).variant().toUInt(), uint(Handles::Self));
        QCOMPARE(header.value(QStringLiteral("x-reaction-to")).variant(),
                 QVariant(messageToken(Alice, 1700000000409)));
    }

    void filesSharedToAGroupGoToItsRoom()
    {
        connectAndGoOnline();
        ChannelRecorder channels;
        QVERIFY(recordNewChannels(&channels));
        const QVariantMap inline_{{QStringLiteral("name"), QStringLiteral("notes.txt")},
                                  {QStringLiteral("type"), QStringLiteral("text/plain")},
                                  {QStringLiteral("data"), QByteArray("hello")}};
        const QVariantMap configuration{{QStringLiteral("resources"), QVariantList{inline_}}};

        QVERIFY(callShare({Group, configuration, QString()}).arguments().value(0).toBool());

        QCOMPARE(m_backend->sharedChats, QStringList{Group});
        QTRY_COMPARE(channels.channels.size(), 1);
        QCOMPARE(channels.channels[0].properties.value(channelKey("TargetHandleType")).toUInt(),
                 uint(Tp::HandleTypeRoom));
    }

    void sharingNeedsAChatAndAFile()
    {
        connectAndGoOnline();
        const QVariantMap inline_{{QStringLiteral("name"), QStringLiteral("notes.txt")},
                                  {QStringLiteral("data"), QByteArray("hello")}};

        QCOMPARE(callShare({QStringLiteral("not a chat"),
                            QVariantMap{{QStringLiteral("resources"), QVariantList{inline_}}},
                            QString()})
                     .arguments()
                     .value(0)
                     .toBool(),
                 false);
        QCOMPARE(callShare({Alice, QVariantMap(), QString()}).arguments().value(0).toBool(), false);
        QVERIFY(m_backend->sharedChats.isEmpty());
    }

    void offersOneToOneTextChannels()
    {
        QDBusMessage get = QDBusMessage::createMethodCall(
            m_connection->busName(), m_connection->objectPath(),
            QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("Get"));
        get << TP_QT_IFACE_CONNECTION_INTERFACE_REQUESTS
            << QStringLiteral("RequestableChannelClasses");
        const QDBusMessage reply = m_bus->connection().call(get);
        const auto classes = qdbus_cast<Tp::RequestableChannelClassList>(
            reply.arguments().value(0).value<QDBusVariant>().variant().value<QDBusArgument>());

        QCOMPARE(classes.size(), 2);
        QCOMPARE(classes.first().fixedProperties.value(channelKey("ChannelType")).toString(),
                 TP_QT_IFACE_CHANNEL_TYPE_TEXT);
        QCOMPARE(classes.first().fixedProperties.value(channelKey("TargetHandleType")).toUInt(),
                 uint(Tp::HandleTypeContact));
        QVERIFY(classes.first().allowedProperties.contains(channelKey("TargetID")));
        QCOMPARE(classes.last().fixedProperties.value(channelKey("TargetHandleType")).toUInt(),
                 uint(Tp::HandleTypeRoom));
        QVERIFY(classes.last().allowedProperties.contains(channelKey("TargetID")));
    }

    void ensureChannelOpensAChatWithANewPeer()
    {
        connectAndGoOnline();

        const QDBusMessage reply = ensureTextChannel(Alice);

        QCOMPARE(reply.errorName(), QString());
        QCOMPARE(reply.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(reply.arguments().value(0).toBool(), true);
        const QVariantMap properties = qdbus_cast<QVariantMap>(reply.arguments().value(2));
        QCOMPARE(properties.value(channelKey("TargetID")).toString(), Alice);
        QCOMPARE(properties.value(channelKey("Requested")).toBool(), true);
        QCOMPARE(properties.value(channelKey("InitiatorID")).toString(), Account);
    }

    void ensureChannelReturnsTheChannelOfIncomingMessages()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));
        Q_EMIT m_backend->messageReceived(messageFrom(Alice, 1764250000123, QStringLiteral("hi")));
        QTRY_COMPARE(recorder.channels.size(), 1);

        const QDBusMessage reply = ensureTextChannel(Alice.toUpper());

        QCOMPARE(reply.errorName(), QString());
        QCOMPARE(reply.arguments().value(0).toBool(), false);
        QCOMPARE(reply.arguments().value(1).value<QDBusObjectPath>(),
                 recorder.channels.first().channel);
    }

    // Someone found in the address book has only a phone number identity.
    void sendingToAPeerFoundByNumberGoesToItsPhoneNumberIdentity()
    {
        const QString pni = QStringLiteral("PNI:1a2b3c4d-5e6f-4a7b-8c9d-0e1f2a3b4c5d");
        connectAndGoOnline();
        const QDBusMessage opened = ensureTextChannel(pni.toLower().toUpper());
        QCOMPARE(opened.errorName(), QString());
        const QVariantMap properties = qdbus_cast<QVariantMap>(opened.arguments().value(2));
        QCOMPARE(properties.value(channelKey("TargetID")).toString(), pni);

        sendText(opened.arguments().value(1).value<QDBusObjectPath>(), QStringLiteral("hello"));

        QCOMPARE(m_backend->sent.size(), 1);
        QCOMPARE(m_backend->sent.first().recipient, pni);
    }

    // A person found by number and then linked to their account is one chat:
    // asking for their phone number identity opens the chat it is kept under.
    void aRequestForALinkedIdOpensTheChatItIsKeptUnder()
    {
        const QString pni = QStringLiteral("PNI:1a2b3c4d-5e6f-4a7b-8c9d-0e1f2a3b4c5d");
        connectAndGoOnline();
        Q_EMIT m_backend->linked({{pni, Alice}});
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));
        Q_EMIT m_backend->messageReceived(messageFrom(Alice, 1764250000123, QStringLiteral("hi")));
        QTRY_COMPARE(recorder.channels.size(), 1);

        const QDBusMessage reply = ensureTextChannel(pni);

        QCOMPARE(reply.errorName(), QString());
        QCOMPARE(reply.arguments().value(0).toBool(), false);
        QCOMPARE(reply.arguments().value(1).value<QDBusObjectPath>(),
                 recorder.channels.first().channel);
    }

    void aLinkedIdNotYetChattedWithOpensTheKeptChat()
    {
        const QString pni = QStringLiteral("PNI:1a2b3c4d-5e6f-4a7b-8c9d-0e1f2a3b4c5d");
        connectAndGoOnline();
        Q_EMIT m_backend->linked({{pni, Alice}});

        const QDBusMessage reply = ensureTextChannel(pni);

        QCOMPARE(reply.errorName(), QString());
        const QVariantMap properties = qdbus_cast<QVariantMap>(reply.arguments().value(2));
        QCOMPARE(properties.value(channelKey("TargetID")).toString(), Alice);
    }

    // Messages kept under a linked ID take the chat's tokens: a reaction,
    // edit or delete names them so.
    void aLinkedIdsMessagesTakeTheChatsTokens()
    {
        const QString pni = QStringLiteral("PNI:1a2b3c4d-5e6f-4a7b-8c9d-0e1f2a3b4c5d");
        const int id = storeFromAlice(1700000000501, QStringLiteral("Hello"));
        QVERIFY(id > 0);
        FakeMissionControl missionControl(m_bus->address());
        missionControl.add(QStringLiteral("/org/freedesktop/Telepathy/Account/signal/signal/signal_21"),
                           Account, QStringLiteral("Ada Lovelace"));
        m_connection.reset();
        Tp::DBusError error;
        m_connection = m_protocol->createConnection({{QStringLiteral("account"), Account}}, &error);
        QVERIFY(m_connection->registerObject(&error));
        QTRY_COMPARE(m_backend->profileNames.size(), 1);
        connectAndGoOnline();

        Q_EMIT m_backend->linked({{Alice, pni}});

        QTRY_COMPARE(storedEvent(id).messageToken(), pni + QStringLiteral("/1700000000501"));
    }

    void ensureChannelRefusesWhatIsNotAnAci()
    {
        connectAndGoOnline();

        const QDBusMessage reply = ensureTextChannel(QStringLiteral("+358401234567"));

        QCOMPARE(reply.errorName(), TP_QT_ERROR_INVALID_HANDLE);
    }

    void sendMessageHandsTheTextToTheBackend()
    {
        connectAndGoOnline();
        const QDBusObjectPath channel =
            ensureTextChannel(Alice).arguments().value(1).value<QDBusObjectPath>();

        const QDBusMessage reply = sendText(channel, QStringLiteral("reply"));

        QCOMPARE(reply.errorName(), QString());
        QCOMPARE(m_backend->sent.size(), 1);
        const OutgoingMessage sent = m_backend->sent.first();
        QCOMPARE(sent.recipient, Alice);
        QCOMPARE(sent.text, QStringLiteral("reply"));
        QVERIFY(!sent.quote.has_value());
        QVERIFY(sent.sentAt > 0);
        QCOMPARE(reply.arguments().value(0).toString(),
                 Alice + QLatin1Char('/') + QString::number(sent.sentAt));
    }

    void aReplyGoesWithItsQuote()
    {
        connectAndGoOnline();
        const QDBusObjectPath channel =
            ensureTextChannel(Alice).arguments().value(1).value<QDBusObjectPath>();
        Tp::MessagePart header;
        header[QStringLiteral("x-reply-to")] = QDBusVariant(Alice + QStringLiteral("/1764250000123"));
        header[QStringLiteral("x-reply-to-text")] = QDBusVariant(QStringLiteral("Lunch?"));
        Tp::MessagePart body;
        body[QStringLiteral("content-type")] = QDBusVariant(QStringLiteral("text/plain"));
        body[QStringLiteral("content")] = QDBusVariant(QStringLiteral("Yes"));

        const QDBusMessage reply = sendParts(channel, {header, body});

        QCOMPARE(reply.errorName(), QString());
        QCOMPARE(m_backend->sent.size(), 1);
        const OutgoingMessage sent = m_backend->sent.first();
        QCOMPARE(sent.text, QStringLiteral("Yes"));
        QVERIFY(sent.quote.has_value());
        // Our own message: from our account.
        QCOMPARE(sent.quote->author, Account);
        QCOMPARE(sent.quote->sentAt, quint64(1764250000123));
        QCOMPARE(sent.quote->text, QStringLiteral("Lunch?"));
    }

    void anEditGoesToTheChat()
    {
        connectAndGoOnline();
        const QDBusObjectPath room = ensureRoom(Group).arguments().value(1).value<QDBusObjectPath>();
        Tp::MessagePart header;
        header[QStringLiteral("supersedes")] = QDBusVariant(Group + QStringLiteral("/1764250000123"));
        Tp::MessagePart body;
        body[QStringLiteral("content-type")] = QDBusVariant(QStringLiteral("text/plain"));
        body[QStringLiteral("content")] = QDBusVariant(QStringLiteral("hi again"));

        const QDBusMessage reply = sendParts(room, {header, body});

        QCOMPARE(reply.errorName(), QString());
        QCOMPARE(m_backend->sent.size(), 0);
        QCOMPARE(m_backend->edits.size(), 1);
        const SentEdit sent = m_backend->edits.first();
        QCOMPARE(sent.chat, Group);
        QCOMPARE(sent.targetSentAt, quint64(1764250000123));
        QCOMPARE(sent.text, QStringLiteral("hi again"));
        QVERIFY(!sent.quote.has_value());
        QCOMPARE(reply.arguments().value(0).toString(),
                 Group + QLatin1Char('/') + QString::number(sent.sentAt));
    }

    // Our message deleted for everyone: a header alone names it.
    void aDeleteGoesToTheChat()
    {
        connectAndGoOnline();
        const QDBusObjectPath room = ensureRoom(Group).arguments().value(1).value<QDBusObjectPath>();
        const quint64 target = quint64(QDateTime::currentMSecsSinceEpoch()) - 60000;
        Tp::MessagePart header;
        header[QStringLiteral("x-delete")] = QDBusVariant(Group + QLatin1Char('/') + QString::number(target));

        const QDBusMessage reply = sendParts(room, {header});

        QCOMPARE(reply.errorName(), QString());
        QCOMPARE(m_backend->sent.size(), 0);
        QCOMPARE(m_backend->deletes.size(), 1);
        const SentDelete sent = m_backend->deletes.first();
        QCOMPARE(sent.chat, Group);
        QCOMPARE(sent.targetSentAt, target);
        QCOMPARE(reply.arguments().value(0).toString(),
                 Group + QLatin1Char('/') + QString::number(sent.sentAt));
    }

    // Signal deletes only our message from the last day; refused at once,
    // the history keeps it.
    void aDeleteOfAMessageOlderThanADayIsRefused()
    {
        connectAndGoOnline();
        const QDBusObjectPath channel =
            ensureTextChannel(Alice).arguments().value(1).value<QDBusObjectPath>();
        const quint64 target = quint64(QDateTime::currentMSecsSinceEpoch()) - 24 * 3600 * 1000 - 60000;
        Tp::MessagePart header;
        header[QStringLiteral("x-delete")] = QDBusVariant(Alice + QLatin1Char('/') + QString::number(target));

        const QDBusMessage reply = sendParts(channel, {header});

        QVERIFY(!reply.errorName().isEmpty());
        QCOMPARE(m_backend->deletes.size(), 0);
    }

    // In a group, a message named by its sender is not ours.
    void aDeleteOfSomeoneElsesGroupMessageIsRefused()
    {
        connectAndGoOnline();
        const QDBusObjectPath room = ensureRoom(Group).arguments().value(1).value<QDBusObjectPath>();
        const quint64 target = quint64(QDateTime::currentMSecsSinceEpoch()) - 60000;
        Tp::MessagePart header;
        header[QStringLiteral("x-delete")] = QDBusVariant(Alice + QLatin1Char('/') + QString::number(target));

        const QDBusMessage reply = sendParts(room, {header});

        QVERIFY(!reply.errorName().isEmpty());
        QCOMPARE(m_backend->deletes.size(), 0);
    }

    // Signal keeps an edit a reply only when it quotes again.
    void anEditOfAReplyGoesWithItsQuote()
    {
        connectAndGoOnline();
        const QDBusObjectPath channel =
            ensureTextChannel(Alice).arguments().value(1).value<QDBusObjectPath>();
        Tp::MessagePart header;
        header[QStringLiteral("supersedes")] = QDBusVariant(Alice + QStringLiteral("/1764250000200"));
        header[QStringLiteral("x-reply-to")] = QDBusVariant(Alice + QStringLiteral("/1764250000123"));
        header[QStringLiteral("x-reply-to-sender")] = QDBusVariant(Alice);
        header[QStringLiteral("x-reply-to-text")] = QDBusVariant(QStringLiteral("Lunch?"));
        Tp::MessagePart body;
        body[QStringLiteral("content-type")] = QDBusVariant(QStringLiteral("text/plain"));
        body[QStringLiteral("content")] = QDBusVariant(QStringLiteral("Yes!"));

        const QDBusMessage reply = sendParts(channel, {header, body});

        QCOMPARE(reply.errorName(), QString());
        QCOMPARE(m_backend->edits.size(), 1);
        const SentEdit sent = m_backend->edits.first();
        QCOMPARE(sent.targetSentAt, quint64(1764250000200));
        QVERIFY(sent.quote.has_value());
        QCOMPARE(sent.quote->author, Alice);
        QCOMPARE(sent.quote->sentAt, quint64(1764250000123));
        QCOMPARE(sent.quote->text, QStringLiteral("Lunch?"));
    }

    void reactingInAChatGoesToThePeer()
    {
        connectAndGoOnline();
        const QDBusObjectPath channel =
            ensureTextChannel(Alice).arguments().value(1).value<QDBusObjectPath>();

        const QDBusMessage reply =
            sendReaction(channel, Alice + QStringLiteral("/1764250000123"), Alice);

        QCOMPARE(reply.errorName(), QString());
        QCOMPARE(m_backend->sent.size(), 0);
        QCOMPARE(m_backend->reactions.size(), 1);
        const SentReaction sent = m_backend->reactions.first();
        QCOMPARE(sent.chat, Alice);
        QCOMPARE(sent.reaction.emoji, QStringLiteral("👍"));
        QCOMPARE(sent.reaction.targetAuthor, Alice);
        QCOMPARE(sent.reaction.targetSentAt, quint64(1764250000123));
        QVERIFY(sent.sentAt > 0);
        QCOMPARE(reply.arguments().value(0).toString(),
                 Alice + QLatin1Char('/') + QString::number(sent.sentAt));
    }

    // Signal names the author of our own message by our account: the
    // backend knows it by our number.
    void reactingToOurOwnMessageNamesUs()
    {
        connectAndGoOnline();
        const QDBusObjectPath channel =
            ensureTextChannel(Alice).arguments().value(1).value<QDBusObjectPath>();

        sendReaction(channel, Alice + QStringLiteral("/1764250000123"), QString());

        QCOMPARE(m_backend->reactions.size(), 1);
        QCOMPARE(m_backend->reactions.first().reaction.targetAuthor, Account);
    }

    void reactingInARoomGoesToTheGroup()
    {
        connectAndGoOnline();
        const QDBusObjectPath room = ensureRoom(Group).arguments().value(1).value<QDBusObjectPath>();

        const QDBusMessage reply =
            sendReaction(room, Alice + QStringLiteral("/1764250000123"), Alice);

        QCOMPARE(reply.errorName(), QString());
        QCOMPARE(m_backend->reactions.size(), 1);
        QCOMPARE(m_backend->reactions.first().chat, Group);
        QCOMPARE(reply.arguments().value(0).toString(),
                 Group + QLatin1Char('/') + QString::number(m_backend->reactions.first().sentAt));
    }

    // commhistoryd stores anything but MessageSent as a second outbound event.
    void successfulSendEmitsOnlyMessageSent()
    {
        connectAndGoOnline();
        const QDBusObjectPath channel =
            ensureTextChannel(Alice).arguments().value(1).value<QDBusObjectPath>();
        MessageRecorder recorder;
        QVERIFY(recordMessages(channel, &recorder));

        const QString token = sendText(channel, QStringLiteral("reply")).arguments().value(0).toString();

        QTRY_COMPARE(recorder.sentTokens, QStringList{token});
        QTest::qWait(100);
        QCOMPARE(recorder.received.size(), 0);
        QCOMPARE(pendingMessages(channel).size(), 0);
    }

    void failedSendIsReportedTruthfully_data()
    {
        QTest::addColumn<Backend::SendFailure>("failure");
        QTest::addColumn<uint>("status");
        QTest::newRow("temporary")
            << Backend::SendFailure::Temporary << uint(Tp::DeliveryStatusTemporarilyFailed);
        QTest::newRow("permanent")
            << Backend::SendFailure::Permanent << uint(Tp::DeliveryStatusPermanentlyFailed);
    }

    void failedSendIsReportedTruthfully()
    {
        QFETCH(Backend::SendFailure, failure);
        QFETCH(uint, status);
        connectAndGoOnline();
        const QDBusObjectPath channel =
            ensureTextChannel(Alice).arguments().value(1).value<QDBusObjectPath>();
        MessageRecorder recorder;
        QVERIFY(recordMessages(channel, &recorder));
        const QString token = sendText(channel, QStringLiteral("reply")).arguments().value(0).toString();
        const OutgoingMessage sent = m_backend->sent.first();

        Q_EMIT m_backend->sendFailed(sent.recipient, sent.sentAt, failure);

        QTRY_COMPARE(recorder.received.size(), 1);
        const Tp::MessagePart header = recorder.received.first().value(0);
        QCOMPARE(header.value(QStringLiteral("message-type")).variant().toUInt(),
                 uint(Tp::ChannelTextMessageTypeDeliveryReport));
        QCOMPARE(header.value(QStringLiteral("delivery-status")).variant().toUInt(), status);
        QCOMPARE(header.value(QStringLiteral("delivery-token")).variant().toString(), token);
        QVERIFY(!header.contains(QStringLiteral("delivery-echo")));
    }

    void receiptIsReportedForTheSentMessage_data()
    {
        QTest::addColumn<Backend::Receipt>("receipt");
        QTest::addColumn<uint>("status");
        QTest::newRow("delivered") << Backend::Receipt::Delivered << uint(Tp::DeliveryStatusDelivered);
        QTest::newRow("read") << Backend::Receipt::Read << uint(Tp::DeliveryStatusRead);
    }

    void receiptIsReportedForTheSentMessage()
    {
        QFETCH(Backend::Receipt, receipt);
        QFETCH(uint, status);
        connectAndGoOnline();
        const QDBusObjectPath channel =
            ensureTextChannel(Alice).arguments().value(1).value<QDBusObjectPath>();
        MessageRecorder recorder;
        QVERIFY(recordMessages(channel, &recorder));
        const QString token = sendText(channel, QStringLiteral("reply")).arguments().value(0).toString();
        const OutgoingMessage sent = m_backend->sent.first();

        Q_EMIT m_backend->receiptReceived(sent.recipient, sent.sentAt, receipt);

        QTRY_COMPARE(recorder.received.size(), 1);
        const Tp::MessagePart header = recorder.received.first().value(0);
        QCOMPARE(header.value(QStringLiteral("message-type")).variant().toUInt(),
                 uint(Tp::ChannelTextMessageTypeDeliveryReport));
        QCOMPARE(header.value(QStringLiteral("delivery-status")).variant().toUInt(), status);
        QCOMPARE(header.value(QStringLiteral("delivery-token")).variant().toString(), token);
    }

private:
    bool recordMessages(const QDBusObjectPath &channel, MessageRecorder *recorder)
    {
        const QString service = m_connection->busName();
        return m_bus->connection().connect(service, channel.path(),
                                           TP_QT_IFACE_CHANNEL_INTERFACE_MESSAGES,
                                           QStringLiteral("MessageSent"), recorder,
                                           SLOT(messageSent(QDBusMessage)))
            && m_bus->connection().connect(service, channel.path(),
                                           TP_QT_IFACE_CHANNEL_INTERFACE_MESSAGES,
                                           QStringLiteral("MessageReceived"), recorder,
                                           SLOT(messageReceived(QDBusMessage)));
    }

    QDBusMessage setChatState(const QDBusObjectPath &channel, Tp::ChannelChatState state)
    {
        QDBusMessage set = QDBusMessage::createMethodCall(
            m_connection->busName(), channel.path(), TP_QT_IFACE_CHANNEL_INTERFACE_CHAT_STATE,
            QStringLiteral("SetChatState"));
        set << uint(state);
        return m_bus->connection().call(set);
    }

    QDBusMessage sendText(const QDBusObjectPath &channel, const QString &text)
    {
        Tp::MessagePart header;
        header[QStringLiteral("x-commhistory-event-id")] = QDBusVariant(42);
        Tp::MessagePart body;
        body[QStringLiteral("content-type")] = QDBusVariant(QStringLiteral("text/plain"));
        body[QStringLiteral("content")] = QDBusVariant(text);
        return sendParts(channel, {header, body});
    }

    QDBusMessage sendParts(const QDBusObjectPath &channel, const Tp::MessagePartList &parts)
    {
        QDBusMessage send = QDBusMessage::createMethodCall(
            m_connection->busName(), channel.path(), TP_QT_IFACE_CHANNEL_INTERFACE_MESSAGES,
            QStringLiteral("SendMessage"));
        send << QVariant::fromValue(parts) << 0u;
        return m_bus->connection().call(send);
    }

    // Our reaction, as Messages sends one, to the message with this token.
    QDBusMessage sendReaction(const QDBusObjectPath &channel, const QString &target,
                              const QString &targetSender)
    {
        Tp::MessagePart header;
        header[QStringLiteral("x-reaction-to")] = QDBusVariant(target);
        if (!targetSender.isEmpty())
            header[QStringLiteral("x-reaction-to-sender")] = QDBusVariant(targetSender);
        header[QStringLiteral("x-reaction")] = QDBusVariant(QStringLiteral("👍"));
        return sendParts(channel, {header});
    }

    QDBusMessage callGroups(const QString &method, const QVariantList &arguments)
    {
        QDBusMessage call = QDBusMessage::createMethodCall(
            m_connection->busName(), QStringLiteral("/io/github/sailfish_telepathy/Signal/358401234567"),
            QStringLiteral("io.github.sailfish_telepathy.Signal.Groups"), method);
        call.setArguments(arguments);
        return m_bus->connection().call(call);
    }

    QDBusMessage callDevices(const QString &method, const QVariantList &arguments)
    {
        QDBusMessage call = QDBusMessage::createMethodCall(
            m_connection->busName(), QStringLiteral("/io/github/sailfish_telepathy/Signal/358401234567"),
            QStringLiteral("io.github.sailfish_telepathy.Signal.Devices"), method);
        call.setArguments(arguments);
        return m_bus->connection().call(call);
    }

    bool connectDevices(const QString &signal, QObject *receiver, const char *slot)
    {
        return m_bus->connection().connect(
            m_connection->busName(), QStringLiteral("/io/github/sailfish_telepathy/Signal/358401234567"),
            QStringLiteral("io.github.sailfish_telepathy.Signal.Devices"), signal, receiver, slot);
    }

    QDBusMessage callShare(const QVariantList &arguments)
    {
        QDBusMessage call = QDBusMessage::createMethodCall(
            m_connection->busName(), QStringLiteral("/io/github/sailfish_telepathy/Signal/358401234567"),
            QStringLiteral("io.github.sailfish_telepathy.Signal.Share"), QStringLiteral("ShareFiles"));
        call.setArguments(arguments);
        return m_bus->connection().call(call);
    }

    QDBusMessage ensureRoom(const QString &targetID)
    {
        const QVariantMap request{
            {channelKey("ChannelType"), TP_QT_IFACE_CHANNEL_TYPE_TEXT},
            {channelKey("TargetHandleType"), uint(Tp::HandleTypeRoom)},
            {channelKey("TargetID"), targetID},
        };
        return call(TP_QT_IFACE_CONNECTION_INTERFACE_REQUESTS, QStringLiteral("EnsureChannel"),
                    {request});
    }

    QDBusMessage ensureTextChannel(const QString &targetID)
    {
        const QVariantMap request{
            {channelKey("ChannelType"), TP_QT_IFACE_CHANNEL_TYPE_TEXT},
            {channelKey("TargetHandleType"), uint(Tp::HandleTypeContact)},
            {channelKey("TargetID"), targetID},
        };
        return call(TP_QT_IFACE_CONNECTION_INTERFACE_REQUESTS, QStringLiteral("EnsureChannel"),
                    {request});
    }

    static QString channelKey(const char *property)
    {
        return TP_QT_IFACE_CHANNEL + QLatin1Char('.') + QLatin1String(property);
    }

    Tp::MessagePartListList pendingMessages(const Tp::ChannelDetails &channel)
    {
        return pendingMessages(channel.channel);
    }

    Tp::MessagePartListList pendingMessages(const QDBusObjectPath &channel)
    {
        QDBusMessage call = QDBusMessage::createMethodCall(
            m_connection->busName(), channel.path(),
            QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("Get"));
        call << TP_QT_IFACE_CHANNEL_INTERFACE_MESSAGES << QStringLiteral("PendingMessages");
        const QDBusMessage reply = m_bus->connection().call(call);
        return qdbus_cast<Tp::MessagePartListList>(
            reply.arguments().value(0).value<QDBusVariant>().variant().value<QDBusArgument>());
    }

    QDBusMessage acknowledgePending(const QDBusObjectPath &channel, const Tp::UIntList &ids)
    {
        QDBusMessage call = QDBusMessage::createMethodCall(
            m_connection->busName(), channel.path(), TP_QT_IFACE_CHANNEL_TYPE_TEXT,
            QStringLiteral("AcknowledgePendingMessages"));
        call << QVariant::fromValue(ids);
        return m_bus->connection().call(call);
    }

    uint handleOf(const QString &id)
    {
        return qdbus_cast<Tp::UIntList>(call(TP_QT_IFACE_CONNECTION, QStringLiteral("RequestHandles"),
                                             {uint(Tp::HandleTypeContact), QStringList{id}})
                                            .arguments()
                                            .value(0))
            .value(0);
    }

    QVariantMap contactAttributes(uint handle, const QStringList &interfaces)
    {
        const QDBusMessage reply =
            call(TP_QT_IFACE_CONNECTION_INTERFACE_CONTACTS, QStringLiteral("GetContactAttributes"),
                 {QVariant::fromValue(Tp::UIntList{handle}), interfaces, true});
        return qdbus_cast<Tp::ContactAttributesMap>(reply.arguments().value(0)).value(handle);
    }

    void connectAndGoOnline()
    {
        callConnection(QStringLiteral("Connect"));
        Q_EMIT m_backend->connected();
    }

    bool recordNewChannels(ChannelRecorder *recorder)
    {
        return m_bus->connection().connect(m_connection->busName(), m_connection->objectPath(),
                                           TP_QT_IFACE_CONNECTION_INTERFACE_REQUESTS,
                                           QStringLiteral("NewChannels"), recorder,
                                           SLOT(newChannels(QDBusMessage)));
    }

    bool recordStatusChanges(StatusRecorder *recorder)
    {
        return m_bus->connection().connect(m_connection->busName(), m_connection->objectPath(),
                                           TP_QT_IFACE_CONNECTION, QStringLiteral("StatusChanged"),
                                           recorder, SLOT(statusChanged(uint, uint)));
    }

    QDBusMessage call(const QString &interface, const QString &method,
                      const QVariantList &arguments)
    {
        QDBusMessage call = QDBusMessage::createMethodCall(
            m_connection->busName(), m_connection->objectPath(), interface, method);
        call.setArguments(arguments);
        return m_bus->connection().call(call);
    }

    QVariant channelProperty(const QDBusObjectPath &channel, const QString &interface,
                             const QString &name)
    {
        QDBusMessage call = QDBusMessage::createMethodCall(
            m_connection->busName(), channel.path(),
            QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("Get"));
        call << interface << name;
        const QDBusMessage reply = m_bus->connection().call(call);
        return reply.arguments().value(0).value<QDBusVariant>().variant();
    }

    QVariant contactListProperty(const QString &name)
    {
        return property(TP_QT_IFACE_CONNECTION_INTERFACE_CONTACT_LIST, name);
    }

    QVariant connectionProperty(const QString &name)
    {
        return property(TP_QT_IFACE_CONNECTION, name);
    }

    QVariant property(const QString &interface, const QString &name)
    {
        QDBusMessage call = QDBusMessage::createMethodCall(
            m_connection->busName(), m_connection->objectPath(),
            QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("Get"));
        call << interface << name;
        const QDBusMessage reply = m_bus->connection().call(call);
        return reply.arguments().value(0).value<QDBusVariant>().variant();
    }

    QDBusMessage callConnection(const QString &method)
    {
        QDBusMessage call = QDBusMessage::createMethodCall(
            m_connection->busName(), m_connection->objectPath(), TP_QT_IFACE_CONNECTION, method);
        return m_bus->connection().call(call);
    }

    std::unique_ptr<TestBus> m_bus;
    Tp::SharedPtr<SignalProtocol> m_protocol;
    Tp::BaseConnectionPtr m_connection;
    FakeBackend *m_backend = nullptr;
    QString m_account;
    bool m_saveToGallery = true;
    QList<BookEntry> m_book;
};

QTEST_GUILESS_MAIN(TestConnection)
#include "tst_connection.moc"
