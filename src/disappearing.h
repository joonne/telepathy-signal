#pragma once

#include <QObject>

#include <functional>

#include "expiry.h"

// Received disappearing messages: each one's timer starts when it is read,
// as in Signal. Unread ones are kept in a private file across restarts.
class Disappearing : public QObject
{
public:
    // Whether the message with this token has been read, or is gone.
    using IsRead = std::function<bool(const QString &token)>;
    using Schedule = std::function<void(const Expiry &expiry)>;
    using Clock = std::function<qint64()>;

    Disappearing(IsRead isRead, Schedule schedule, const QString &path, Clock now,
                 QObject *parent = nullptr);

    void received(const Unread &message);
    // A link gives the messages made under the linked ID the chat's tokens.
    void relink(const QString &id, const QString &chat);
    // Starts the timers of the messages read since the last check.
    void check();

private:
    IsRead m_isRead;
    Schedule m_schedule;
    const QString m_path;
    Clock m_now;
    QList<Unread> m_unread;
};
