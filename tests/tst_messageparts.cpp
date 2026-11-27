#include <QtTest>

#include <TelepathyQt/Constants>

#include "messageparts.h"

namespace {

const QString Alice = QStringLiteral("1d4a6a5e-0e2f-4c2b-9a51-6a0f7e1c2b3d");

IncomingMessage hello()
{
    IncomingMessage message;
    message.sender = Alice;
    message.sentAt = 1764250000123;
    message.text = QStringLiteral("hello");
    return message;
}

QVariant field(const Tp::MessagePart &part, const char *key)
{
    return part.value(QLatin1String(key)).variant();
}

} // namespace

class TestMessageParts : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void headerIdentifiesSenderAndTimes()
    {
        const Tp::MessagePartList parts =
            incomingParts(hello(), 7, QDateTime::fromMSecsSinceEpoch(1764250005000));

        const Tp::MessagePart header = parts.value(0);
        QCOMPARE(field(header, "message-sender").toUInt(), 7u);
        QCOMPARE(field(header, "message-sender-id").toString(), Alice);
        QCOMPARE(field(header, "message-sent").toLongLong(), 1764250000LL);
        QCOMPARE(field(header, "message-received").toLongLong(), 1764250005LL);
        QCOMPARE(field(header, "message-type").toUInt(), uint(Tp::ChannelTextMessageTypeNormal));
        QCOMPARE(field(header, "message-token").toString(),
                 Alice + QStringLiteral("/1764250000123"));
    }

    void bodyIsPlainText()
    {
        const Tp::MessagePartList parts =
            incomingParts(hello(), 7, QDateTime::fromMSecsSinceEpoch(1764250005000));

        QCOMPARE(parts.size(), 2);
        QCOMPARE(field(parts.at(1), "content-type").toString(), QStringLiteral("text/plain"));
        QCOMPARE(field(parts.at(1), "content").toString(), QStringLiteral("hello"));
    }

    void outgoingTextComesFromThePlainTextPart()
    {
        Tp::MessagePart header;
        header[QStringLiteral("x-commhistory-event-id")] = QDBusVariant(42);
        Tp::MessagePart body;
        body[QStringLiteral("content-type")] = QDBusVariant(QStringLiteral("text/plain"));
        body[QStringLiteral("content")] = QDBusVariant(QStringLiteral("reply"));

        QCOMPARE(outgoingText({header, body}), std::optional<QString>(QStringLiteral("reply")));
    }

    void outgoingWithoutPlainTextHasNoText()
    {
        Tp::MessagePart header;
        Tp::MessagePart image;
        image[QStringLiteral("content-type")] = QDBusVariant(QStringLiteral("image/jpeg"));

        QCOMPARE(outgoingText({header, image}), std::optional<QString>());
    }
};

QTEST_GUILESS_MAIN(TestMessageParts)
#include "tst_messageparts.moc"
