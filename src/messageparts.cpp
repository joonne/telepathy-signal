#include "messageparts.h"

#include <TelepathyQt/Constants>

QString messageToken(const QString &sender, quint64 sentAt)
{
    return sender + QLatin1Char('/') + QString::number(sentAt);
}

std::optional<QString> relinkedToken(const QString &token, const QString &id, const QString &chat)
{
    const QString prefix = id + QLatin1Char('/');
    if (!token.startsWith(prefix))
        return std::nullopt;
    return chat + QLatin1Char('/') + token.mid(prefix.size());
}

Tp::MessagePartList incomingParts(const IncomingMessage &message, uint senderHandle,
                                  const QDateTime &receivedAt, const QString &senderNickname)
{
    Tp::MessagePart header;
    header[QStringLiteral("message-token")] =
        QDBusVariant(messageToken(message.sender, message.sentAt));
    header[QStringLiteral("message-sender")] = QDBusVariant(senderHandle);
    header[QStringLiteral("message-sender-id")] = QDBusVariant(message.sender);
    if (!senderNickname.isEmpty())
        header[QStringLiteral("sender-nickname")] = QDBusVariant(senderNickname);
    header[QStringLiteral("message-sent")] = QDBusVariant(qint64(message.sentAt / 1000));
    header[QStringLiteral("message-received")] =
        QDBusVariant(qint64(receivedAt.toMSecsSinceEpoch() / 1000));
    header[QStringLiteral("message-type")] = QDBusVariant(uint(Tp::ChannelTextMessageTypeNormal));
    if (message.quote) {
        // Ours is known by its chat, as we sent it there; theirs by its author.
        const QString chat = message.group.isEmpty() ? message.sender : message.group;
        const QString author = message.quote->author;
        header[QStringLiteral("x-reply-to")] =
            QDBusVariant(messageToken(author.isEmpty() ? chat : author, message.quote->sentAt));
        if (!author.isEmpty())
            header[QStringLiteral("x-reply-to-sender")] = QDBusVariant(author);
        header[QStringLiteral("x-reply-to-text")] = QDBusVariant(message.quote->text);
    }

    Tp::MessagePart body;
    body[QStringLiteral("content-type")] = QDBusVariant(QStringLiteral("text/plain"));
    body[QStringLiteral("content")] = QDBusVariant(message.text);

    return {header, body};
}

Tp::MessagePartList withFiles(Tp::MessagePartList parts, const QList<LoadedFile> &files)
{
    for (const LoadedFile &file : files) {
        Tp::MessagePart part;
        part[QStringLiteral("content-type")] = QDBusVariant(file.contentType);
        part[QStringLiteral("identifier")] = QDBusVariant(file.name);
        part[QStringLiteral("content")] = QDBusVariant(file.content);
        parts << part;
    }
    return parts;
}

Tp::MessagePartList sentElsewhereParts(const IncomingMessage &message, uint selfHandle,
                                       const QString &selfId, const QDateTime &receivedAt)
{
    Tp::MessagePartList parts = incomingParts(message, selfHandle, receivedAt);
    const QString chat = message.group.isEmpty() ? message.sender : message.group;
    parts[0][QStringLiteral("message-token")] = QDBusVariant(messageToken(chat, message.sentAt));
    parts[0][QStringLiteral("message-sender-id")] = QDBusVariant(selfId);
    return parts;
}

Tp::MessagePartList editedElsewhereParts(const IncomingMessage &edit, uint selfHandle,
                                         const QString &selfId, const QDateTime &receivedAt)
{
    Tp::MessagePartList parts = sentElsewhereParts(edit, selfHandle, selfId, receivedAt);
    parts[0][QStringLiteral("supersedes")] = parts[0].value(QStringLiteral("message-token"));
    parts[0][QStringLiteral("silent")] = QDBusVariant(true);
    return parts;
}

Tp::MessagePartList editParts(const IncomingMessage &edit, uint senderHandle,
                              const QDateTime &receivedAt, const QString &senderNickname)
{
    Tp::MessagePartList parts = incomingParts(edit, senderHandle, receivedAt, senderNickname);
    parts[0][QStringLiteral("supersedes")] = QDBusVariant(messageToken(edit.sender, edit.sentAt));
    parts[0][QStringLiteral("silent")] = QDBusVariant(true);
    return parts;
}

