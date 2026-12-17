#pragma once

#include <QHash>
#include <QPair>
#include <QString>

#include <functional>

// Received messages waiting to be read. Messages marks them read in the
// history (commhistory) when the user opens the conversation; then their
// senders get a read receipt.
class ReadReceipts
{
public:
    using IsRead = std::function<bool(const QString &token)>;
    using Send = std::function<void(const QString &sender, quint64 sentAt)>;

    ReadReceipts(IsRead isRead, Send send);

    void received(const QString &token, const QString &sender, quint64 sentAt);
    // A link gives the messages made under the linked ID the chat's tokens.
    void relink(const QString &id, const QString &chat);
    // The user read the message on another device, which tells the sender.
    void readElsewhere(const QString &token);
    // Sends a read receipt for each waiting message the history has as read.
    void check();

private:
    IsRead m_isRead;
    Send m_send;
    QHash<QString, QPair<QString, quint64>> m_unread;
};
