#pragma once

#include <QDateTime>
#include <TelepathyQt/Constants>
#include <TelepathyQt/Types>

#include "backend.h"

#include <optional>

// Identifies a Signal message, as Signal does, by its sender and timestamp.
QString messageToken(const QString &sender, quint64 sentAt);

// The token a message made under a linked ID has under the chat the link
// keeps; nothing for a token not made under that ID.
std::optional<QString> relinkedToken(const QString &token, const QString &id, const QString &chat);

// The Telepathy message parts for a Signal message, in the shape commhistoryd
// logs: a header naming the sender, the name they go by when known, and times,
// then a text/plain body.
Tp::MessagePartList incomingParts(const IncomingMessage &message, uint senderHandle,
                                  const QDateTime &receivedAt,
                                  const QString &senderNickname = QString());

// A file to go with a message: its name, MIME type and contents.
struct LoadedFile
{
    QString name;
    QString contentType;
    QByteArray content;
};

// The message's parts followed by a part for each file, as Telepathy's
// Messages interface has it: content-type, identifier and the bytes as
// content. commhistoryd keeps them with the message.
Tp::MessagePartList withFiles(Tp::MessagePartList parts, const QList<LoadedFile> &files);

// Our message sent on another of our devices, in the shape commhistoryd
// stores as ours: from the self handle, under the token our messages in the
// chat (the peer's, or the group's) have.
Tp::MessagePartList sentElsewhereParts(const IncomingMessage &message, uint selfHandle,
                                       const QString &selfId, const QDateTime &receivedAt);

// An edit of a Signal message, as Telepathy gives one: silent, superseding the
// message with the original's token, which commhistoryd edits in place.
// Our edit made on another device, superseding our message as it is named
// (see sentElsewhereParts), from us.
Tp::MessagePartList editedElsewhereParts(const IncomingMessage &edit, uint selfHandle,
                                         const QString &selfId, const QDateTime &receivedAt);

Tp::MessagePartList editParts(const IncomingMessage &edit, uint senderHandle,
                              const QDateTime &receivedAt, const QString &senderNickname);

// The text of an outgoing message: its text/plain parts. Messages sends a
// header part first, then the body.
std::optional<QString> outgoingText(const Tp::MessagePartList &parts);

// When the message our edit supersedes was sent, from its token in
// Telepathy's supersedes header; nothing for a message that is no edit, or a
// token not a Signal message's.
std::optional<quint64> supersededSentAt(const Tp::MessagePartList &parts);

// The token of our message deleted for everyone (x-delete); empty for a
// message that is no delete.
QString deletedToken(const Tp::MessagePartList &parts);

// When the message with this token was sent, if the token names it in this
// chat (ours are named by their chat); nothing otherwise.
std::optional<quint64> sentAtIn(const QString &token, const QString &chat);

// The message our reply quotes, from Messages' extension headers: by its
// token (x-reply-to), its sender's ID (x-reply-to-sender, none for our own
// message) and its text (x-reply-to-text). Nothing for a message that is no
// reply, or a token not a Signal message's.
std::optional<QuoteToSend> outgoingQuote(const Tp::MessagePartList &parts);

// Our reaction, from Messages' extension headers: the message reacted to by
// its token (x-reaction-to) and its sender's ID (x-reaction-to-sender, none
// for our own message), the emoji (x-reaction), and x-reaction-removed to
// take that emoji away. Nothing without the token or the emoji, or for a
// token not a Signal message's.
std::optional<ReactionToSend> outgoingReaction(const Tp::MessagePartList &parts);

// A delivery report for the sent message with this token. It carries no
// delivery-echo: commhistoryd would store an echo as a second message.
Tp::MessagePartList deliveryReport(const QString &token, uint recipientHandle,
                                   const QString &recipientId, Tp::DeliveryStatus status);

// The line that tells a chat's new disappearing timer, in seconds; 0 is off.
QString timerText(uint seconds);

// The header of a silent message from the sender, telling of a change in
// the chat; commhistoryd stores it without a notification.
Tp::MessagePart noticeHeader(const QString &token, uint senderHandle, const QString &senderId,
                             quint64 sentAt, const QDateTime &receivedAt);

// A silent message from the sender, telling of a change in the chat:
// commhistoryd stores it without a notification, and would drop a Notice.
Tp::MessagePartList noticeParts(const QString &token, uint senderHandle, const QString &senderId,
                                quint64 sentAt, const QString &text, const QDateTime &receivedAt);

// The text that tells of files we shared: the caption, then a line for each
// file, such as "[image] view.png".
QString sharedText(const QString &caption, const QList<SharedFile> &files);

// A reaction, naming in our extension headers the message reacted to
// by its token (x-reaction-to) and the emoji (x-reaction, empty when taken
// away): commhistoryd keeps the reaction on that message, and may tell of
// it in a line of its own. Telepathy's
// Messages interface has no reaction keys.
Tp::MessagePartList withReaction(Tp::MessagePartList parts, const QString &target,
                                 const QString &emoji);

// The tokens the history may keep the reacted message under, to try in
// order: a peer's message is under its author, ours under the chat.
QStringList reactionTargets(const Reaction &reaction);

// A message we sent ourselves, as MessageSent announces it. With the event
// that already holds it in the history, commhistoryd stores no second one.
Tp::MessagePartList sentParts(const QString &text, quint64 sentAt, std::optional<int> eventId);

// The MIME type of a profile picture: PNG by its signature, JPEG otherwise.
QString avatarType(const QByteArray &picture);
