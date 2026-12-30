#include "memberroles.h"

#include <TelepathyQt/DBusObject>

MemberRolesInterface::MemberRolesInterface()
    : Tp::AbstractChannelInterface(QStringLiteral("org.freedesktop.Telepathy.Channel.Interface.MemberRoles1"))
{
}

void MemberRolesInterface::setRoles(const Tp::HandleOwnerMap &roles, const Tp::HandleIdentifierMap &titles)
{
    m_roles = roles;
    m_titles = titles;
    notifyPropertyChanged(QStringLiteral("Roles"), QVariant::fromValue(m_roles));
    notifyPropertyChanged(QStringLiteral("Titles"), QVariant::fromValue(m_titles));
}

void MemberRolesInterface::createAdaptor()
{
    new MemberRolesAdaptor(this, dbusObject());
}

MemberRolesAdaptor::MemberRolesAdaptor(MemberRolesInterface *roles, QObject *object)
    : QDBusAbstractAdaptor(object)
    , m_roles(roles)
{
}
