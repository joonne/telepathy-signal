#include <QtTest>

#include <QtDBus>
#include <QDBusMessage>
#include <QDBusVirtualObject>

#include <memory>

#include "accountname.h"
#include "fakemissioncontrol.h"
#include "testbus.h"

namespace {

const QString Number = QStringLiteral("+358401234567");
const QString Ours = QStringLiteral("/org/freedesktop/Telepathy/Account/signal/signal/signal_21");


} // namespace

class TestAccountName : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void init()
    {
        m_bus = std::make_unique<TestBus>();
        m_missionControl = std::make_unique<FakeMissionControl>(m_bus->address());
    }

    void cleanup()
    {
        m_missionControl.reset();
        m_bus.reset();
    }

    void tellsTheDisplayNameOfOurAccount()
    {
        m_missionControl->add(Ours, Number, QStringLiteral("Ada Lovelace"));
        m_missionControl->add(QStringLiteral("/org/freedesktop/Telepathy/Account/signal/signal/signal_22"),
                              QStringLiteral("+358409876543"), QStringLiteral("Someone else"));

        AccountName name(m_bus->connection(), Number);
        QSignalSpy changed(&name, &AccountName::changed);

        QTRY_COMPARE(changed.count(), 1);
        QCOMPARE(changed[0][0].toString(), QStringLiteral("Ada Lovelace"));
    }

    // The connection files shared messages under its account's path.
    void tellsThePathOfOurAccount()
    {
        m_missionControl->add(Ours, Number, QStringLiteral("Ada Lovelace"));

        AccountName name(m_bus->connection(), Number);
        QSignalSpy found(&name, &AccountName::found);

        QTRY_COMPARE(found.count(), 1);
        QCOMPARE(found[0][0].toString(), Ours);
    }

    void followsRenames()
    {
        m_missionControl->add(Ours, Number, QStringLiteral("Ada Lovelace"));
        AccountName name(m_bus->connection(), Number);
        QSignalSpy changed(&name, &AccountName::changed);
        QTRY_COMPARE(changed.count(), 1);

        m_missionControl->announce(Ours, {{QStringLiteral("Enabled"), true}});
        m_missionControl->rename(Ours, QStringLiteral("Ada King"));

        QTRY_COMPARE(changed.count(), 2);
        QCOMPARE(changed[1][0].toString(), QStringLiteral("Ada King"));
    }

    void staysQuietWithoutOurAccount()
    {
        m_missionControl->add(QStringLiteral("/org/freedesktop/Telepathy/Account/signal/signal/signal_22"),
                              QStringLiteral("+358409876543"), QStringLiteral("Someone else"));

        AccountName name(m_bus->connection(), Number);
        QSignalSpy changed(&name, &AccountName::changed);

        QTest::qWait(200);
        QCOMPARE(changed.count(), 0);
    }

    void findsTheSignalAccountWithOurNumber()
    {
        const QHash<QString, QVariantMap> accounts{
            {Ours, accountParameters(Number)},
            {QStringLiteral("/org/freedesktop/Telepathy/Account/signal/signal/signal_22"),
             accountParameters(QStringLiteral("+358409876543"))},
            {QStringLiteral("/org/freedesktop/Telepathy/Account/ring/tel/ril_0"), accountParameters(Number)},
        };

        QCOMPARE(ownAccount(accounts, Number), std::optional<QString>(Ours));
    }

    void noSignalAccountWithOurNumberIsNoAccount()
    {
        const QHash<QString, QVariantMap> accounts{
            {QStringLiteral("/org/freedesktop/Telepathy/Account/haze/telegram_tdlib/telegram_20"),
             accountParameters(Number)},
        };

        QVERIFY(!ownAccount(accounts, Number));
    }

    // Signal keeps one registration per number: two accounts for it cannot
    // both be ours, so neither name is published.
    void twoSignalAccountsWithOurNumberAreAmbiguous()
    {
        const QHash<QString, QVariantMap> accounts{
            {Ours, accountParameters(Number)},
            {QStringLiteral("/org/freedesktop/Telepathy/Account/signal/signal/signal_22"),
             accountParameters(Number)},
        };

        QVERIFY(!ownAccount(accounts, Number));
    }

private:
    std::unique_ptr<TestBus> m_bus;
    std::unique_ptr<FakeMissionControl> m_missionControl;
};

QTEST_GUILESS_MAIN(TestAccountName)
#include "tst_accountname.moc"
