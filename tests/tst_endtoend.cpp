#include <QtTest>

#include <QTemporaryDir>

#include "presagebackend.h"

// telepathy-signal's C++ and the real Rust back end together, with a
// scripted Signal in place of Presage's connection (the back end built with
// its "scripted" feature reads the script beside the account's store).

// Ofcom's range for drama: a number that belongs to no one.
const QString Account = QStringLiteral("+447700900456");
const QString Peer = QStringLiteral("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a");
const QString PeerPni = QStringLiteral("PNI:7c8d9e0f-1a2b-4c3d-8e4f-5a6b7c8d9e0f");

class TestEndToEnd : public QObject
{
    Q_OBJECT

    QTemporaryDir m_data;

    QString accountFolder() const
    {
        return m_data.path() + QStringLiteral("/telepathy-signal/") + Account;
    }

    void write(const QString &name, const QByteArray &contents)
    {
        QVERIFY(QDir().mkpath(accountFolder()));
        QFile file(accountFolder() + QLatin1Char('/') + name);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(contents);
    }

private Q_SLOTS:
    void initTestCase() { qputenv("XDG_DATA_HOME", m_data.path().toUtf8()); }

    void init() { QDir(accountFolder()).removeRecursively(); }

    void aMessageArrivesFromItsSender()
    {
        write(QStringLiteral("script"),
              "message " + Peer.toUtf8() + " 1700000000001 hello there\n");
        PresageBackend backend(Account);
        QSignalSpy received(&backend, &Backend::messageReceived);

        backend.start();

        QVERIFY(received.wait(5000));
        const auto message = received.at(0).at(0).value<IncomingMessage>();
        QCOMPARE(message.sender, Peer);
        QCOMPARE(message.text, QStringLiteral("hello there"));
        QCOMPARE(message.sentAt, quint64(1700000000001));
    }

    // Release 42 dropped these: the back end names a linked person by the
    // phone number identity their chat began at.
    void aMessageFromALinkedPersonArrivesInTheChatBegunAtTheirPni()
    {
        write(QStringLiteral("links"), PeerPni.toUtf8() + " " + Peer.toUtf8() + "\n");
        write(QStringLiteral("script"),
              "message " + Peer.toUtf8() + " 1700000000002 found you\n");
        PresageBackend backend(Account);
        QSignalSpy received(&backend, &Backend::messageReceived);

        backend.start();

        QVERIFY(received.wait(5000));
        QCOMPARE(received.at(0).at(0).value<IncomingMessage>().sender, PeerPni);
    }
};

QTEST_GUILESS_MAIN(TestEndToEnd)
#include "tst_endtoend.moc"
