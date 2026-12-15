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

// A message from the sender in a group's room, as commhistoryd stores it.
int fromInRoom(const QString &sender, quint64 sentAt)
{
    const QString room = QStringLiteral("0123456789abcdef").repeated(4);
    CommHistory::GroupModel groups;
    QList<CommHistory::Group> stored;
    CommHistory::DatabaseIO::instance()->getGroups(Account, room, stored);
    CommHistory::Group group = stored.value(0);
    if (!group.isValid()) {
        group.setLocalUid(Account);
        group.setRecipients(CommHistory::RecipientList() << CommHistory::Recipient(Account, room));
        group.setChatType(CommHistory::Group::ChatTypeRoom);
        if (!groups.addGroup(group))
            return -1;
    }
    CommHistory::EventModel events;
    CommHistory::Event event;
    event.setType(CommHistory::Event::IMEvent);
    event.setDirection(CommHistory::Event::Inbound);
    event.setLocalUid(Account);
    event.setRecipients(CommHistory::Recipient(Account, sender));
    event.setGroupId(group.id());
    event.setFreeText(QStringLiteral("hi all"));
    event.setMessageToken(sender + QLatin1Char('/') + QString::number(sentAt));
    return events.addEvent(event) ? event.id() : -1;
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

    // Messages made under a linked ID keep their place but take the chat's
    // tokens, as messages to and from the chat have: a reaction, edit or
    // delete names them by the chat.
    void aLinkedIdsMessagesTakeTheChatsTokens()
    {
        const QString aci = QStringLiteral("3b6e8f9a-2c1d-4e5f-8a7b-9c0d1e2f3a4b");
        const QString chat = QStringLiteral("PNI:5c7f9a0b-3d2e-4f6a-9b8c-0d1e2f3a4b5c");
        QVERIFY(addConversation(aci) > 0);
        const int ours = sentTo(aci, 1700000000500);
        QVERIFY(ours > 0);
        QVERIFY(HistoryWriter().mergeChat(Account, aci, chat));
        const int theirs = fromInRoom(aci, 1700000000501);
        const int someoneElses = fromInRoom(Peer, 1700000000502);
        QVERIFY(theirs > 0 && someoneElses > 0);

        std::optional<bool> done;
        relinkTokens(Account, aci, chat, this, [&done](bool ok) { done = ok; });

        QTRY_VERIFY(done.has_value());
        QVERIFY(*done);
        QCOMPARE(storedEvent(ours).messageToken(), chat + QStringLiteral("/1700000000500"));
        QCOMPARE(storedEvent(theirs).messageToken(), chat + QStringLiteral("/1700000000501"));
        QCOMPARE(storedEvent(someoneElses).messageToken(), Peer + QStringLiteral("/1700000000502"));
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
