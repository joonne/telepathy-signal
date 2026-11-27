#include <QtTest>

#include <TelepathyQt/BaseConnection>
#include <TelepathyQt/BaseConnectionManager>
#include <TelepathyQt/Constants>
#include <TelepathyQt/Types>

#include <memory>

#include "backend.h"
#include "protocol.h"
#include "testbus.h"

namespace {

const QString Account = QStringLiteral("+358401234567");

class FakeBackend : public Backend
{
public:
    void start() override { ++starts; }
    void stop() override { ++stops; }

    int starts = 0;
    int stops = 0;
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

const QString Alice = QStringLiteral("1d4a6a5e-0e2f-4c2b-9a51-6a0f7e1c2b3d");

IncomingMessage messageFrom(const QString &sender, quint64 sentAt, const QString &text)
{
    IncomingMessage message;
    message.sender = sender;
    message.sentAt = sentAt;
    message.text = text;
    return message;
}

} // namespace

class TestConnection : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        Tp::registerTypes();
    }

    void init()
    {
        m_bus = std::make_unique<TestBus>();
        m_backend = nullptr;
        m_account.clear();
        m_protocol = Tp::SharedPtr<SignalProtocol>(new SignalProtocol(
            m_bus->connection(), QStringLiteral("signal"), [this](const QString &account) {
                auto backend = std::make_unique<FakeBackend>();
                m_backend = backend.get();
                m_account = account;
                return std::unique_ptr<Backend>(std::move(backend));
            }));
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

        Q_EMIT m_backend->failed(Backend::Failure::Unreachable);

        QTRY_VERIFY(!m_bus->connection().interface()->isServiceRegistered(busName));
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

    // Until expiry is implemented, a disappearing message must not land in
    // commhistory, where it would stay forever.
    void disappearingMessageIsHeldBack()
    {
        connectAndGoOnline();
        ChannelRecorder recorder;
        QVERIFY(recordNewChannels(&recorder));
        IncomingMessage disappearing = messageFrom(Alice, 1764250000123, QStringLiteral("hi"));
        disappearing.expireTimer = 3600;

        Q_EMIT m_backend->messageReceived(disappearing);
        Q_EMIT m_backend->messageReceived(messageFrom(Alice, 1764250009000, QStringLiteral("later")));

        QTRY_COMPARE(recorder.channels.size(), 1);
        const Tp::MessagePartListList pending = pendingMessages(recorder.channels.first());
        QCOMPARE(pending.size(), 1);
        QCOMPARE(pending.first().value(1).value(QStringLiteral("content")).variant(),
                 QVariant(QStringLiteral("later")));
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

private:
    Tp::MessagePartListList pendingMessages(const Tp::ChannelDetails &channel)
    {
        QDBusMessage call = QDBusMessage::createMethodCall(
            m_connection->busName(), channel.channel.path(),
            QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("Get"));
        call << TP_QT_IFACE_CHANNEL_INTERFACE_MESSAGES << QStringLiteral("PendingMessages");
        const QDBusMessage reply = m_bus->connection().call(call);
        return qdbus_cast<Tp::MessagePartListList>(
            reply.arguments().value(0).value<QDBusVariant>().variant().value<QDBusArgument>());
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

    QVariant connectionProperty(const QString &name)
    {
        QDBusMessage call = QDBusMessage::createMethodCall(
            m_connection->busName(), m_connection->objectPath(),
            QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("Get"));
        call << TP_QT_IFACE_CONNECTION << name;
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
};

QTEST_GUILESS_MAIN(TestConnection)
#include "tst_connection.moc"