std::optional<QString> outgoingText(const Tp::MessagePartList &parts)
{
    QStringList texts;
    for (const Tp::MessagePart &part : parts) {
        if (part.value(QStringLiteral("content-type")).variant().toString()
            == QLatin1String("text/plain"))
            texts << part.value(QStringLiteral("content")).variant().toString();
    }
    if (texts.isEmpty())
        return std::nullopt;
    return texts.join(QLatin1Char('\n'));
}

namespace {
// When the message with this token was sent; nothing for a token not a
// Signal message's.
std::optional<quint64> sentAtOf(const QString &token)
{
    bool valid = false;
    const quint64 sentAt = token.section(QLatin1Char('/'), -1).toULongLong(&valid);
    if (!valid || !token.contains(QLatin1Char('/')))
        return std::nullopt;
    return sentAt;
}
}

std::optional<quint64> supersededSentAt(const Tp::MessagePartList &parts)
{
    if (parts.isEmpty())
        return std::nullopt;
    return sentAtOf(parts.first().value(QStringLiteral("supersedes")).variant().toString());
}

QString deletedToken(const Tp::MessagePartList &parts)
{
    if (parts.isEmpty())
        return QString();
    return parts.first().value(QStringLiteral("x-delete")).variant().toString();
}

std::optional<quint64> sentAtIn(const QString &token, const QString &chat)
{
    const std::optional<quint64> sentAt = sentAtOf(token);
    if (!sentAt || token != messageToken(chat, *sentAt))
        return std::nullopt;
    return sentAt;
}

std::optional<QuoteToSend> outgoingQuote(const Tp::MessagePartList &parts)
{
    if (parts.isEmpty())
        return std::nullopt;
    const Tp::MessagePart &header = parts.first();
    const std::optional<quint64> sentAt =
        sentAtOf(header.value(QStringLiteral("x-reply-to")).variant().toString());
    if (!sentAt)
        return std::nullopt;
    QuoteToSend quote;
    quote.author = header.value(QStringLiteral("x-reply-to-sender")).variant().toString();
    quote.sentAt = *sentAt;
    quote.text = header.value(QStringLiteral("x-reply-to-text")).variant().toString();
    return quote;
}

std::optional<ReactionToSend> outgoingReaction(const Tp::MessagePartList &parts)
{
    if (parts.isEmpty())
        return std::nullopt;
    const Tp::MessagePart &header = parts.first();
    const QString target = header.value(QStringLiteral("x-reaction-to")).variant().toString();
    ReactionToSend reaction;
    reaction.targetAuthor =
        header.value(QStringLiteral("x-reaction-to-sender")).variant().toString();
    reaction.emoji = header.value(QStringLiteral("x-reaction")).variant().toString();
    reaction.remove = header.value(QStringLiteral("x-reaction-removed")).variant().toBool();
    const std::optional<quint64> sentAt = sentAtOf(target);
    if (!sentAt || reaction.emoji.isEmpty())
        return std::nullopt;
    reaction.targetSentAt = *sentAt;
    return reaction;
}

Tp::MessagePartList deliveryReport(const QString &token, uint recipientHandle,
                                   const QString &recipientId, Tp::DeliveryStatus status)
{
    Tp::MessagePart header;
    header[QStringLiteral("message-type")] =
        QDBusVariant(uint(Tp::ChannelTextMessageTypeDeliveryReport));
    header[QStringLiteral("message-sender")] = QDBusVariant(recipientHandle);
    header[QStringLiteral("message-sender-id")] = QDBusVariant(recipientId);
    header[QStringLiteral("delivery-status")] = QDBusVariant(uint(status));
    header[QStringLiteral("delivery-token")] = QDBusVariant(token);
    return {header};
}

