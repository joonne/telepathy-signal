#pragma once

#include <QString>

#include <optional>

// A message we sent from outside Messages, such as shared files.
struct SentMessage
{
    QString account; // the Telepathy account's object path
    QString chat;    // the peer's ACI or the group's ID
    QString text;
    quint64 sentAt = 0; // milliseconds since the epoch
    QString token;
};

// Writes messages to the conversation history (commhistory), which tells
// Messages.
class HistoryWriter
{
public:
    // Stores a sent message in the chat's conversation. The event's ID, or
    // nothing when the history has no conversation with the chat.
    std::optional<int> storeSent(const SentMessage &sent);

    // Gives the message with this token new text, as its sender edited it.
    // False when the history has no such message.
    bool replaceText(const QString &token, const QString &text);

    // The text of the message with this token, if the history has it.
    std::optional<QString> text(const QString &token);

    // Gives the group its conversation, as commhistoryd makes a room's, so
    // that Messages opens it as a group before anyone writes there. True
    // when the history has it.
    bool ensureRoom(const QString &account, const QString &group, const QString &title);

    // Moves the messages of the one-to-one conversation with a linked ID
    // into the conversation with the chat it is kept under (made if there is
    // none), and removes the linked ID's. True when nothing is left to move.
    bool mergeChat(const QString &account, const QString &id, const QString &chat);
};
