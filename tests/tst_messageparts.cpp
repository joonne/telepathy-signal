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
    // Signal profile pictures are JPEG or PNG; the type goes with the picture.
    void avatarTypeComesFromThePicture()
    {
        QCOMPARE(avatarType(QByteArray("\x89PNG\r\n\x1a\n...", 11)), QStringLiteral("image/png"));
        QCOMPARE(avatarType(QByteArray("\xff\xd8\xff\xe0...", 7)), QStringLiteral("image/jpeg"));
    }

    void timerTextNamesTheLargestWholeUnit_data()
    {
        QTest::addColumn<uint>("seconds");
        QTest::addColumn<QString>("text");
        QTest::newRow("off") << 0u << QStringLiteral("Disappearing messages turned off");
        QTest::newRow("30 s") << 30u << QStringLiteral("Disappearing messages set to 30 seconds");
        QTest::newRow("5 min") << 300u << QStringLiteral("Disappearing messages set to 5 minutes");
        QTest::newRow("1 h") << 3600u << QStringLiteral("Disappearing messages set to 1 hour");
        QTest::newRow("8 h") << 28800u << QStringLiteral("Disappearing messages set to 8 hours");
        QTest::newRow("1 d") << 86400u << QStringLiteral("Disappearing messages set to 1 day");
        QTest::newRow("1 w") << 604800u << QStringLiteral("Disappearing messages set to 1 week");
        QTest::newRow("4 w") << 2419200u << QStringLiteral("Disappearing messages set to 4 weeks");
        QTest::newRow("90 s") << 90u << QStringLiteral("Disappearing messages set to 90 seconds");
    }

    void timerTextNamesTheLargestWholeUnit()
    {
        QFETCH(uint, seconds);
        QFETCH(QString, text);

        QCOMPARE(timerText(seconds), text);
    }

    // commhistoryd stores a silent message without notifying; it would drop
    // a Notice.
    void noticeIsASilentMessageFromTheSender()
    {
        const Tp::MessagePartList parts =
            noticeParts(QStringLiteral("peer/1"), 7, QStringLiteral("peer"), 1700000000123,
                        QStringLiteral("Disappearing messages turned off"),
                        QDateTime::fromMSecsSinceEpoch(1700000001000));

        QCOMPARE(parts.size(), 2);
        QCOMPARE(parts[0].value(QStringLiteral("silent")).variant(), QVariant(true));
        QCOMPARE(parts[0].value(QStringLiteral("message-sender")).variant().toUInt(), 7u);
        QCOMPARE(parts[0].value(QStringLiteral("message-token")).variant(), QVariant(QStringLiteral("peer/1")));
        QCOMPARE(parts[0].value(QStringLiteral("message-type")).variant().toUInt(),
                 uint(Tp::ChannelTextMessageTypeNormal));
        QCOMPARE(parts[1].value(QStringLiteral("content")).variant(),
                 QVariant(QStringLiteral("Disappearing messages turned off")));
    }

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

    // The name the sender goes by, for views to show beside a group message
    void headerNamesTheSender()
    {
        const Tp::MessagePartList parts = incomingParts(
            hello(), 7, QDateTime::fromMSecsSinceEpoch(1764250005000), QStringLiteral("Alice"));

        QCOMPARE(field(parts.value(0), "sender-nickname").toString(), QStringLiteral("Alice"));
    }

    // A reply names what it quotes, for the UI to draw: the quoted message's
    // token, its author and its text.
    void aReplyNamesWhatItQuotes()
    {
        IncomingMessage reply = hello();
        reply.quote = IncomingQuote{Alice, 1764249999000, QStringLiteral("Lunch?")};

        const Tp::MessagePart header =
            incomingParts(reply, 7, QDateTime::fromMSecsSinceEpoch(1764250005000)).value(0);

        QCOMPARE(field(header, "x-reply-to").toString(), Alice + QStringLiteral("/1764249999000"));
        QCOMPARE(field(header, "x-reply-to-sender").toString(), Alice);
        QCOMPARE(field(header, "x-reply-to-text").toString(), QStringLiteral("Lunch?"));
        QVERIFY(!incomingParts(hello(), 7, QDateTime()).value(0).contains(QStringLiteral("x-reply-to")));
    }

    // Our message is known by its chat, as we sent it there; no sender names
    // it ours.
    void aReplyToUsNamesOurMessageByItsChat()
    {
        IncomingMessage reply = hello();
        reply.quote = IncomingQuote{QString(), 1764249999000, QStringLiteral("Coffee?")};
        IncomingMessage inGroup = reply;
        inGroup.group = QStringLiteral("group");

        const Tp::MessagePart header = incomingParts(reply, 7, QDateTime()).value(0);
        QCOMPARE(field(header, "x-reply-to").toString(), Alice + QStringLiteral("/1764249999000"));
        QVERIFY(!header.contains(QStringLiteral("x-reply-to-sender")));
        QCOMPARE(field(incomingParts(inGroup, 7, QDateTime()).value(0), "x-reply-to").toString(),
                 QStringLiteral("group/1764249999000"));
    }

    // An edit, in the shape Telepathy gives one: silent, superseding the
    // message with the same token, which commhistoryd edits in place.
    void anEditSupersedesTheOriginalSilently()
    {
        const Tp::MessagePartList parts =
            editParts(hello(), 7, QDateTime::fromMSecsSinceEpoch(1764250005000), QString());

        const QString token = Alice + QStringLiteral("/1764250000123");
        QCOMPARE(field(parts.value(0), "supersedes").toString(), token);
        QCOMPARE(field(parts.value(0), "message-token").toString(), token);
        QCOMPARE(field(parts.value(0), "silent").toBool(), true);
        QCOMPARE(field(parts.value(1), "content").toString(), QStringLiteral("hello"));
    }

    // Our edit made on another device supersedes our message, named by its
    // chat (the peer, or the group) as our messages are, from us.
    void anEditMadeElsewhereSupersedesOurMessage()
    {
        const Tp::MessagePartList parts = editedElsewhereParts(
            hello(), 1, QStringLiteral("me"), QDateTime::fromMSecsSinceEpoch(1764250005000));

        const QString token = Alice + QStringLiteral("/1764250000123");
        QCOMPARE(field(parts.value(0), "supersedes").toString(), token);
        QCOMPARE(field(parts.value(0), "message-token").toString(), token);
        QCOMPARE(field(parts.value(0), "message-sender").toUInt(), 1u);
        QCOMPARE(field(parts.value(0), "message-sender-id").toString(), QStringLiteral("me"));
        QCOMPARE(field(parts.value(0), "silent").toBool(), true);

        IncomingMessage inGroup = hello();
        inGroup.group = QStringLiteral("group");
        QCOMPARE(field(editedElsewhereParts(inGroup, 1, QStringLiteral("me"),
                                            QDateTime::fromMSecsSinceEpoch(1764250005000))
                           .value(0),
                       "supersedes")
                     .toString(),
                 QStringLiteral("group/1764250000123"));
    }

    // A file goes with its message as Telepathy's Messages interface has it:
    // a part with its type, its name as the identifier and its bytes.
    void aFileIsAPartAfterTheText()
    {
        const Tp::MessagePartList parts =
            withFiles(incomingParts(hello(), 7, QDateTime::fromMSecsSinceEpoch(1764250005000)),
                      {LoadedFile{QStringLiteral("view.jpg"), QStringLiteral("image/jpeg"),
                                  QByteArray("jpeg")}});

        QCOMPARE(parts.size(), 3);
        QCOMPARE(field(parts.at(2), "content-type").toString(), QStringLiteral("image/jpeg"));
        QCOMPARE(field(parts.at(2), "identifier").toString(), QStringLiteral("view.jpg"));
        QCOMPARE(field(parts.at(2), "content").toByteArray(), QByteArray("jpeg"));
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

    // A reply names the message it quotes by its token, its sender (none
    // for ours) and its text.
    void anOutgoingReplyQuotesItsMessage()
    {
        Tp::MessagePart header;
        header[QStringLiteral("x-reply-to")] = QDBusVariant(QStringLiteral("group-id/1700000000001"));
        header[QStringLiteral("x-reply-to-sender")] = QDBusVariant(QStringLiteral("peer-aci"));
        header[QStringLiteral("x-reply-to-text")] = QDBusVariant(QStringLiteral("Lunch?"));

        const std::optional<QuoteToSend> quote = outgoingQuote({header});

        QVERIFY(quote.has_value());
        QCOMPARE(quote->author, QStringLiteral("peer-aci"));
        QCOMPARE(quote->sentAt, quint64(1700000000001));
        QCOMPARE(quote->text, QStringLiteral("Lunch?"));
    }

    void otherMessagesQuoteNothing()
    {
        Tp::MessagePart header;
        header[QStringLiteral("x-commhistory-event-id")] = QDBusVariant(42);
        Tp::MessagePart badToken;
        badToken[QStringLiteral("x-reply-to")] = QDBusVariant(QStringLiteral("peer/soon"));

        QVERIFY(!outgoingQuote({header}));
        QVERIFY(!outgoingQuote({badToken}));
        QVERIFY(!outgoingQuote({}));
    }

    // An edit supersedes our message, by its token (Telepathy's own header).
    void anOutgoingEditNamesTheMessageItSupersedes()
    {
        Tp::MessagePart header;
        header[QStringLiteral("supersedes")] = QDBusVariant(QStringLiteral("peer/1700000000001"));
        Tp::MessagePart other;
        other[QStringLiteral("x-commhistory-event-id")] = QDBusVariant(42);

        QCOMPARE(supersededSentAt({header}), std::optional<quint64>(1700000000001));
        QCOMPARE(supersededSentAt({other}), std::optional<quint64>());
        QCOMPARE(supersededSentAt({}), std::optional<quint64>());
    }

    // Messages names the reacted message by its token and its sender.
    void anOutgoingReactionNamesItsMessage()
    {
        Tp::MessagePart header;
        header[QStringLiteral("x-reaction-to")] =
            QDBusVariant(QStringLiteral("group-id/1700000000001"));
        header[QStringLiteral("x-reaction-to-sender")] = QDBusVariant(QStringLiteral("peer-aci"));
        header[QStringLiteral("x-reaction")] = QDBusVariant(QStringLiteral("👍"));

        const std::optional<ReactionToSend> reaction = outgoingReaction({header});

        QVERIFY(reaction.has_value());
        QCOMPARE(reaction->emoji, QStringLiteral("👍"));
        QCOMPARE(reaction->remove, false);
        QCOMPARE(reaction->targetAuthor, QStringLiteral("peer-aci"));
        QCOMPARE(reaction->targetSentAt, quint64(1700000000001));
    }

    // Signal takes a reaction away by the emoji taken away.
    void anOutgoingReactionCanBeTakenAway()
    {
        Tp::MessagePart header;
        header[QStringLiteral("x-reaction-to")] = QDBusVariant(QStringLiteral("peer/5"));
        header[QStringLiteral("x-reaction-to-sender")] = QDBusVariant(QStringLiteral("peer"));
        header[QStringLiteral("x-reaction")] = QDBusVariant(QStringLiteral("👍"));
        header[QStringLiteral("x-reaction-removed")] = QDBusVariant(true);

        QCOMPARE(outgoingReaction({header})->remove, true);
    }

    // Our own message has no sender here: the reaction names none.
    void aReactionToOurMessageNamesNoSender()
    {
        Tp::MessagePart header;
        header[QStringLiteral("x-reaction-to")] = QDBusVariant(QStringLiteral("peer/5"));
        header[QStringLiteral("x-reaction")] = QDBusVariant(QStringLiteral("👍"));

        const std::optional<ReactionToSend> reaction = outgoingReaction({header});

        QVERIFY(reaction.has_value());
        QCOMPARE(reaction->targetAuthor, QString());
    }

    void aReactionNeedsItsMessageAndAnEmoji()
    {
        Tp::MessagePart whole;
        whole[QStringLiteral("x-reaction-to")] = QDBusVariant(QStringLiteral("peer/5"));
        whole[QStringLiteral("x-reaction-to-sender")] = QDBusVariant(QStringLiteral("peer"));
        whole[QStringLiteral("x-reaction")] = QDBusVariant(QStringLiteral("👍"));
        for (const QString &key : {QStringLiteral("x-reaction-to"), QStringLiteral("x-reaction")}) {
            Tp::MessagePart header = whole;
            header.remove(key);
            QVERIFY2(!outgoingReaction({header}), qPrintable(key));
        }
        Tp::MessagePart badToken = whole;
        badToken[QStringLiteral("x-reaction-to")] = QDBusVariant(QStringLiteral("peer/soon"));
        QVERIFY(!outgoingReaction({badToken}));
        QVERIFY(!outgoingReaction({}));
    }

    void outgoingWithoutPlainTextHasNoText()
    {
        Tp::MessagePart header;
        Tp::MessagePart image;
        image[QStringLiteral("content-type")] = QDBusVariant(QStringLiteral("image/jpeg"));

        QCOMPARE(outgoingText({header, image}), std::optional<QString>());
    }

    // A sent message already in the history carries its event, so that
    // commhistoryd updates that event rather than storing a second one.
    void sentMessageNamesItsHistoryEvent()
    {
        const Tp::MessagePartList parts = sentParts(QStringLiteral("[image] view.png"), 1700000000123, 42);

        QCOMPARE(parts.size(), 2);
        QCOMPARE(parts[0].value(QStringLiteral("x-commhistory-event-id")).variant(), QVariant(42));
        QCOMPARE(parts[0].value(QStringLiteral("message-sent")).variant(), QVariant(qint64(1700000000)));
        QCOMPARE(parts[1].value(QStringLiteral("content")).variant(),
                 QVariant(QStringLiteral("[image] view.png")));
    }

    void sentMessageWithoutAnEventHasNoEventHeader()
    {
        const Tp::MessagePartList parts = sentParts(QStringLiteral("hi"), 1700000000123, std::nullopt);

        QVERIFY(!parts[0].contains(QStringLiteral("x-commhistory-event-id")));
    }

    // The history keeps a peer's message under its author, and ours under
    // the chat we sent it to.
    // A link keeps a person's chat under one ID: tokens made under the
    // other become the chat's; others stay.
    void aLinkedIdsTokenBecomesTheChats()
    {
        QCOMPARE(relinkedToken(QStringLiteral("aci/7"), QStringLiteral("aci"), QStringLiteral("PNI:x")),
                 std::optional<QString>(QStringLiteral("PNI:x/7")));
        QCOMPARE(relinkedToken(QStringLiteral("other/7"), QStringLiteral("aci"), QStringLiteral("PNI:x")),
                 std::optional<QString>());
        QCOMPARE(relinkedToken(QStringLiteral("acid/7"), QStringLiteral("aci"), QStringLiteral("PNI:x")),
                 std::optional<QString>());
    }

    void aReactionsTargetIsLookedUpAsTheirsThenOurs()
    {
        Reaction toOurs;
        toOurs.sender = QStringLiteral("peer");
        toOurs.targetAuthor = QStringLiteral("me");
        toOurs.targetSentAt = 7;
        Reaction inGroup = toOurs;
        inGroup.group = QStringLiteral("group");
        Reaction toTheirOwn = toOurs;
        toTheirOwn.targetAuthor = QStringLiteral("peer");

        QCOMPARE(reactionTargets(toOurs), (QStringList{QStringLiteral("me/7"), QStringLiteral("peer/7")}));
        QCOMPARE(reactionTargets(inGroup), (QStringList{QStringLiteral("me/7"), QStringLiteral("group/7")}));
        QCOMPARE(reactionTargets(toTheirOwn), QStringList{QStringLiteral("peer/7")});
    }
};

QTEST_GUILESS_MAIN(TestMessageParts)
#include "tst_messageparts.moc"
