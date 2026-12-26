#include "historycalls.h"

QDBusMessage deleteMessageCall(const QString &accountPath, const QString &token)
{
    QDBusMessage call = QDBusMessage::createMethodCall(
        QStringLiteral("org.nemomobile.CommHistory"),
        QStringLiteral("/io/github/sailfish_telepathy/History"),
        QStringLiteral("io.github.sailfish_telepathy.History"), QStringLiteral("DeleteMessage"));
    call << accountPath << token;
    return call;
}

bool deleted(const QDBusMessage &reply)
{
    return reply.type() == QDBusMessage::ReplyMessage && reply.arguments().value(0).toBool();
}
