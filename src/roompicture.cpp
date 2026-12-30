#include "roompicture.h"

#include "messageparts.h"

#include <TelepathyQt/Constants>
#include <TelepathyQt/DBusObject>

#include <QDBusConnection>

RoomPictureInterface::RoomPictureInterface()
    : Tp::AbstractChannelInterface(QStringLiteral("org.freedesktop.Telepathy.Channel.Interface.Picture1"))
{
}

void RoomPictureInterface::setPicture(const QByteArray &picture)
{
    const Tp::Avatar avatar{picture, picture.isEmpty() ? QString() : avatarType(picture)};
    if (avatar == m_picture)
        return;
    m_picture = avatar;
    notifyPropertyChanged(QStringLiteral("Picture"), QVariant::fromValue(m_picture));
}

void RoomPictureInterface::createAdaptor()
{
    new RoomPictureAdaptor(this, dbusObject());
}

RoomPictureAdaptor::RoomPictureAdaptor(RoomPictureInterface *picture, QObject *object)
    : QDBusAbstractAdaptor(object)
    , m_picture(picture)
{
}

void RoomPictureAdaptor::SetPicture(const QByteArray &, const QString &, const QDBusMessage &message)
{
    message.setDelayedReply(true);
    QDBusConnection connection = static_cast<Tp::DBusObject *>(parent())->dbusConnection();
    connection.send(message.createErrorReply(TP_QT_ERROR_NOT_IMPLEMENTED,
                                             QStringLiteral("A group's picture is set in Signal")));
}
