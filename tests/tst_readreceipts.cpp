#include <QtTest>

#include <QSet>

#include "readreceipts.h"

namespace {

const QString Alice = QStringLiteral("1d4a6a5e-0e2f-4c2b-9a51-6a0f7e1c2b3d");

QString token(quint64 sentAt)
{
    return Alice + QLatin1Char('/') + QString::number(sentAt);
}

} // namespace

class TestReadReceipts : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void init()
    {
        m_read.clear();
        m_sent.clear();
    }

    // Messages marks a conversation read when the user opens it: only then
    // does the sender see the message read.
    void aMessageReadInTheHistoryGetsAReadReceipt()
    {
        ReadReceipts receipts = make();
        receipts.received(token(1), Alice, 1);
        receipts.received(token(2), Alice, 2);
        receipts.check();
        QVERIFY(m_sent.isEmpty());

        m_read << token(1);
        receipts.check();

        QCOMPARE(m_sent, (QList<QPair<QString, quint64>>{qMakePair(Alice, quint64(1))}));
    }

    // A link gives a waiting message the chat's token, which the history
    // marks read; the receipt still goes to its sender.
    void aLinkedIdsMessageIsReadByTheChatsToken()
    {
        const QString chat = QStringLiteral("PNI:5c7f9a0b-3d2e-4f6a-9b8c-0d1e2f3a4b5c");
        ReadReceipts receipts = make();
        receipts.received(token(1), Alice, 1);

        receipts.relink(Alice, chat);
        m_read << chat + QStringLiteral("/1");
        receipts.check();

        QCOMPARE(m_sent, (QList<QPair<QString, quint64>>{qMakePair(Alice, quint64(1))}));
    }

    // The device the user read it on tells the sender; the phone does not
    // tell them again once the history has it read.
    void aMessageReadOnAnotherDeviceGetsNoReceiptFromHere()
    {
        ReadReceipts receipts = make();
        receipts.received(token(1), Alice, 1);
        receipts.received(token(2), Alice, 2);

        receipts.readElsewhere(token(1));
        m_read << token(1) << token(2);
        receipts.check();

        QCOMPARE(m_sent, (QList<QPair<QString, quint64>>{qMakePair(Alice, quint64(2))}));
    }

private:
    ReadReceipts make()
    {
        return ReadReceipts(
            [this](const QString &message) { return m_read.contains(message); },
            [this](const QString &sender, quint64 sentAt) { m_sent << qMakePair(sender, sentAt); });
    }

    QSet<QString> m_read;
    QList<QPair<QString, quint64>> m_sent;
};

QTEST_GUILESS_MAIN(TestReadReceipts)
#include "tst_readreceipts.moc"
