#include "messageparts.h"

#include <TelepathyQt/Constants>

Tp::MessagePartList incomingParts(const IncomingMessage &message, uint senderHandle,
                                  const QDateTime &receivedAt)
{
    Tp::MessagePart header;
    header[QStringLiteral("message-token")] =
        QDBusVariant(message.sender + QLatin1Char('/') + QString::number(message.sentAt));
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
