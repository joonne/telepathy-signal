#pragma once

#include <QDateTime>
#include <TelepathyQt/Constants>
#include <TelepathyQt/Types>

#include "backend.h"

#include <optional>

// Identifies a Signal message, as Signal does, by its sender and timestamp.
QString messageToken(const QString &sender, quint64 sentAt);

// The Telepathy message parts for a Signal message, in the shape commhistoryd
// logs: a header naming the sender and times, then a text/plain body.
Tp::MessagePartList incomingParts(const IncomingMessage &message, uint senderHandle,
                                  const QDateTime &receivedAt);

// The text of an outgoing message: its text/plain parts. Messages sends a
// header part first, then the body.
std::optional<QString> outgoingText(const Tp::MessagePartList &parts);

// A delivery report for the sent message with this token. It carries no
// delivery-echo: commhistoryd would store an echo as a second message.
Tp::MessagePartList deliveryReport(const QString &token, uint recipientHandle,
                                   const QString &recipientId, Tp::DeliveryStatus status);
