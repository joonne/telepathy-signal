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
