#include <QtTest>

#include <thread>

#include "fake/fakesignalbackend.h"
#include "presagebackend.h"

class TestPresageBackend : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void opensTheAccount()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));

        QCOMPARE(fake::current()->account, std::string("+358401234567"));
        QVERIFY(fake::current()->saveToGallery);
    }

    void keepsMediaPrivatelyWhenTold()
    {
        PresageBackend backend(QStringLiteral("+358401234567"), false);

        QVERIFY(!fake::current()->saveToGallery);
    }

    void startsTheSignalBackend()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));

        backend.start();

        QCOMPARE(fake::current()->starts, 1);
    }

    void stopsTheSignalBackend()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));

        backend.stop();

        QCOMPARE(fake::current()->stops, 1);
    }

    void sendsThroughTheSignalBackend()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        OutgoingMessage message;
        message.recipient = QStringLiteral("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a");
        message.sentAt = 1700000000123;
        message.text = QStringLiteral("Hyvää päivää");

        backend.send(message);

        QCOMPARE(fake::current()->sent.size(), size_t(1));
        const FakeSent &sent = fake::current()->sent.front();
        QCOMPARE(sent.recipient, std::string("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a"));
        QCOMPARE(sent.sentAt, uint64_t(1700000000123));
        QCOMPARE(QString::fromStdString(sent.text), QStringLiteral("Hyvää päivää"));
    }

    void marksReadThroughTheSignalBackend()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));

        backend.markRead(QStringLiteral("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a"), 1700000000123);

        QCOMPARE(fake::current()->markedRead.size(), size_t(1));
        QCOMPARE(fake::current()->markedRead.front().second, uint64_t(1700000000123));
        QVERIFY(fake::current()->acknowledged.empty());
    }

    void acknowledgesThroughTheSignalBackend()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));

        backend.acknowledge(QStringLiteral("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a"), 1700000000123);

        QCOMPARE(fake::current()->acknowledged.size(), size_t(1));
        QCOMPARE(fake::current()->acknowledged.front().first,
                 std::string("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a"));
        QCOMPARE(fake::current()->acknowledged.front().second, uint64_t(1700000000123));
    }

    void freesTheSignalBackend()
    {
        const int freed = fake::freed();
        {
            PresageBackend backend(QStringLiteral("+358401234567"));
        }

        QCOMPARE(fake::freed(), freed + 1);
    }

    void reportsConnected()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy connected(&backend, &Backend::connected);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;

        callbacks.connected(callbacks.context);

        QTRY_COMPARE(connected.count(), 1);
    }

    void reportsFailures_data()
    {
        QTest::addColumn<int>("code");
        QTest::addColumn<Backend::Failure>("failure");
        QTest::newRow("not registered")
            << int(SIGNAL_FAILURE_NOT_REGISTERED) << Backend::Failure::NotRegistered;
        QTest::newRow("unreachable")
            << int(SIGNAL_FAILURE_UNREACHABLE) << Backend::Failure::Unreachable;
        // The connection must still end when the codes drift apart.
        QTest::newRow("unknown") << 99 << Backend::Failure::Unreachable;
    }

    void reportsFailures()
    {
        QFETCH(int, code);
        QFETCH(Backend::Failure, failure);
        PresageBackend backend(QStringLiteral("+358401234567"));
        QList<Backend::Failure> failures;
        connect(&backend, &Backend::failed, this,
                [&failures](Backend::Failure f) { failures << f; });
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;

        callbacks.failed(callbacks.context, code);

        QTRY_COMPARE(failures, QList<Backend::Failure>{failure});
    }

    void deliversMessages()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QList<IncomingMessage> messages;
        connect(&backend, &Backend::messageReceived, this,
                [&messages](const IncomingMessage &m) { messages << m; });
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;

        callbacks.message_received(callbacks.context, "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a", nullptr,
                                   1700000000123, u8"Hyvää päivää", 3600, nullptr, 0, nullptr);

        QTRY_COMPARE(messages.size(), 1);
        QCOMPARE(messages[0].sender, QStringLiteral("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a"));
        QCOMPARE(messages[0].sentAt, quint64(1700000000123));
        QCOMPARE(messages[0].text, QStringLiteral("Hyvää päivää"));
        QCOMPARE(messages[0].expireTimer, uint(3600));
    }

    void deliversGroupMessagesWithTheirGroup()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy received(&backend, &Backend::messageReceived);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;
        const QByteArray group = QByteArray("0123456789ABCDEF").repeated(4);

        callbacks.message_received(callbacks.context, "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a",
                                   group.constData(), 1700000000123, "hei", 0, nullptr, 0, nullptr);
        callbacks.message_received(callbacks.context, "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a",
                                   "not a group", 1700000000124, "hei", 0, nullptr, 0, nullptr);

        QTRY_COMPARE(received.count(), 1);
        QCOMPARE(received[0][0].value<IncomingMessage>().group,
                 QString::fromLatin1(group).toLower());
    }

    // commhistoryd keeps each saved file with its message.
    void deliversTheSavedFiles()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy received(&backend, &Backend::messageReceived);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;
        const SignalSavedFile files[] = {{"/home/defaultuser/Pictures/Signal/näkymä.jpg", "image/jpeg"}};

        callbacks.message_received(callbacks.context, "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a",
                                   nullptr, 1700000000123, "[image] saved in Pictures/Signal", 0,
                                   files, 1, nullptr);

        QTRY_COMPARE(received.count(), 1);
        const QList<SavedFile> saved = received[0][0].value<IncomingMessage>().files;
        QCOMPARE(saved.size(), 1);
        QCOMPARE(saved[0].path, QStringLiteral("/home/defaultuser/Pictures/Signal/näkymä.jpg"));
        QCOMPARE(saved[0].contentType, QStringLiteral("image/jpeg"));
    }

    // A reply comes with what it quotes; ours has no author, and one by no
    // peer is no quote.
    void deliversTheQuote()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy received(&backend, &Backend::messageReceived);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;
        const SignalQuote theirs{"0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a", 1700000000001, "Lunch?"};
        const SignalQuote ours{nullptr, 1700000000002, "Coffee?"};
        const SignalQuote nobodys{"not a peer", 1700000000003, "?"};

        for (const SignalQuote *quote : {&theirs, &ours, &nobodys})
            callbacks.message_received(callbacks.context, "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a",
                                       nullptr, 1700000000123, "Sure", 0, nullptr, 0, quote);

        QTRY_COMPARE(received.count(), 3);
        const std::optional<IncomingQuote> quote = received[0][0].value<IncomingMessage>().quote;
        QVERIFY(quote.has_value());
        QCOMPARE(quote->author, QStringLiteral("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a"));
        QCOMPARE(quote->sentAt, quint64(1700000000001));
        QCOMPARE(quote->text, QStringLiteral("Lunch?"));
        QVERIFY(received[1][0].value<IncomingMessage>().quote->author.isEmpty());
        QVERIFY(!received[2][0].value<IncomingMessage>().quote.has_value());
    }

    // Our message sent on Signal Desktop, to a peer or a group.
    void deliversMessagesSentElsewhere()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy sent(&backend, &Backend::sentElsewhere);
        QSignalSpy received(&backend, &Backend::messageReceived);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;
        const QByteArray group = QByteArray("0123456789abcdef").repeated(4);

        callbacks.sent_elsewhere(callbacks.context, "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a",
                                 nullptr, 1700000000123, "On my way", 0, nullptr, 0, nullptr);
        callbacks.sent_elsewhere(callbacks.context, "5e6f7a8b-9c0d-4e1f-a2b3-c4d5e6f7a8b9",
                                 group.constData(), 1700000000456, "See you all", 60, nullptr, 0, nullptr);

        QTRY_COMPARE(sent.count(), 2);
        const IncomingMessage toPeer = sent[0][0].value<IncomingMessage>();
        QCOMPARE(toPeer.sender, QStringLiteral("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a"));
        QVERIFY(toPeer.group.isEmpty());
        QCOMPARE(toPeer.text, QStringLiteral("On my way"));
        const IncomingMessage toGroup = sent[1][0].value<IncomingMessage>();
        QCOMPARE(toGroup.group, QString::fromLatin1(group));
        QCOMPARE(toGroup.sentAt, quint64(1700000000456));
        QCOMPARE(toGroup.expireTimer, 60u);
        QCOMPARE(received.count(), 0);
    }

    // Our edit made on Signal Desktop, to a peer's chat or a group.
    void deliversEditsMadeElsewhere()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy edited(&backend, &Backend::editedElsewhere);
        QSignalSpy theirs(&backend, &Backend::messageEdited);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;
        const QByteArray group = QByteArray("0123456789abcdef").repeated(4);

        callbacks.edited_elsewhere(callbacks.context, "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a",
                                   nullptr, 1700000000123, "On my way, late", 0, nullptr);
        callbacks.edited_elsewhere(callbacks.context, "5e6f7a8b-9c0d-4e1f-a2b3-c4d5e6f7a8b9",
                                   group.constData(), 1700000000456, "Tomorrow", 60, nullptr);

        QTRY_COMPARE(edited.count(), 2);
        const IncomingMessage toPeer = edited[0][0].value<IncomingMessage>();
        QCOMPARE(toPeer.sender, QStringLiteral("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a"));
        QVERIFY(toPeer.group.isEmpty());
        QCOMPARE(toPeer.sentAt, quint64(1700000000123));
        QCOMPARE(toPeer.text, QStringLiteral("On my way, late"));
        QCOMPARE(edited[1][0].value<IncomingMessage>().group, QString::fromLatin1(group));
        QCOMPARE(theirs.count(), 0);
    }

    void reportsReactionsMadeElsewhere()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy reacted(&backend, &Backend::reactedElsewhere);
        QSignalSpy peers(&backend, &Backend::reacted);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;

        callbacks.reacted_elsewhere(callbacks.context, "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a",
                                    nullptr, 1700000000124, "👍",
                                    "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a", 1700000000123, 0);

        QTRY_COMPARE(reacted.count(), 1);
        const Reaction reaction = reacted[0][0].value<Reaction>();
        QCOMPARE(reaction.sender, QStringLiteral("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a"));
        QCOMPARE(reaction.emoji, QStringLiteral("👍"));
        QCOMPARE(reaction.targetSentAt, quint64(1700000000123));
        QCOMPARE(peers.count(), 0);
    }

    void reportsTyping()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy typing(&backend, &Backend::typing);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;
        const QByteArray group = QByteArray("0123456789abcdef").repeated(4);

        callbacks.typing(callbacks.context, "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a", group.constData(),
                         true);

        QTRY_COMPARE(typing.count(), 1);
        QCOMPARE(typing[0][0].toString(), QStringLiteral("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a"));
        QCOMPARE(typing[0][1].toString(), QString::fromLatin1(group));
        QCOMPARE(typing[0][2].toBool(), true);
    }

    void logsTheBackendsNotes()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;

        QTest::ignoreMessage(QtInfoMsg, "typing sent");
        callbacks.note(callbacks.context, "typing sent");
    }

    void reportsMessagesReadElsewhere()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy read(&backend, &Backend::readElsewhere);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;

        callbacks.read_elsewhere(callbacks.context, "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a",
                                 1700000000123);
        callbacks.read_elsewhere(callbacks.context, "not an id", 1700000000456);

        QTRY_COMPARE(read.count(), 1);
        QCOMPARE(read[0][0].toString(), QStringLiteral("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a"));
        QCOMPARE(read[0][1].toULongLong(), quint64(1700000000123));
    }

    void oneToOneMessagesHaveNoGroup()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy received(&backend, &Backend::messageReceived);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;

        callbacks.message_received(callbacks.context, "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a",
                                   nullptr, 1700000000123, "hei", 0, nullptr, 0, nullptr);

        QTRY_COMPARE(received.count(), 1);
        QVERIFY(received[0][0].value<IncomingMessage>().group.isEmpty());
    }

    // A person who answered our message to their phone number identity is
    // known by it: the back end names them so in everything it reports.
    void reportsAPersonLinkedToTheirPhoneNumberIdentity()
    {
        const char *pni = "PNI:1a2b3c4d-5e6f-4a7b-8c9d-0e1f2a3b4c5d";
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy received(&backend, &Backend::messageReceived);
        QSignalSpy listed(&backend, &Backend::peersListed);
        QSignalSpy receipts(&backend, &Backend::receiptReceived);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;
        const char *peers[] = {pni};

        callbacks.message_received(callbacks.context, pni, nullptr, 1700000000123, "hei", 0, nullptr, 0, nullptr);
        callbacks.listed(callbacks.context, peers, 1);
        callbacks.receipt(callbacks.context, pni, 1700000000124, SIGNAL_RECEIPT_DELIVERED);

        QTRY_COMPARE(received.count(), 1);
        QCOMPARE(received[0][0].value<IncomingMessage>().sender, QString::fromUtf8(pni));
        QTRY_COMPARE(listed.count(), 1);
        QCOMPARE(listed[0][0].toStringList(), QStringList{QString::fromUtf8(pni)});
        QTRY_COMPARE(receipts.count(), 1);
        QCOMPARE(receipts[0][0].toString(), QString::fromUtf8(pni));
    }

    void reportsGroupTitles()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy titled(&backend, &Backend::groupTitled);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;
        const QByteArray group = QByteArray("0123456789abcdef").repeated(4);

        callbacks.titled(callbacks.context, group.constData(), u8"Kirjakerho");
        callbacks.titled(callbacks.context, "not a group", "Book club");

        QTRY_COMPARE(titled.count(), 1);
        QCOMPARE(titled[0][0].toString(), QString::fromLatin1(group));
        QCOMPARE(titled[0][1].toString(), QStringLiteral("Kirjakerho"));
    }

    void reportsGroups()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy listed(&backend, &Backend::groupsListed);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;
        const QByteArray group = QByteArray("0123456789abcdef").repeated(4);
        const SignalGroup groups[] = {
            {group.constData(), u8"Kirjakerho", SIGNAL_GROUP_INVITED_BY_NUMBER},
            {"not a group", "Book club", SIGNAL_GROUP_MEMBER},
            {group.constData(), "Book club", 99},
        };

        callbacks.groups(callbacks.context, groups, 3);

        QTRY_COMPARE(listed.count(), 1);
        const auto entries = listed[0][0].value<QList<GroupEntry>>();
        QCOMPARE(entries.size(), 1);
        QCOMPARE(entries[0].id, QString::fromLatin1(group));
        QCOMPARE(entries[0].title, QStringLiteral("Kirjakerho"));
        QCOMPARE(entries[0].membership, GroupEntry::Membership::InvitedByNumber);
    }

    // A group's page shows its members: our peers, by their ACIs.
    void reportsAGroupsMembers()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy listed(&backend, &Backend::groupsListed);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;
        const QByteArray group = QByteArray("0123456789abcdef").repeated(4);
        const char *const members[] = {"0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a", "not a peer"};
        const SignalGroup groups[] = {
            {group.constData(), "Book club", SIGNAL_GROUP_MEMBER, members, 2},
        };

        callbacks.groups(callbacks.context, groups, 1);

        QTRY_COMPARE(listed.count(), 1);
        const auto entries = listed[0][0].value<QList<GroupEntry>>();
        QCOMPARE(entries.size(), 1);
        QCOMPARE(entries[0].members,
                 QStringList{QStringLiteral("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a")});
    }

    // A group's page shows what the group is about.
    void reportsAGroupsDescription()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy listed(&backend, &Backend::groupsListed);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;
        const QByteArray group = QByteArray("0123456789abcdef").repeated(4);
        const SignalGroup groups[] = {
            {group.constData(), "Book club", SIGNAL_GROUP_MEMBER, nullptr, 0, u8"Viikon kirjat"},
        };

        callbacks.groups(callbacks.context, groups, 1);

        QTRY_COMPARE(listed.count(), 1);
        const auto entries = listed[0][0].value<QList<GroupEntry>>();
        QCOMPARE(entries.size(), 1);
        QCOMPARE(entries[0].description, QStringLiteral("Viikon kirjat"));
    }

    // A group's page marks its admins and shows the members' titles.
    void reportsAGroupsMembersRoles()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy listed(&backend, &Backend::groupsListed);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;
        const QByteArray group = QByteArray("0123456789abcdef").repeated(4);
        const SignalGroupMember roles[] = {
            {"0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a", 1, u8"🦊 Fox"},
            {"not a peer", 1, "Scribe"},
        };
        const SignalGroup groups[] = {
            {group.constData(), "Book club", SIGNAL_GROUP_MEMBER, nullptr, 0, "", roles, 2},
        };

        callbacks.groups(callbacks.context, groups, 1);

        QTRY_COMPARE(listed.count(), 1);
        const auto entries = listed[0][0].value<QList<GroupEntry>>();
        QCOMPARE(entries.size(), 1);
        const QString peer = QStringLiteral("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a");
        QCOMPARE(entries[0].roles, (QHash<QString, uint>{{peer, 1}}));
        QCOMPARE(entries[0].titles, (QHash<QString, QString>{{peer, QStringLiteral(u"🦊 Fox")}}));
    }

    void groupCommandsGoThroughTheSignalBackend()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        const QString group = QStringLiteral("0123456789abcdef").repeated(4);

        backend.listGroups();
        backend.acceptInvitation(group);
        backend.declineInvitation(group);

        QCOMPARE(fake::current()->groupLists, 1);
        QCOMPARE(fake::current()->accepted, std::vector<std::string>{group.toStdString()});
        QCOMPARE(fake::current()->declined, std::vector<std::string>{group.toStdString()});
    }

    // The account page's linked devices.
    void reportsDevices()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy listed(&backend, &Backend::devicesListed);
        QSignalSpy linked(&backend, &Backend::deviceLinked);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;
        const SignalDevice devices[] = {
            {1, "", 1700000000000, 1700000100000},
            {2, "Signal Desktop", 1700000050000, 1700000090000},
        };

        callbacks.devices(callbacks.context, devices, 2);
        callbacks.device_linked(callbacks.context, true);

        QTRY_COMPARE(listed.count(), 1);
        const auto entries = listed[0][0].value<QList<DeviceEntry>>();
        QCOMPARE(entries.size(), 2);
        QCOMPARE(entries[0].id, 1u);
        QCOMPARE(entries[0].name, QString());
        QCOMPARE(entries[1].id, 2u);
        QCOMPARE(entries[1].name, QStringLiteral("Signal Desktop"));
        QCOMPARE(entries[1].created, quint64(1700000050000));
        QCOMPARE(entries[1].lastSeen, quint64(1700000090000));
        QTRY_COMPARE(linked.count(), 1);
        QCOMPARE(linked[0][0].toBool(), true);
    }

    void deviceCommandsGoThroughTheSignalBackend()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        const QString url = QStringLiteral("sgnl://linkdevice?uuid=a&pub_key=b");

        backend.listDevices();
        backend.linkDevice(url);
        backend.unlinkDevice(2);
        backend.sendTyping(QStringLiteral("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a"), true);

        QCOMPARE(fake::current()->deviceLists, 1);
        QCOMPARE(fake::current()->linking, std::vector<std::string>{url.toStdString()});
        QCOMPARE(fake::current()->unlinked, std::vector<uint32_t>{2});
        QCOMPARE(fake::current()->typed,
                 (std::vector<std::pair<std::string, bool>>{
                     {"0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a", true}}));
    }

    void reportsExpiringSends()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy expiring(&backend, &Backend::sentExpiring);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;
        const QByteArray group = QByteArray("0123456789abcdef").repeated(4);

        callbacks.expiring(callbacks.context, "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a", 1700000000123, 3600);
        callbacks.expiring(callbacks.context, group.constData(), 1700000000124, 600);
        callbacks.expiring(callbacks.context, "+358401234567", 1700000000125, 600);

        QTRY_COMPARE(expiring.count(), 2);
        QCOMPARE(expiring[0][0].toString(), QStringLiteral("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a"));
        QCOMPARE(expiring[0][2].toUInt(), 3600u);
        QCOMPARE(expiring[1][0].toString(), QString::fromLatin1(group));
    }

    void reportsTimerChanges()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy changed(&backend, &Backend::timerChanged);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;
        const QByteArray group = QByteArray("0123456789abcdef").repeated(4);

        callbacks.timer_changed(callbacks.context, "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a",
                                group.constData(), 1700000000123, 3600);
        callbacks.timer_changed(callbacks.context, "+358401234567", nullptr, 1700000000124, 0);

        QTRY_COMPARE(changed.count(), 1);
        const TimerChange change = changed[0][0].value<TimerChange>();
        QCOMPARE(change.sender, QStringLiteral("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a"));
        QCOMPARE(change.group, QString::fromLatin1(group));
        QCOMPARE(change.sentAt, quint64(1700000000123));
        QCOMPARE(change.timer, 3600u);
    }

    // Our message deleted in a group is named by the group, as our messages
    // there are.
    void reportsDeletesOfOurMessagesInAGroup()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy deleted(&backend, &Backend::messageDeleted);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;
        const QByteArray group = QByteArray("0123456789ABCDEF").repeated(4);

        callbacks.message_deleted(callbacks.context, group.constData(), 1700000000127);

        QTRY_COMPARE(deleted.count(), 1);
        QCOMPARE(deleted[0][0].toString(), QString::fromLatin1(group).toLower());
        QCOMPARE(deleted[0][1].value<quint64>(), quint64(1700000000127));
    }

    void reportsEditsAndDeletes()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy edited(&backend, &Backend::messageEdited);
        QSignalSpy deleted(&backend, &Backend::messageDeleted);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;

        const QByteArray group = QByteArray("0123456789ABCDEF").repeated(4);
        callbacks.message_edited(callbacks.context, "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a",
                                 group.constData(), 1700000000123, "Nähdään seitsemältä", 3600, nullptr);
        callbacks.message_edited(callbacks.context, "+358401234567", nullptr, 1700000000124, "?",
                                 0, nullptr);
        callbacks.message_edited(callbacks.context, "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a",
                                 "not a group", 1700000000124, "?", 0, nullptr);
        callbacks.message_deleted(callbacks.context, "0B2F7A4E-5D1C-4C3E-9A8B-7F6E5D4C3B2A",
                                  1700000000125);
        callbacks.message_deleted(callbacks.context, "not an aci", 1700000000126);

        QTRY_COMPARE(edited.count(), 1);
        const IncomingMessage edit = edited[0][0].value<IncomingMessage>();
        QCOMPARE(edit.sender, QStringLiteral("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a"));
        QCOMPARE(edit.group, QString::fromLatin1(group).toLower());
        QCOMPARE(edit.sentAt, quint64(1700000000123));
        QCOMPARE(edit.text, QStringLiteral("Nähdään seitsemältä"));
        QCOMPARE(edit.expireTimer, 3600u);
        QTRY_COMPARE(deleted.count(), 1);
        QCOMPARE(deleted[0][0].toString(), QStringLiteral("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a"));
        QCOMPARE(deleted[0][1].value<quint64>(), quint64(1700000000125));
    }

    void reportsReactions()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy reacted(&backend, &Backend::reacted);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;
        const QByteArray group = QByteArray("0123456789abcdef").repeated(4);

        callbacks.reacted(callbacks.context, "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a",
                          group.constData(), 1700000000130, "👍",
                          "5e6f7a8b-9c0d-4e1f-a2b3-c4d5e6f7a8b9", 1700000000123, 3600);
        callbacks.reacted(callbacks.context, "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a", nullptr,
                          1700000000131, "❤️", "not an aci", 1700000000123, 0);

        QTRY_COMPARE(reacted.count(), 1);
        const Reaction reaction = reacted[0][0].value<Reaction>();
        QCOMPARE(reaction.sender, QStringLiteral("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a"));
        QCOMPARE(reaction.group, QString::fromLatin1(group));
        QCOMPARE(reaction.sentAt, quint64(1700000000130));
        QCOMPARE(reaction.emoji, QStringLiteral("👍"));
        QCOMPARE(reaction.targetAuthor, QStringLiteral("5e6f7a8b-9c0d-4e1f-a2b3-c4d5e6f7a8b9"));
        QCOMPARE(reaction.targetSentAt, quint64(1700000000123));
        QCOMPARE(reaction.expireTimer, 3600u);
    }

    void forgetsThroughTheSignalBackend()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));

        backend.forget(QStringLiteral("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a"), 1700000000123);

        QCOMPARE(fake::current()->forgotten.size(), size_t(1));
        QCOMPARE(fake::current()->forgotten.front().first,
                 std::string("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a"));
        QCOMPARE(fake::current()->forgotten.front().second, uint64_t(1700000000123));
    }

    void setsTheProfileNameThroughTheSignalBackend()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));

        backend.setProfileName(QStringLiteral("Åsa Öberg"));

        QCOMPARE(fake::current()->profileNames, std::vector<std::string>{u8"Åsa Öberg"});
    }

    void sendsToGroupsThroughTheSignalBackend()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        OutgoingMessage message;
        message.group = QStringLiteral("0123456789abcdef").repeated(4);
        message.sentAt = 1700000000123;
        message.text = QStringLiteral("hei kaikki");

        backend.send(message);

        QVERIFY(fake::current()->sent.empty());
        QCOMPARE(fake::current()->sentToGroups.size(), size_t(1));
        const FakeSent &sent = fake::current()->sentToGroups.front();
        QCOMPARE(QString::fromStdString(sent.recipient), message.group);
        QCOMPARE(sent.sentAt, uint64_t(1700000000123));
        QCOMPARE(QString::fromStdString(sent.text), message.text);
    }

    void reportsSendFailuresOfGroupMessages()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy failed(&backend, &Backend::sendFailed);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;
        const QByteArray group = QByteArray("0123456789abcdef").repeated(4);

        callbacks.send_failed(callbacks.context, group.constData(), 1700000000123,
                              SIGNAL_SEND_PERMANENT);

        QTRY_COMPARE(failed.count(), 1);
        QCOMPARE(failed[0][0].toString(), QString::fromLatin1(group));
    }

    void reportsSendFailures_data()
    {
        QTest::addColumn<int>("code");
        QTest::addColumn<Backend::SendFailure>("failure");
        QTest::newRow("temporary") << int(SIGNAL_SEND_TEMPORARY) << Backend::SendFailure::Temporary;
        QTest::newRow("permanent") << int(SIGNAL_SEND_PERMANENT) << Backend::SendFailure::Permanent;
        // Never suggest a retry the back end did not ask for.
        QTest::newRow("unknown") << 99 << Backend::SendFailure::Permanent;
    }

    void reportsSendFailures()
    {
        QFETCH(int, code);
        QFETCH(Backend::SendFailure, failure);
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy failed(&backend, &Backend::sendFailed);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;

        callbacks.send_failed(callbacks.context, "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a",
                              1700000000123, code);

        QTRY_COMPARE(failed.count(), 1);
        QCOMPARE(failed[0][0].toString(), QStringLiteral("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a"));
        QCOMPARE(failed[0][1].value<quint64>(), quint64(1700000000123));
        QCOMPARE(failed[0][2].value<Backend::SendFailure>(), failure);
    }

    void reportsSendFailuresToAPeerFoundByNumber()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy failed(&backend, &Backend::sendFailed);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;

        callbacks.send_failed(callbacks.context, "PNI:1a2b3c4d-5e6f-4a7b-8c9d-0e1f2a3b4c5d",
                              1700000000123, SIGNAL_SEND_PERMANENT);

        QTRY_COMPARE(failed.count(), 1);
        QCOMPARE(failed[0][0].toString(),
                 QStringLiteral("PNI:1a2b3c4d-5e6f-4a7b-8c9d-0e1f2a3b4c5d"));
    }

    void reportsReceipts_data()
    {
        QTest::addColumn<int>("kind");
        QTest::addColumn<Backend::Receipt>("receipt");
        QTest::newRow("delivered") << int(SIGNAL_RECEIPT_DELIVERED) << Backend::Receipt::Delivered;
        QTest::newRow("read") << int(SIGNAL_RECEIPT_READ) << Backend::Receipt::Read;
    }

    void reportsReceipts()
    {
        QFETCH(int, kind);
        QFETCH(Backend::Receipt, receipt);
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy receipts(&backend, &Backend::receiptReceived);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;

        callbacks.receipt(callbacks.context, "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a",
                          1700000000123, kind);

        QTRY_COMPARE(receipts.count(), 1);
        QCOMPARE(receipts[0][0].toString(), QStringLiteral("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a"));
        QCOMPARE(receipts[0][1].value<quint64>(), quint64(1700000000123));
        QCOMPARE(receipts[0][2].value<Backend::Receipt>(), receipt);
    }

    void reportsNames_data()
    {
        QTest::addColumn<QByteArray>("family");
        QTest::addColumn<QString>("expectedFamily");
        QTest::newRow("family") << QByteArray("Lovelace") << QStringLiteral("Lovelace");
        QTest::newRow("no family") << QByteArray() << QString();
    }

    void reportsNames()
    {
        QFETCH(QByteArray, family);
        QFETCH(QString, expectedFamily);
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy named(&backend, &Backend::peerNamed);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;

        callbacks.named(callbacks.context, "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a", "Ada",
                        family.isNull() ? nullptr : family.constData());

        QTRY_COMPARE(named.count(), 1);
        QCOMPARE(named[0][0].toString(), QStringLiteral("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a"));
        const PeerName name = named[0][1].value<PeerName>();
        QCOMPARE(name.given, QStringLiteral("Ada"));
        QCOMPARE(name.family, expectedFamily);
    }

    // The picture's bytes are only valid during the callback: the signal
    // carries a copy.
    void reportsProfilePictures()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy pictured(&backend, &Backend::avatarReceived);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;
        const QByteArray jpeg("\xff\xd8\xff\xe0 picture", 12);

        callbacks.avatar(callbacks.context, "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a", "token",
                         reinterpret_cast<const uint8_t *>(jpeg.constData()), size_t(jpeg.size()));

        QTRY_COMPARE(pictured.count(), 1);
        QCOMPARE(pictured[0][0].toString(), QStringLiteral("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a"));
        QCOMPARE(pictured[0][1].toString(), QStringLiteral("token"));
        QCOMPARE(pictured[0][2].toByteArray(), jpeg);
    }

    void reportsGroupPictures()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy pictured(&backend, &Backend::groupPictureReceived);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;
        const QByteArray group = QByteArray("0123456789abcdef").repeated(4);
        const QByteArray png("\x89PNG picture", 12);

        callbacks.group_picture(callbacks.context, group.constData(), "token",
                                reinterpret_cast<const uint8_t *>(png.constData()),
                                size_t(png.size()));

        QTRY_COMPARE(pictured.count(), 1);
        QCOMPARE(pictured[0][0].toString(), QString::fromLatin1(group));
        QCOMPARE(pictured[0][1].toString(), QStringLiteral("token"));
        QCOMPARE(pictured[0][2].toByteArray(), png);
    }

    void dropsNamesOfPeersWithoutAnAci()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy named(&backend, &Backend::peerNamed);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;

        callbacks.named(callbacks.context, "+358401234567", "Ada", nullptr);

        QTest::qWait(50);
        QCOMPARE(named.count(), 0);
    }

    void reportsTheListedPeersWithAnAci()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy listed(&backend, &Backend::peersListed);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;
        const char *peers[] = {"0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a", "+358401234567"};

        callbacks.listed(callbacks.context, peers, 2);

        QTRY_COMPARE(listed.count(), 1);
        QCOMPARE(listed[0][0].toStringList(),
                 QStringList{QStringLiteral("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a")});
    }

    void discoveryAsksTheSignalBackend()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));

        backend.discover({QStringLiteral("07700 900123"), QStringLiteral("07700 900124")}, {});

        QCOMPARE(fake::current()->discovering,
                 (std::vector<std::string>{"07700 900123", "07700 900124"}));
    }

    void discoveryTellsWhatEachNumberWasFoundAsBefore()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));

        backend.discover({QStringLiteral("07700 900123"), QStringLiteral("07700 900124")},
                         {{QStringLiteral("07700 900124"),
                           QStringLiteral("PNI:1a2b3c4d-5e6f-4a7b-8c9d-0e1f2a3b4c5d")}});

        QCOMPARE(fake::current()->foundBefore,
                 (std::vector<std::string>{"", "PNI:1a2b3c4d-5e6f-4a7b-8c9d-0e1f2a3b4c5d"}));
    }

    void handsOverWhatTheLastLookupFound()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));

        backend.found({{QStringLiteral("07700 900124"),
                        QStringLiteral("PNI:1a2b3c4d-5e6f-4a7b-8c9d-0e1f2a3b4c5d")}});

        QCOMPARE(fake::current()->foundNumbers, std::vector<std::string>{"07700 900124"});
        QCOMPARE(fake::current()->foundAccounts,
                 std::vector<std::string>{"PNI:1a2b3c4d-5e6f-4a7b-8c9d-0e1f2a3b4c5d"});
    }

    void reportsTheChatEachLinkedIdIsKeptUnder()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy linked(&backend, &Backend::linked);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;
        const char *ids[] = {"PNI:1a2b3c4d-5e6f-4a7b-8c9d-0e1f2a3b4c5d", "not an id"};
        const char *chats[] = {"0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a",
                               "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a"};

        callbacks.linked(callbacks.context, ids, chats, 2);

        QTRY_COMPARE(linked.count(), 1);
        const auto received = linked[0][0].value<QMap<QString, QString>>();
        QCOMPARE(received,
                 (QMap<QString, QString>{{QStringLiteral("PNI:1a2b3c4d-5e6f-4a7b-8c9d-0e1f2a3b4c5d"),
                                          QStringLiteral("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a")}}));
    }

    void reportsTheNumbersFoundWithAnAccountOrAPhoneNumberIdentity()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy discovered(&backend, &Backend::discovered);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;
        const char *numbers[] = {"07700 900123", "07700 900124", "07700 900125"};
        const char *accounts[] = {"0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a",
                                  "PNI:1a2b3c4d-5e6f-4a7b-8c9d-0e1f2a3b4c5d", "not an aci"};

        callbacks.discovered(callbacks.context, numbers, accounts, 3);

        QTRY_COMPARE(discovered.count(), 1);
        const auto found = discovered[0][0].value<QMap<QString, QString>>();
        QCOMPARE(found,
                 (QMap<QString, QString>{
                     {QStringLiteral("07700 900123"),
                      QStringLiteral("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a")},
                     {QStringLiteral("07700 900124"),
                      QStringLiteral("PNI:1a2b3c4d-5e6f-4a7b-8c9d-0e1f2a3b4c5d")}}));
    }

    // Never claim a message was read when the back end did not say so.
    void dropsUnknownReceiptsAndThoseWithoutAnAciPeer()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy receipts(&backend, &Backend::receiptReceived);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;

        callbacks.receipt(callbacks.context, "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a",
                          1700000000123, 99);
        callbacks.receipt(callbacks.context, "+358401234567", 1700000000124,
                          SIGNAL_RECEIPT_DELIVERED);

        QTest::qWait(50);
        QCOMPARE(receipts.count(), 0);
    }

    void deliversCallbacksFromOtherThreadsOnItsOwn()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QList<QThread *> threads;
        connect(&backend, &Backend::messageReceived, this,
                [&threads](const IncomingMessage &) { threads << QThread::currentThread(); });
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;

        std::thread([callbacks] {
            callbacks.message_received(callbacks.context, "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a", nullptr,
                                       1700000000123, "", 0, nullptr, 0, nullptr);
        }).join();

        QTRY_COMPARE(threads, QList<QThread *>{QThread::currentThread()});
    }

    void dropsMessagesWithoutAnAciSender()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy received(&backend, &Backend::messageReceived);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;

        callbacks.message_received(callbacks.context, nullptr, nullptr, 1700000000123, "", 0, nullptr, 0, nullptr);
        callbacks.message_received(callbacks.context, "+358401234567", nullptr, 1700000000124, "", 0, nullptr, 0, nullptr);
        callbacks.message_received(callbacks.context, "0B2F7A4E-5D1C-4C3E-9A8B-7F6E5D4C3B2A", nullptr,
                                   1700000000125, "", 0, nullptr, 0, nullptr);

        QCOMPARE(received.count(), 1);
        QCOMPARE(received[0][0].value<IncomingMessage>().sender,
                 QStringLiteral("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a"));
    }

    void dropsSendFailuresWithoutAnAciRecipient()
    {
        PresageBackend backend(QStringLiteral("+358401234567"));
        QSignalSpy failed(&backend, &Backend::sendFailed);
        const SignalBackendCallbacks callbacks = fake::current()->callbacks;

        callbacks.send_failed(callbacks.context, nullptr, 1700000000123, SIGNAL_SEND_PERMANENT);
        callbacks.send_failed(callbacks.context, "0B2F7A4E-5D1C-4C3E-9A8B-7F6E5D4C3B2A",
                              1700000000124, SIGNAL_SEND_PERMANENT);

        QCOMPARE(failed.count(), 1);
        QCOMPARE(failed[0][0].toString(), QStringLiteral("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a"));
    }
};

QTEST_GUILESS_MAIN(TestPresageBackend)
#include "tst_presagebackend.moc"
