#include "messageparts.h"

#include <TelepathyQt/Constants>

QString messageToken(const QString &sender, quint64 sentAt)
{
    return sender + QLatin1Char('/') + QString::number(sentAt);
}

Tp::MessagePartList incomingParts(const IncomingMessage &message, uint senderHandle,
                                  const QDateTime &receivedAt)
{
    Tp::MessagePart header;
    header[QStringLiteral("message-token")] =
        QDBusVariant(messageToken(message.sender, message.sentAt));
    header[QStringLiteral("message-sender")] = QDBusVariant(senderHandle);
    header[QStringLiteral("message-sender-id")] = QDBusVariant(message.sender);
    header[QStringLiteral("message-sent")] = QDBusVariant(qint64(message.sentAt / 1000));
    header[QStringLiteral("message-received")] =
        QDBusVariant(qint64(receivedAt.toMSecsSinceEpoch() / 1000));
    header[QStringLiteral("message-type")] = QDBusVariant(uint(Tp::ChannelTextMessageTypeNormal));

    Tp::MessagePart body;
    body[QStringLiteral("content-type")] = QDBusVariant(QStringLiteral("text/plain"));
    body[QStringLiteral("content")] = QDBusVariant(message.text);

    return {header, body};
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
