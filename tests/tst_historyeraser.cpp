#include <QtTest>

#include <CommHistory/Event>
#include <CommHistory/DatabaseIO>
#include <CommHistory/EventModel>
#include <CommHistory/Group>
#include <CommHistory/GroupModel>
#include <CommHistory/Recipient>

#include "historyeraser.h"

namespace {

const QString Account = QStringLiteral("/org/freedesktop/Telepathy/Account/signal/signal/test");
const QString Peer = QStringLiteral("1d4a6a5e-0e2f-4c2b-9a51-6a0f7e1c2b3d");

// Stores a received message with this token, as commhistoryd does.
int storeMessage(const QString &token)
{
    CommHistory::GroupModel groups;
    CommHistory::Group group;
    group.setLocalUid(Account);
    group.setRecipients(CommHistory::RecipientList() << CommHistory::Recipient(Account, Peer));
    group.setChatType(CommHistory::Group::ChatTypeP2P);
    if (!groups.addGroup(group))
        return -1;

    CommHistory::EventModel events;
    CommHistory::Event event;
    event.setType(CommHistory::Event::IMEvent);
    event.setDirection(CommHistory::Event::Inbound);
    event.setLocalUid(Account);
    event.setRecipients(CommHistory::Recipient(Account, Peer));
    event.setGroupId(group.id());
    event.setFreeText(QStringLiteral("gone soon"));
    event.setMessageToken(token);
    event.setStartTime(QDateTime::currentDateTime());
    event.setEndTime(QDateTime::currentDateTime());
    if (!events.addEvent(event))
        return -1;
    return event.id();
}

bool stored(int id)
{
    CommHistory::EventModel events;
    CommHistory::Event event;
    return events.databaseIO().getEvent(id, event) && event.isValid();
}

} // namespace

class TestHistoryEraser : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    // libcommhistory reads XDG_DATA_HOME (set by CTest) before main().
    void initTestCase()
    {
        QDir(QString::fromLocal8Bit(qgetenv("XDG_DATA_HOME"))).removeRecursively();
    }

    void erasesTheMessageWithTheToken()
    {
        const int kept = storeMessage(QStringLiteral("peer/1700000000001"));
        const int erased = storeMessage(QStringLiteral("peer/1700000000002"));
        QVERIFY(kept > 0 && erased > 0);

        QVERIFY(HistoryEraser().erase(QStringLiteral("peer/1700000000002")));

        QVERIFY(!stored(erased));
        QVERIFY(stored(kept));
    }

    // An expired message the user already deleted needs no erasing.
    void aMissingMessageIsAlreadyErased()
    {
        QVERIFY(HistoryEraser().erase(QStringLiteral("peer/1700000000999")));
    }
};

QTEST_GUILESS_MAIN(TestHistoryEraser)
#include "tst_historyeraser.moc"
