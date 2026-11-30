#pragma once

#include <QByteArray>
#include <QList>
#include <QString>

#include <optional>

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

// The messages whose deadline has come by now, and those still to wait.
QList<Expiry> due(const QList<Expiry> &schedule, qint64 now);
QList<Expiry> remaining(const QList<Expiry> &schedule, qint64 now);

// The earliest deadline, if any message is waiting.
std::optional<qint64> nextDeadline(const QList<Expiry> &schedule);

// The account's schedule file, beside its Presage store.
QString expiryPath(const QString &dataHome, const QString &account);

QByteArray toJson(const QList<Expiry> &schedule);
// The expiries in the JSON; anything else is dropped.
QList<Expiry> parseExpiries(const QByteArray &json);
