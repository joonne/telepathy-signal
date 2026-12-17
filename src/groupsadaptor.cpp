#include "groupsadaptor.h"

#include <QVariantMap>

#include "handles.h"

QString groupsPath(const QString &account)
{
    QString digits = account;
    digits.remove(QLatin1Char('+'));
    return QStringLiteral("/io/github/sailfish_telepathy/Signal/") + digits;
}

QVariantList groupsVariant(const QList<GroupEntry> &groups)
{
    QVariantList list;
    for (const GroupEntry &group : groups)
        list << QVariantMap{{QStringLiteral("id"), group.id},
                            {QStringLiteral("title"), group.title},
                            {QStringLiteral("membership"), int(group.membership)}};
    return list;
}

GroupsAdaptor::GroupsAdaptor(QObject *object, Backend *backend)
    : QDBusAbstractAdaptor(object)
    , m_backend(backend)
{
    connect(backend, &Backend::groupsListed, this, &GroupsAdaptor::onGroupsListed);
}

QVariantList GroupsAdaptor::ListGroups()
{
    m_backend->listGroups();
    return m_groups;
}

void GroupsAdaptor::Accept(const QString &group)
{
    if (const std::optional<QString> id = parseGroupId(group))
        m_backend->acceptInvitation(*id);
}

void GroupsAdaptor::Decline(const QString &group)
{
    if (const std::optional<QString> id = parseGroupId(group))
        m_backend->declineInvitation(*id);
}

void GroupsAdaptor::onGroupsListed(const QList<GroupEntry> &groups)
{
    m_groups = groupsVariant(groups);
    Q_EMIT GroupsChanged(m_groups);
}

QVariantList devicesVariant(const QList<DeviceEntry> &devices)
{
    QVariantList list;
    for (const DeviceEntry &device : devices)
        list << QVariantMap{{QStringLiteral("id"), device.id},
                            {QStringLiteral("name"), device.name},
                            {QStringLiteral("created"), device.created},
                            {QStringLiteral("lastSeen"), device.lastSeen}};
    return list;
}

ReadAdaptor::ReadAdaptor(QObject *object)
    : QDBusAbstractAdaptor(object)
{
}

DevicesAdaptor::DevicesAdaptor(QObject *object, Backend *backend)
    : QDBusAbstractAdaptor(object)
    , m_backend(backend)
{
    connect(backend, &Backend::devicesListed, this, &DevicesAdaptor::onDevicesListed);
    connect(backend, &Backend::deviceLinked, this, &DevicesAdaptor::DeviceLinked);
}

QVariantList DevicesAdaptor::ListDevices()
{
    m_backend->listDevices();
    return m_devices;
}

void DevicesAdaptor::LinkDevice(const QString &url)
{
    m_backend->linkDevice(url);
}

void DevicesAdaptor::UnlinkDevice(uint id)
{
    m_backend->unlinkDevice(id);
}

void DevicesAdaptor::onDevicesListed(const QList<DeviceEntry> &devices)
{
    m_devices = devicesVariant(devices);
    Q_EMIT DevicesChanged(m_devices);
}

ShareAdaptor::ShareAdaptor(QObject *object, Share share)
    : QDBusAbstractAdaptor(object)
    , m_share(std::move(share))
{
}

bool ShareAdaptor::ShareFiles(const QString &chat, const QVariantMap &configuration,
                              const QString &caption)
{
    return m_share(chat, configuration, caption);
}
