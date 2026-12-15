#include "disappearing.h"

#include "privatefile.h"

Disappearing::Disappearing(IsRead isRead, Schedule schedule, const QString &path, Clock now,
                           QObject *parent)
    : QObject(parent)
    , m_isRead(std::move(isRead))
    , m_schedule(std::move(schedule))
    , m_path(path)
    , m_now(std::move(now))
    , m_unread(parseUnread(readFile(path)))
{
    check();
}

void Disappearing::received(const Unread &message)
{
    m_unread << message;
    writePrivately(m_path, unreadToJson(m_unread));
}

void Disappearing::relink(const QString &id, const QString &chat)
{
    const QList<Unread> unread = relinked(m_unread, id, chat);
    if (unread == m_unread)
        return;
    m_unread = unread;
    writePrivately(m_path, unreadToJson(m_unread));
}

void Disappearing::check()
{
    const auto [started, stillUnread] = startRead(m_unread, m_isRead, m_now());
    if (started.isEmpty())
        return;
    for (const Expiry &expiry : started)
        m_schedule(expiry);
    m_unread = stillUnread;
    writePrivately(m_path, unreadToJson(m_unread));
}
