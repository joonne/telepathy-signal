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

// The one-to-one conversations with this chat.
QList<int> conversationsWith(const QString &chat)
{
    QList<CommHistory::Group> groups;
    CommHistory::DatabaseIO::instance()->getGroups(Account, chat, groups);
    QList<int> ids;
    for (const CommHistory::Group &group : groups) {
        if (group.chatType() == CommHistory::Group::ChatTypeP2P)
            ids << group.id();
    }
    return ids;
}

// A message we sent to the chat, stored in its conversation.
int sentTo(const QString &chat, quint64 sentAt)
{
    SentMessage sent;
    sent.account = Account;
    sent.chat = chat;
    sent.text = QStringLiteral("hello");
    sent.sentAt = sentAt;
    sent.token = chat + QLatin1Char('/') + QString::number(sentAt);
    return HistoryWriter().storeSent(sent).value_or(-1);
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

    // A person written to at their phone number identity and linked to their
    // account later is one chat: the conversation at the PNI joins it.
    void mergesALinkedIdsConversationIntoTheChats()
    {
        const QString pni = QStringLiteral("PNI:5b8e0f1a-4c3d-4e7f-8a9b-1c2d3e4f5a6b");
        const QString chat = QStringLiteral("6c9f1a2b-5d4e-4f8a-9b0c-2d3e4f5a6b7c");
        const int kept = addConversation(chat);
        QVERIFY(addConversation(pni) > 0);
        const int event = sentTo(pni, 1700000000300);
        QVERIFY(event > 0);

        QVERIFY(HistoryWriter().mergeChat(Account, pni, chat));

        QCOMPARE(storedEvent(event).groupId(), kept);
        QCOMPARE(storedEvent(event).recipients().value(0).remoteUid(), chat);
        QCOMPARE(conversationsWith(pni), QList<int>());
        QCOMPARE(conversationsWith(chat), QList<int>{kept});
    }

    void aLinkedIdsConversationBecomesTheChatsWhenItHasNone()
    {
        const QString pni = QStringLiteral("PNI:7d0a2b3c-6e5f-4a9b-8c1d-3e4f5a6b7c8d");
        const QString chat = QStringLiteral("8e1b3c4d-7f6a-4b0c-9d2e-4f5a6b7c8d9e");
        QVERIFY(addConversation(pni) > 0);
        const int event = sentTo(pni, 1700000000400);
        QVERIFY(event > 0);

        QVERIFY(HistoryWriter().mergeChat(Account, pni, chat));

        QCOMPARE(conversationsWith(pni), QList<int>());
        QCOMPARE(conversationsWith(chat).size(), 1);
        QCOMPARE(storedEvent(event).groupId(), conversationsWith(chat).value(0));
    }

    void nothingIsMadeWhenTheLinkedIdHasNoConversation()
    {
        const QString chat = QStringLiteral("9f2c4d5e-8a7b-4c1d-8e3f-5a6b7c8d9e0f");

        QVERIFY(HistoryWriter().mergeChat(
            Account, QStringLiteral("PNI:0a3d5e6f-9b8c-4d2e-9f4a-6b7c8d9e0f1a"), chat));

        QCOMPARE(conversationsWith(chat), QList<int>());
    }
};

QTEST_GUILESS_MAIN(TestHistoryWriter)
#include "tst_historywriter.moc"
