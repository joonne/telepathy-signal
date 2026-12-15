#pragma once

#include <QObject>
#include <QString>

#include <functional>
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

    // The text of the message with this token, if the history has it.
    std::optional<QString> text(const QString &token);

    // Moves the messages of the one-to-one conversation with a linked ID
    // into the conversation with the chat it is kept under (made if there is
    // none), and removes the linked ID's. True when nothing is left to move.
    bool mergeChat(const QString &account, const QString &id, const QString &chat);
};

// Gives the account's messages made under a linked ID, from the person or to
// them, the tokens they have under the chat the link keeps, as messages to
// and from the chat have. The history finds them by the person's IDs once it
// has looked them up in the contacts, so this ends later, in context: done
// tells whether every one was changed.
void relinkTokens(const QString &account, const QString &id, const QString &chat,
                  QObject *context, std::function<void(bool)> done);
