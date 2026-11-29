#pragma once

#include <QDBusAbstractAdaptor>
#include <QVariantList>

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
