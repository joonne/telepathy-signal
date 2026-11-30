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

// The line that tells a chat's new disappearing timer, in seconds; 0 is off.
QString timerText(uint seconds);

// A silent message from the sender, telling of a change in the chat:
// commhistoryd stores it without a notification, and would drop a Notice.
Tp::MessagePartList noticeParts(const QString &token, uint senderHandle, const QString &senderId,
                                quint64 sentAt, const QString &text, const QDateTime &receivedAt);

// The text that tells of files we shared: the caption, then a line for each
// file, such as "[image] view.png".
QString sharedText(const QString &caption, const QList<SharedFile> &files);

// A message we sent ourselves, as MessageSent announces it. With the event
// that already holds it in the history, commhistoryd stores no second one.
Tp::MessagePartList sentParts(const QString &text, quint64 sentAt, std::optional<int> eventId);
