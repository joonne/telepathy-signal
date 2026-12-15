#pragma once

#include <QDateTime>
#include <QObject>
#include <QTimer>

#include <functional>

#include "expiry.h"

// Deletes disappearing messages at their deadline: from the conversation
// history at once, and from Presage's store once connected. The schedule
// is kept in a private file so that it survives restarts.
class Expirer : public QObject
{
public:
    // Deletes the message with this token from the history.
    using Erase = std::function<bool(const QString &token)>;
    // Deletes the message from Presage's store.
    using Forget = std::function<void(const QString &chat, quint64 sentAt)>;
    // Milliseconds since the epoch.
    using Clock = std::function<qint64()>;

    Expirer(Erase erase, Forget forget, const QString &path,
            Clock now = &QDateTime::currentMSecsSinceEpoch, QObject *parent = nullptr);

    void add(const Expiry &entry);
    // A link gives the messages made under the linked ID the chat's tokens.
    void relink(const QString &id, const QString &chat);
    // Presage's store can only be reached while connected.
    void setOnline(bool online);

private:
    void expire();
    void save() const;
    void wakeAtNextDeadline();

    Erase m_erase;
    Forget m_forget;
    const QString m_path;
    Clock m_now;
    bool m_online = false;
    QList<Expiry> m_schedule;
    QTimer m_timer;
};
