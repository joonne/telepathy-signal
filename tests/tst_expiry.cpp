#include <QtTest>

#include "expiry.h"

namespace {

const QString Alice = QStringLiteral("1d4a6a5e-0e2f-4c2b-9a51-6a0f7e1c2b3d");

Expiry expiry(quint64 sentAt, qint64 expiresAt)
{
    Expiry entry;
    entry.token = Alice + QLatin1Char('/') + QString::number(sentAt);
    entry.chat = Alice;
    entry.sentAt = sentAt;
    entry.expiresAt = expiresAt;
    return entry;
}

Unread unread(quint64 sentAt, uint timer)
{
    Unread entry;
    entry.token = Alice + QLatin1Char('/') + QString::number(sentAt);
    entry.chat = Alice;
    entry.sentAt = sentAt;
    entry.timer = timer;
    return entry;
}

} // namespace

class TestExpiry : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void messagesAreDueAtTheirDeadline()
    {
        const QList<Expiry> schedule{expiry(1, 1000), expiry(2, 2000), expiry(3, 3000)};

        QCOMPARE(due(schedule, 2000), (QList<Expiry>{expiry(1, 1000), expiry(2, 2000)}));
        QCOMPARE(remaining(schedule, 2000), QList<Expiry>{expiry(3, 3000)});
    }

    void theNextDeadlineIsTheEarliest()
    {
        QCOMPARE(nextDeadline({expiry(2, 2000), expiry(1, 1000)}), std::optional<qint64>(1000));
        QCOMPARE(nextDeadline({}), std::optional<qint64>());
    }

    // The schedule outlives the process: telepathy-signal saves it.
    void survivesAsJson()
    {
        const QList<Expiry> schedule{expiry(1, 1000), expiry(2, 2000)};

        QCOMPARE(parseExpiries(toJson(schedule)), schedule);
    }

    // Beside the account's Presage store (backend/src/presage_signal.rs).
    void theScheduleLivesWithTheAccountsStore()
    {
        QCOMPARE(expiryPath(QStringLiteral("/home/user/.local/share"), QStringLiteral("+358401234567")),
                 QStringLiteral("/home/user/.local/share/telepathy-signal/+358401234567/expiry.json"));
    }

    // A disappearing message's timer starts when it is read, as in Signal.
    void readMessagesStartTheirTimer()
    {
        const QList<Unread> waiting{unread(1, 60), unread(2, 3600)};
        const auto isRead = [](const QString &token) { return token.endsWith(QLatin1String("/1")); };

        const auto [started, stillUnread] = startRead(waiting, isRead, 10000);

        QCOMPARE(started, QList<Expiry>{expiry(1, 10000 + 60 * 1000)});
        QCOMPARE(stillUnread, QList<Unread>{unread(2, 3600)});
    }

    void unreadMessagesSurviveAsJson()
    {
        const QList<Unread> waiting{unread(1, 60), unread(2, 3600)};

        QCOMPARE(parseUnread(unreadToJson(waiting)), waiting);
        QCOMPARE(parseUnread(R"([{"token":"a/1","chat":"a","sentAt":"1"}])"), QList<Unread>());
    }

    // Waiting messages made under a linked ID are found in the history by
    // the chat's tokens once a link gives them those.
    void aLinkedIdsWaitingMessagesTakeTheChatsTokens()
    {
        const QString chat = QStringLiteral("PNI:5c7f9a0b-3d2e-4f6a-9b8c-0d1e2f3a4b5c");
        Expiry other = expiry(2, 2000);
        other.token = QStringLiteral("someone/2");
        Expiry relinkedExpiry = expiry(1, 1000);
        relinkedExpiry.token = chat + QStringLiteral("/1");
        Unread relinkedUnread = unread(1, 60);
        relinkedUnread.token = chat + QStringLiteral("/1");

        QCOMPARE(relinked(QList<Expiry>{expiry(1, 1000), other}, Alice, chat),
                 (QList<Expiry>{relinkedExpiry, other}));
        QCOMPARE(relinked(QList<Unread>{unread(1, 60)}, Alice, chat), QList<Unread>{relinkedUnread});
    }

    void parsingDropsWhatIsNotAnExpiry()
    {
        const QByteArray json = R"([{"token":"a/1","chat":"a","sentAt":1,"expiresAt":1000},
                                   {"token":"b/2","chat":"b"},
                                   "nonsense"])";

        QCOMPARE(parseExpiries(json).size(), 1);
        QCOMPARE(parseExpiries("not json"), QList<Expiry>());
    }
};

QTEST_GUILESS_MAIN(TestExpiry)
#include "tst_expiry.moc"
