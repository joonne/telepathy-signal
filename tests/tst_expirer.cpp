#include <QtTest>

#include <memory>

#include "expirer.h"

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

} // namespace

class TestExpirer : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        m_now = 1000;
        m_erased.clear();
        m_forgotten.clear();
    }

    void dueMessagesAreErasedAndForgotten()
    {
        auto expirer = make();
        expirer->setOnline(true);

        expirer->add(expiry(1, 1050));
        expirer->add(expiry(2, 100000));
        m_now = 1100;

        QTRY_COMPARE(m_erased, QStringList{expiry(1, 0).token});
        QCOMPARE(m_forgotten, (QList<QPair<QString, quint64>>{{Alice, 1}}));
    }

    // The history is erased on time; Presage's copy waits for a connection.
    void offlineTheStoreCopyWaitsForTheConnection()
    {
        auto expirer = make();
        expirer->add(expiry(1, 1000));

        QTRY_COMPARE(m_erased.size(), 1);
        QVERIFY(m_forgotten.isEmpty());

        expirer->setOnline(true);

        QTRY_COMPARE(m_forgotten.size(), 1);
    }

    // A link gives a waiting message the chat's token, which the history
    // knows it by from then on.
    void aLinkedIdsMessageIsErasedByTheChatsToken()
    {
        const QString chat = QStringLiteral("PNI:5c7f9a0b-3d2e-4f6a-9b8c-0d1e2f3a4b5c");
        auto expirer = make();
        expirer->add(expiry(1, 5000));

        expirer->relink(Alice, chat);
        m_now = 6000;
        expirer->setOnline(true);

        QTRY_COMPARE(m_erased, QStringList{chat + QStringLiteral("/1")});
    }

    void theScheduleSurvivesARestart()
    {
        make()->add(expiry(1, 5000));
        m_now = 6000;

        auto restarted = make();
        restarted->setOnline(true);

        QTRY_COMPARE(m_forgotten.size(), 1);
    }

    void theScheduleFileIsPrivate()
    {
        make()->add(expiry(1, 5000));

        QCOMPARE(QFile(path()).permissions() & 0x0077, QFileDevice::Permissions());
    }

private:
    QString path() const { return m_dir->path() + QStringLiteral("/expiry.json"); }

    std::unique_ptr<Expirer> make()
    {
        return std::make_unique<Expirer>(
            [this](const QString &token) {
                m_erased << token;
                return true;
            },
            [this](const QString &chat, quint64 sentAt) { m_forgotten << qMakePair(chat, sentAt); },
            path(), [this] { return m_now; });
    }

    std::unique_ptr<QTemporaryDir> m_dir;
    qint64 m_now = 0;
    QStringList m_erased;
    QList<QPair<QString, quint64>> m_forgotten;
};

QTEST_GUILESS_MAIN(TestExpirer)
#include "tst_expirer.moc"
