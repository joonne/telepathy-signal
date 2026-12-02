#include "readreceipts.h"

#include <utility>

ReadReceipts::ReadReceipts(IsRead isRead, Send send)
    : m_isRead(std::move(isRead))
    , m_send(std::move(send))
{
}

void ReadReceipts::received(const QString &token, const QString &sender, quint64 sentAt)
{
    m_unread.insert(token, qMakePair(sender, sentAt));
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
