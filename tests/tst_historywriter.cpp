#include <QtTest>

#include <CommHistory/DatabaseIO>
#include <CommHistory/Event>
#include <CommHistory/EventModel>
#include <CommHistory/Group>
#include <CommHistory/GroupModel>
#include <CommHistory/Recipient>

#include "historywriter.h"

namespace {

const QString Account = QStringLiteral("/org/freedesktop/Telepathy/Account/signal/signal/test");
const QString Peer = QStringLiteral("1d4a6a5e-0e2f-4c2b-9a51-6a0f7e1c2b3d");

// The conversation with this chat, as commhistoryd makes it.
int addConversation(const QString &chat)
{
    CommHistory::GroupModel groups;
    CommHistory::Group group;
    group.setLocalUid(Account);
    group.setRecipients(CommHistory::RecipientList() << CommHistory::Recipient(Account, chat));
    group.setChatType(CommHistory::Group::ChatTypeP2P);
    return groups.addGroup(group) ? group.id() : -1;
}

CommHistory::Event storedEvent(int id)
{
    CommHistory::EventModel events;
    CommHistory::Event event;
    events.databaseIO().getEvent(id, event);
    return event;
}

} // namespace

class TestHistoryWriter : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    // libcommhistory reads XDG_DATA_HOME (set by CTest) before main().
    void initTestCase()
    {
        QDir(QString::fromLocal8Bit(qgetenv("XDG_DATA_HOME"))).removeRecursively();
    }

    void storesASentMessageInItsConversation()
    {
        const int conversation = addConversation(Peer);
        QVERIFY(conversation > 0);
        SentMessage sent;
        sent.account = Account;
        sent.chat = Peer;
        sent.text = QStringLiteral("[image] view.png");
        sent.sentAt = 1700000000123;
        sent.token = Peer + QStringLiteral("/1700000000123");

        const std::optional<int> id = HistoryWriter().storeSent(sent);

        QVERIFY(id.has_value());
        const CommHistory::Event event = storedEvent(*id);
        QVERIFY(event.isValid());
        QCOMPARE(event.type(), CommHistory::Event::IMEvent);
        QCOMPARE(event.direction(), CommHistory::Event::Outbound);
        QCOMPARE(event.status(), CommHistory::Event::SentStatus);
        QVERIFY(event.isRead());
        QCOMPARE(event.groupId(), conversation);
        QCOMPARE(event.localUid(), Account);
        QCOMPARE(event.recipients().value(0).remoteUid(), Peer);
        QCOMPARE(event.freeText(), sent.text);
        QCOMPARE(event.messageToken(), sent.token);
        QCOMPARE(event.startTime().toMSecsSinceEpoch(), qint64(1700000000000));
    }

    // A group we joined gets its conversation before anyone writes there,
    // made as commhistoryd makes a room's, so that Messages opens it as one.
    void makesTheConversationOfAGroupWithNone()
    {
        const QString group = QStringLiteral("a1b2c3d4e5f60718293a4b5c6d7e8f90a1b2c3d4e5f60718293a4b5c6d7e8f90");

        QVERIFY(HistoryWriter().ensureRoom(Account, group, QStringLiteral("Choir")));

        CommHistory::EventModel events;
        QList<CommHistory::Group> groups;
        QVERIFY(events.databaseIO().getGroups(Account, group, groups));
        QCOMPARE(groups.count(), 1);
        QCOMPARE(groups.first().chatType(), CommHistory::Group::ChatTypeRoom);
        QCOMPARE(groups.first().localUid(), Account);
        QCOMPARE(groups.first().recipients().value(0).remoteUid(), group);
        QCOMPARE(groups.first().chatName(), QStringLiteral("Choir"));
    }

    // Groups are listed again at every connect: one conversation each.
    void keepsTheOneConversationOfAGroup()
    {
        const QString group = QStringLiteral("b1b2c3d4e5f60718293a4b5c6d7e8f90a1b2c3d4e5f60718293a4b5c6d7e8f90");

        QVERIFY(HistoryWriter().ensureRoom(Account, group, QStringLiteral("Choir")));
        QVERIFY(HistoryWriter().ensureRoom(Account, group, QStringLiteral("Choir")));

        CommHistory::EventModel events;
        QList<CommHistory::Group> groups;
        QVERIFY(events.databaseIO().getGroups(Account, group, groups));
        QCOMPARE(groups.count(), 1);
    }

    // Messages may have opened the group's ID as a one-to-one chat; that
    // conversation is no room, so the group still gets one.
    void makesTheRoomBesideAOneToOneConversation()
    {
        const QString group = QStringLiteral("c1b2c3d4e5f60718293a4b5c6d7e8f90a1b2c3d4e5f60718293a4b5c6d7e8f90");
        QVERIFY(addConversation(group) > 0);

        QVERIFY(HistoryWriter().ensureRoom(Account, group, QStringLiteral("Choir")));

        CommHistory::EventModel events;
        QList<CommHistory::Group> groups;
        QVERIFY(events.databaseIO().getGroups(Account, group, groups));
        QCOMPARE(groups.count(), 2);
        QVERIFY(std::any_of(groups.cbegin(), groups.cend(), [](const CommHistory::Group &g) {
            return g.chatType() == CommHistory::Group::ChatTypeRoom;
        }));
    }

    // Shares go only to conversations the history already has.
    void storesNothingWithoutAConversation()
    {
        SentMessage sent;
        sent.account = Account;
        sent.chat = QStringLiteral("2e5b7b6f-1f3a-4d3c-8b62-7b1f8f2d3c4e");
        sent.text = QStringLiteral("hi");
        sent.sentAt = 1700000000123;
        sent.token = sent.chat + QStringLiteral("/1700000000123");

        QVERIFY(!HistoryWriter().storeSent(sent).has_value());
    }

    // An edit keeps the message's place in the conversation: only its text
    // changes.
    void replacesTheTextOfTheMessageWithTheToken()
    {
        const QString peer = QStringLiteral("3f6c8d9e-2a1b-4c5d-8e7f-9a0b1c2d3e4f");
        QVERIFY(addConversation(peer) > 0);
        SentMessage sent;
        sent.account = Account;
        sent.chat = peer;
        sent.text = QStringLiteral("See you at six");
        sent.sentAt = 1700000000123;
        sent.token = peer + QStringLiteral("/1700000000123");
        const std::optional<int> id = HistoryWriter().storeSent(sent);
        QVERIFY(id.has_value());

        QVERIFY(HistoryWriter().replaceText(sent.token, QStringLiteral("See you at seven")));

        const CommHistory::Event event = storedEvent(*id);
        QCOMPARE(event.freeText(), QStringLiteral("See you at seven"));
        QCOMPARE(event.messageToken(), sent.token);
        QCOMPARE(event.startTime().toMSecsSinceEpoch(), qint64(1700000000000));
    }

    // A reaction's line quotes the message reacted to, as the history has it.
    void readsTheTextOfTheMessageWithTheToken()
    {
        const QString peer = QStringLiteral("4a7d9e0f-3b2c-4d6e-9f8a-0b1c2d3e4f5a");
        QVERIFY(addConversation(peer) > 0);
        SentMessage sent;
        sent.account = Account;
        sent.chat = peer;
        sent.text = QStringLiteral("Coffee?");
        sent.sentAt = 1700000000200;
        sent.token = peer + QStringLiteral("/1700000000200");
        QVERIFY(HistoryWriter().storeSent(sent).has_value());

        QCOMPARE(HistoryWriter().text(sent.token), std::optional<QString>(QStringLiteral("Coffee?")));
        QCOMPARE(HistoryWriter().text(QStringLiteral("nobody/1")), std::optional<QString>());
    }

    // The user may have deleted it already.
    void aMissingMessageHasNoTextToReplace()
    {
        QVERIFY(!HistoryWriter().replaceText(QStringLiteral("nobody/1700000000999"),
                                             QStringLiteral("?")));
    }
};

QTEST_GUILESS_MAIN(TestHistoryWriter)
#include "tst_historywriter.moc"
