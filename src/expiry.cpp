#include "expiry.h"

#include "messageparts.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>

QList<Expiry> due(const QList<Expiry> &schedule, qint64 now)
{
    QList<Expiry> result;
    std::copy_if(schedule.cbegin(), schedule.cend(), std::back_inserter(result),
                 [now](const Expiry &entry) { return entry.expiresAt <= now; });
    return result;
}

QList<Expiry> remaining(const QList<Expiry> &schedule, qint64 now)
{
    QList<Expiry> result;
    std::copy_if(schedule.cbegin(), schedule.cend(), std::back_inserter(result),
                 [now](const Expiry &entry) { return entry.expiresAt > now; });
    return result;
}

std::optional<qint64> nextDeadline(const QList<Expiry> &schedule)
{
    if (schedule.isEmpty())
        return std::nullopt;
    return std::min_element(schedule.cbegin(), schedule.cend(),
                            [](const Expiry &a, const Expiry &b) {
                                return a.expiresAt < b.expiresAt;
                            })
        ->expiresAt;
}

QString expiryPath(const QString &dataHome, const QString &account)
{
    return dataHome + QStringLiteral("/telepathy-signal/") + account + QStringLiteral("/expiry.json");
}

std::pair<QList<Expiry>, QList<Unread>> startRead(const QList<Unread> &unread,
                                                  const std::function<bool(const QString &)> &isRead,
                                                  qint64 now)
{
    QList<Expiry> started;
    QList<Unread> stillUnread;
    for (const Unread &entry : unread) {
        if (!isRead(entry.token)) {
            stillUnread << entry;
            continue;
        }
        Expiry expiry;
        expiry.token = entry.token;
        expiry.chat = entry.chat;
        expiry.sentAt = entry.sentAt;
        expiry.expiresAt = now + qint64(entry.timer) * 1000;
        started << expiry;
    }
    return {started, stillUnread};
}

QString unreadPath(const QString &dataHome, const QString &account)
{
    return dataHome + QStringLiteral("/telepathy-signal/") + account + QStringLiteral("/unread.json");
}

// JSON numbers are doubles: timestamps are kept as strings to stay exact.
QByteArray toJson(const QList<Expiry> &schedule)
{
    QJsonArray array;
    for (const Expiry &entry : schedule)
        array.append(QJsonObject{{QStringLiteral("token"), entry.token},
                                 {QStringLiteral("chat"), entry.chat},
                                 {QStringLiteral("sentAt"), QString::number(entry.sentAt)},
                                 {QStringLiteral("expiresAt"), QString::number(entry.expiresAt)}});
    return QJsonDocument(array).toJson(QJsonDocument::Compact);
}

namespace {

std::optional<qint64> number(const QJsonValue &value)
{
    if (value.isDouble())
        return qint64(value.toDouble());
    bool ok = false;
    const qint64 parsed = value.toString().toLongLong(&ok);
    return ok ? std::optional<qint64>(parsed) : std::nullopt;
}

std::optional<Expiry> parseExpiry(const QJsonValue &value)
{
    const QJsonObject object = value.toObject();
    const QString token = object.value(QStringLiteral("token")).toString();
    const QString chat = object.value(QStringLiteral("chat")).toString();
    const std::optional<qint64> sentAt = number(object.value(QStringLiteral("sentAt")));
    const std::optional<qint64> expiresAt = number(object.value(QStringLiteral("expiresAt")));
    if (token.isEmpty() || chat.isEmpty() || !sentAt || *sentAt <= 0 || !expiresAt)
        return std::nullopt;
    Expiry entry;
    entry.token = token;
    entry.chat = chat;
    entry.sentAt = quint64(*sentAt);
    entry.expiresAt = *expiresAt;
    return entry;
}

} // namespace

QByteArray unreadToJson(const QList<Unread> &unread)
{
    QJsonArray array;
    for (const Unread &entry : unread)
        array.append(QJsonObject{{QStringLiteral("token"), entry.token},
                                 {QStringLiteral("chat"), entry.chat},
                                 {QStringLiteral("sentAt"), QString::number(entry.sentAt)},
                                 {QStringLiteral("timer"), QString::number(entry.timer)}});
    return QJsonDocument(array).toJson(QJsonDocument::Compact);
}

namespace {

std::optional<Unread> parseOneUnread(const QJsonValue &value)
{
    const QJsonObject object = value.toObject();
    const QString token = object.value(QStringLiteral("token")).toString();
    const QString chat = object.value(QStringLiteral("chat")).toString();
    const std::optional<qint64> sentAt = number(object.value(QStringLiteral("sentAt")));
    const std::optional<qint64> timer = number(object.value(QStringLiteral("timer")));
    if (token.isEmpty() || chat.isEmpty() || !sentAt || *sentAt <= 0 || !timer || *timer <= 0)
        return std::nullopt;
    Unread entry;
    entry.token = token;
    entry.chat = chat;
    entry.sentAt = quint64(*sentAt);
    entry.timer = uint(*timer);
    return entry;
}

} // namespace

QList<Unread> parseUnread(const QByteArray &json)
{
    QList<Unread> unread;
    for (const QJsonValue &value : QJsonDocument::fromJson(json).array()) {
        if (const std::optional<Unread> entry = parseOneUnread(value))
            unread << *entry;
    }
    return unread;
}

QList<Expiry> parseExpiries(const QByteArray &json)
{
    QList<Expiry> schedule;
    for (const QJsonValue &value : QJsonDocument::fromJson(json).array()) {
        if (const std::optional<Expiry> entry = parseExpiry(value))
            schedule << *entry;
    }
    return schedule;
}

namespace {

template<typename Entry>
QList<Entry> relinkedEntries(QList<Entry> entries, const QString &id, const QString &chat)
{
    for (Entry &entry : entries)
        entry.token = relinkedToken(entry.token, id, chat).value_or(entry.token);
    return entries;
}

} // namespace

QList<Expiry> relinked(QList<Expiry> schedule, const QString &id, const QString &chat)
{
    return relinkedEntries(std::move(schedule), id, chat);
}

QList<Unread> relinked(QList<Unread> unread, const QString &id, const QString &chat)
{
    return relinkedEntries(std::move(unread), id, chat);
}
