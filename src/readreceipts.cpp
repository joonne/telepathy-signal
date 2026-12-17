#include "readreceipts.h"

#include <utility>

#include "messageparts.h"

ReadReceipts::ReadReceipts(IsRead isRead, Send send)
    : m_isRead(std::move(isRead))
    , m_send(std::move(send))
{
}

void ReadReceipts::received(const QString &token, const QString &sender, quint64 sentAt)
{
    m_unread.insert(token, qMakePair(sender, sentAt));
}

void ReadReceipts::relink(const QString &id, const QString &chat)
{
    QHash<QString, QPair<QString, quint64>> unread;
    for (auto it = m_unread.cbegin(); it != m_unread.cend(); ++it)
        unread.insert(relinkedToken(it.key(), id, chat).value_or(it.key()), it.value());
    m_unread = unread;
}

void ReadReceipts::readElsewhere(const QString &token)
{
    m_unread.remove(token);
}

void ReadReceipts::check()
{
    for (auto it = m_unread.begin(); it != m_unread.end();) {
        if (m_isRead(it.key())) {
            m_send(it.value().first, it.value().second);
            it = m_unread.erase(it);
        } else {
            ++it;
        }
    }
}