QString timerText(uint seconds)
{
    if (seconds == 0)
        return QStringLiteral("Disappearing messages turned off");
    struct Unit
    {
        uint seconds;
        const char *one;
        const char *many;
    };
    static const Unit units[] = {{604800, "week", "weeks"}, {86400, "day", "days"},
                                 {3600, "hour", "hours"},   {60, "minute", "minutes"},
                                 {1, "second", "seconds"}};
    for (const Unit &unit : units) {
        if (seconds % unit.seconds != 0)
            continue;
        const uint count = seconds / unit.seconds;
        return QStringLiteral("Disappearing messages set to %1 %2")
            .arg(count)
            .arg(QLatin1String(count == 1 ? unit.one : unit.many));
    }
    return QString();
}

Tp::MessagePart noticeHeader(const QString &token, uint senderHandle, const QString &senderId,
                             quint64 sentAt, const QDateTime &receivedAt)
{
    Tp::MessagePart header;
    header[QStringLiteral("message-token")] = QDBusVariant(token);
    header[QStringLiteral("message-sender")] = QDBusVariant(senderHandle);
    header[QStringLiteral("message-sender-id")] = QDBusVariant(senderId);
    header[QStringLiteral("message-sent")] = QDBusVariant(qint64(sentAt / 1000));
    header[QStringLiteral("message-received")] =
        QDBusVariant(qint64(receivedAt.toMSecsSinceEpoch() / 1000));
    header[QStringLiteral("message-type")] = QDBusVariant(uint(Tp::ChannelTextMessageTypeNormal));
    header[QStringLiteral("silent")] = QDBusVariant(true);
    return header;
}

Tp::MessagePartList noticeParts(const QString &token, uint senderHandle, const QString &senderId,
                                quint64 sentAt, const QString &text, const QDateTime &receivedAt)
{
    Tp::MessagePart body;
    body[QStringLiteral("content-type")] = QDBusVariant(QStringLiteral("text/plain"));
    body[QStringLiteral("content")] = QDBusVariant(text);
    return {noticeHeader(token, senderHandle, senderId, sentAt, receivedAt), body};
}

QString sharedText(const QString &caption, const QList<SharedFile> &files)
{
    QStringList lines;
    if (!caption.isEmpty())
        lines << caption;
    for (const SharedFile &file : files) {
        const QString kind = file.contentType.startsWith(QLatin1String("image/")) ? QStringLiteral("[image]")
            : file.contentType.startsWith(QLatin1String("video/"))               ? QStringLiteral("[video]")
            : file.contentType.startsWith(QLatin1String("audio/"))               ? QStringLiteral("[audio]")
                                                                                  : QStringLiteral("[file]");
        lines << (file.fileName.isEmpty() ? kind : kind + QLatin1Char(' ') + file.fileName);
    }
    return lines.join(QLatin1Char('\n'));
}

Tp::MessagePartList withReaction(Tp::MessagePartList parts, const QString &target,
                                 const QString &emoji)
{
    parts[0][QStringLiteral("x-reaction-to")] = QDBusVariant(target);
    parts[0][QStringLiteral("x-reaction")] = QDBusVariant(emoji);
    return parts;
}

QStringList reactionTargets(const Reaction &reaction)
{
    const QString chat = reaction.group.isEmpty() ? reaction.sender : reaction.group;
    QStringList tokens{messageToken(reaction.targetAuthor, reaction.targetSentAt)};
    if (chat != reaction.targetAuthor)
        tokens << messageToken(chat, reaction.targetSentAt);
    return tokens;
}

Tp::MessagePartList sentParts(const QString &text, quint64 sentAt, std::optional<int> eventId)
{
    Tp::MessagePart header;
    header[QStringLiteral("message-sent")] = QDBusVariant(qint64(sentAt / 1000));
    header[QStringLiteral("message-type")] = QDBusVariant(uint(Tp::ChannelTextMessageTypeNormal));
    if (eventId)
        header[QStringLiteral("x-commhistory-event-id")] = QDBusVariant(*eventId);

    Tp::MessagePart body;
    body[QStringLiteral("content-type")] = QDBusVariant(QStringLiteral("text/plain"));
    body[QStringLiteral("content")] = QDBusVariant(text);
    return {header, body};
}

QString avatarType(const QByteArray &picture)
{
    return picture.startsWith(QByteArray("\x89PNG\r\n\x1a\n", 8)) ? QStringLiteral("image/png")
                                                                   : QStringLiteral("image/jpeg");
}
