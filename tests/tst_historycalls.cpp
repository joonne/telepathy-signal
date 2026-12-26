#include <QtTest>

#include "historycalls.h"

class TestHistoryCalls : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    // commhistoryd owns the history: it removes our account's message.
    void aDeleteAsksCommhistorydForTheAccountsMessage()
    {
        const QDBusMessage call = deleteMessageCall(
            QStringLiteral("/org/freedesktop/Telepathy/Account/signal/signal/a"),
            QStringLiteral("peer/1700000000002"));

        QCOMPARE(call.service(), QStringLiteral("org.nemomobile.CommHistory"));
        QCOMPARE(call.path(), QStringLiteral("/io/github/sailfish_telepathy/History"));
        QCOMPARE(call.interface(), QStringLiteral("io.github.sailfish_telepathy.History"));
        QCOMPARE(call.member(), QStringLiteral("DeleteMessage"));
        QCOMPARE(call.arguments(),
                 (QVariantList{QStringLiteral("/org/freedesktop/Telepathy/Account/signal/signal/a"),
                               QStringLiteral("peer/1700000000002")}));
    }

    // A disappearing message is kept for later until commhistoryd says it
    // is gone; no answer, or an error, is no.
    void onlyATrueReplyMeansDeleted()
    {
        const QDBusMessage call = deleteMessageCall(QStringLiteral("/a"), QStringLiteral("t"));

        QVERIFY(deleted(call.createReply(QVariantList{true})));
        QVERIFY(!deleted(call.createReply(QVariantList{false})));
        QVERIFY(!deleted(call.createErrorReply(QDBusError::NoReply, QStringLiteral("timeout"))));
        QVERIFY(!deleted(QDBusMessage()));
    }
};

QTEST_GUILESS_MAIN(TestHistoryCalls)
#include "tst_historycalls.moc"
