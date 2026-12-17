#pragma once

#include <QDBusAbstractAdaptor>
#include <QVariantList>
#include <QVariantMap>

#include <functional>

#include "backend.h"

// The object path of the account's Groups interface, on the connection
// manager's bus name: the account page finds it from the number.
QString groupsPath(const QString &account);

// Groups as D-Bus sends them: a list of maps with id, title and membership.
QVariantList groupsVariant(const QList<GroupEntry> &groups);

// The account page's view of the account's Signal groups.
class GroupsAdaptor : public QDBusAbstractAdaptor
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "io.github.sailfish_telepathy.Signal.Groups")

public:
    GroupsAdaptor(QObject *object, Backend *backend);

public Q_SLOTS:
    // The groups last reported; GroupsChanged brings a fresh list.
    QVariantList ListGroups();
    void Accept(const QString &group);
    void Decline(const QString &group);

Q_SIGNALS:
    void GroupsChanged(const QVariantList &groups);

private:
    void onGroupsListed(const QList<GroupEntry> &groups);

    Backend *m_backend;
    QVariantList m_groups;
};

// Devices as D-Bus sends them: a list of maps with id, name, created and
// lastSeen (ms since the epoch).
QVariantList devicesVariant(const QList<DeviceEntry> &devices);

// The account page's view of the devices on the account: Signal Desktop and
// others link to this phone, the primary, by the QR code they show.
// What was read on another device, for the history to mark read: the
// interface commhistoryd hears from any connection manager.
class ReadAdaptor : public QDBusAbstractAdaptor
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "io.github.sailfish_telepathy.Read")

public:
    explicit ReadAdaptor(QObject *object);

    void announce(const QString &token) { Q_EMIT ReadElsewhere(token); }

Q_SIGNALS:
    // The user read the chat up to the message with this token.
    void ReadElsewhere(const QString &token);
};

class DevicesAdaptor : public QDBusAbstractAdaptor
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "io.github.sailfish_telepathy.Signal.Devices")

public:
    DevicesAdaptor(QObject *object, Backend *backend);

public Q_SLOTS:
    // The devices last reported; DevicesChanged brings a fresh list.
    QVariantList ListDevices();
    // url is the QR code's text; DeviceLinked tells how it went.
    void LinkDevice(const QString &url);
    void UnlinkDevice(uint id);

Q_SIGNALS:
    void DevicesChanged(const QVariantList &devices);
    void DeviceLinked(bool linked);

private:
    void onDevicesListed(const QList<DeviceEntry> &devices);

    Backend *m_backend;
    QVariantList m_devices;
};

// The share plugin's way to send files to one of the account's chats.
class ShareAdaptor : public QDBusAbstractAdaptor
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "io.github.sailfish_telepathy.Signal.Share")

public:
    // Sends the configuration's files to the chat; true when any were sent.
    using Share = std::function<bool(const QString &chat, const QVariantMap &configuration,
                                     const QString &caption)>;

    ShareAdaptor(QObject *object, Share share);

public Q_SLOTS:
    // chat is a peer's ACI or a group's public identifier; configuration is
    // the share action's, with its files as file descriptors.
    bool ShareFiles(const QString &chat, const QVariantMap &configuration, const QString &caption);

private:
    Share m_share;
};
