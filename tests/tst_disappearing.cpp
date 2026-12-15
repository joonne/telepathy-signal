#include <QtTest>

#include <memory>

#include "disappearing.h"

namespace {

const QString Alice = QStringLiteral("1d4a6a5e-0e2f-4c2b-9a51-6a0f7e1c2b3d");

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

class TestDisappearing : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        m_read.clear();
        m_scheduled.clear();
    }

    void anUnreadMessageWaits()
    {
        auto disappearing = make();

        disappearing->received(unread(1, 60));
        disappearing->check();

        QVERIFY(m_scheduled.isEmpty());
    }

    void readingStartsTheTimer()
    {
        auto disappearing = make();
        disappearing->received(unread(1, 60));
        m_read << unread(1, 0).token;

        disappearing->check();
        disappearing->check();

        QCOMPARE(m_scheduled.size(), 1);
        QCOMPARE(m_scheduled[0].expiresAt, qint64(5000 + 60 * 1000));
    }

    void aLinkedIdsMessageIsReadByTheChatsToken()
    {
        const QString chat = QStringLiteral("PNI:5c7f9a0b-3d2e-4f6a-9b8c-0d1e2f3a4b5c");
        auto disappearing = make();
        disappearing->received(unread(1, 60));

        disappearing->relink(Alice, chat);
        m_read << chat + QStringLiteral("/1");
        disappearing->check();

        QCOMPARE(m_scheduled.size(), 1);
        QCOMPARE(m_scheduled[0].token, chat + QStringLiteral("/1"));
    }

    // Read while telepathy-signal was not running: started when it is.
    void messagesReadMeanwhileStartWhenItRuns()
    {
        make()->received(unread(1, 60));
        m_read << unread(1, 0).token;

        make();

        QCOMPARE(m_scheduled.size(), 1);
    }

private:
    std::unique_ptr<Disappearing> make()
    {
        return std::make_unique<Disappearing>(
            [this](const QString &token) { return m_read.contains(token); },
            [this](const Expiry &expiry) { m_scheduled << expiry; },
            m_dir->path() + QStringLiteral("/unread.json"), [] { return qint64(5000); });
    }

    std::unique_ptr<QTemporaryDir> m_dir;
    QStringList m_read;
    QList<Expiry> m_scheduled;
};

QTEST_GUILESS_MAIN(TestDisappearing)
#include "tst_disappearing.moc"
