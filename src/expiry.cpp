#include "expiry.h"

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

QList<Expiry> parseExpiries(const QByteArray &json)
{
    QList<Expiry> schedule;
    for (const QJsonValue &value : QJsonDocument::fromJson(json).array()) {
        if (const std::optional<Expiry> entry = parseExpiry(value))
            schedule << *entry;
    }
    return schedule;
}
