#pragma once

#include <QByteArray>
#include <QList>
#include <QString>

#include <functional>
#include <optional>
#include <utility>

// A disappearing message and when it must be gone.
struct Expiry
{
    QString token; // the message's token in commhistory
    QString chat; // the peer's ACI or the group's public identifier
    quint64 sentAt = 0; // the message's Signal timestamp
    qint64 expiresAt = 0; // milliseconds since the epoch

    bool operator==(const Expiry &other) const
    {
        return token == other.token && chat == other.chat && sentAt == other.sentAt
            && expiresAt == other.expiresAt;
    }
};

// A disappearing message whose timer starts when it is read.
struct Unread
{
    QString token;
    QString chat;
    quint64 sentAt = 0;
    uint timer = 0; // seconds

    bool operator==(const Unread &other) const
    {
        return token == other.token && chat == other.chat && sentAt == other.sentAt
            && timer == other.timer;
    }
};

// The unread messages that have been read by now get their deadline; the
// rest stay unread.
std::pair<QList<Expiry>, QList<Unread>> startRead(const QList<Unread> &unread,
                                                  const std::function<bool(const QString &)> &isRead,
                                                  qint64 now);

// The entries with the tokens a link gives them: those made under the linked
// ID take the chat's, the rest stay.
QList<Expiry> relinked(QList<Expiry> schedule, const QString &id, const QString &chat);
QList<Unread> relinked(QList<Unread> unread, const QString &id, const QString &chat);

QByteArray unreadToJson(const QList<Unread> &unread);
// The unread messages in the JSON; anything else is dropped.
QList<Unread> parseUnread(const QByteArray &json);

// The messages whose deadline has come by now, and those still to wait.
QList<Expiry> due(const QList<Expiry> &schedule, qint64 now);
QList<Expiry> remaining(const QList<Expiry> &schedule, qint64 now);

// The earliest deadline, if any message is waiting.
std::optional<qint64> nextDeadline(const QList<Expiry> &schedule);

// The account's schedule file, beside its Presage store.
QString expiryPath(const QString &dataHome, const QString &account);

// The account's unread disappearing messages, beside its schedule.
QString unreadPath(const QString &dataHome, const QString &account);

QByteArray toJson(const QList<Expiry> &schedule);
// The expiries in the JSON; anything else is dropped.
QList<Expiry> parseExpiries(const QByteArray &json);
