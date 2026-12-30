#pragma once

#include <TelepathyQt/BaseChannel>
#include <TelepathyQt/Types>

#include <QDBusAbstractAdaptor>
#include <QDBusMessage>

// A room's picture, as Telepathy's draft Channel.Interface.Picture1 gives it
// to the room's clients. The group's picture can't be set from here.
class RoomPictureInterface : public Tp::AbstractChannelInterface
{
    Q_OBJECT

public:
    RoomPictureInterface();

    Tp::Avatar picture() const { return m_picture; }
    // The group's picture; empty when it has none.
    void setPicture(const QByteArray &picture);

private:
    void createAdaptor() override;

    Tp::Avatar m_picture;
};

using RoomPictureInterfacePtr = Tp::SharedPtr<RoomPictureInterface>;

class RoomPictureAdaptor : public QDBusAbstractAdaptor
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.Telepathy.Channel.Interface.Picture1")
    Q_PROPERTY(Tp::Avatar Picture READ picture)
    Q_PROPERTY(QString Actor READ actor)
    Q_PROPERTY(uint ActorHandle READ actorHandle)
    Q_PROPERTY(qlonglong Timestamp READ timestamp)
    Q_PROPERTY(bool CanSet READ canSet)
    Q_PROPERTY(QStringList SupportedMIMETypes READ supportedMimeTypes)
    Q_PROPERTY(uint MinimumHeight READ noSize)
    Q_PROPERTY(uint MinimumWidth READ noSize)
    Q_PROPERTY(uint RecommendedHeight READ noSize)
    Q_PROPERTY(uint RecommendedWidth READ noSize)
    Q_PROPERTY(uint MaximumHeight READ noSize)
    Q_PROPERTY(uint MaximumWidth READ noSize)
    Q_PROPERTY(uint MaximumBytes READ noSize)

public:
    RoomPictureAdaptor(RoomPictureInterface *picture, QObject *object);

    Tp::Avatar picture() const { return m_picture->picture(); }
    // Signal doesn't tell who changed a group's picture, or when.
    QString actor() const { return QString(); }
    uint actorHandle() const { return 0; }
    qlonglong timestamp() const { return std::numeric_limits<qlonglong>::max(); }
    bool canSet() const { return false; }
    QStringList supportedMimeTypes() const { return {}; }
    uint noSize() const { return 0; }

public Q_SLOTS:
    void SetPicture(const QByteArray &picture, const QString &mimeType, const QDBusMessage &message);

private:
    RoomPictureInterface *m_picture;
};
