#include "expirer.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

namespace {

// QTimer cannot wait longer than about 24 days; wake up and look again.
constexpr qint64 LongestWait = 24 * 60 * 60 * 1000;

QList<Expiry> load(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? parseExpiries(file.readAll()) : QList<Expiry>();
}

} // namespace

Expirer::Expirer(Erase erase, Forget forget, const QString &path, Clock now, QObject *parent)
    : QObject(parent)
    , m_erase(std::move(erase))
    , m_forget(std::move(forget))
    , m_path(path)
    , m_now(std::move(now))
    , m_schedule(load(path))
{
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, &Expirer::expire);
    // Deadlines that passed while telepathy-signal was not running.
    expire();
}

void Expirer::add(const Expiry &entry)
{
    m_schedule << entry;
    save();
    expire();
}

void Expirer::setOnline(bool online)
{
    m_online = online;
    if (online)
        expire();
}

void Expirer::expire()
{
    const qint64 now = m_now();
    QList<Expiry> kept = remaining(m_schedule, now);
    for (const Expiry &entry : due(m_schedule, now)) {
        // A failed erase, or a store out of reach, is tried again later.
        if (!m_erase(entry.token) || !m_online) {
            kept << entry;
            continue;
        }
        m_forget(entry.chat, entry.sentAt);
    }
    if (kept.size() != m_schedule.size()) {
        m_schedule = kept;
        save();
    }
    wakeAtNextDeadline();
}

void Expirer::wakeAtNextDeadline()
{
    const qint64 now = m_now();
    // Due entries still kept wait for a connection, not for the timer.
    const std::optional<qint64> deadline = nextDeadline(remaining(m_schedule, now));
    if (!deadline) {
        m_timer.stop();
        return;
    }
    m_timer.start(int(qBound(qint64(0), *deadline - now, LongestWait)));
}

void Expirer::save() const
{
    QDir().mkpath(QFileInfo(m_path).absolutePath());
    QSaveFile file(m_path);
    if (!file.open(QIODevice::WriteOnly))
        return;
    file.write(toJson(m_schedule));
    if (file.commit())
        QFile::setPermissions(m_path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
}
