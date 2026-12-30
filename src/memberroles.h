#pragma once

#include <TelepathyQt/BaseChannel>
#include <TelepathyQt/Types>

#include <QDBusAbstractAdaptor>

// The room's members' roles, as the draft Channel.Interface.MemberRoles1
// gives them to the room's clients. They are set in Signal, not here.
class MemberRolesInterface : public Tp::AbstractChannelInterface
{
    Q_OBJECT

public:
    MemberRolesInterface();

    Tp::HandleOwnerMap roles() const { return m_roles; }
    Tp::HandleIdentifierMap titles() const { return m_titles; }
    // The members' Member_Role and titles, of those who have one.
    void setRoles(const Tp::HandleOwnerMap &roles, const Tp::HandleIdentifierMap &titles);

private:
    void createAdaptor() override;

    Tp::HandleOwnerMap m_roles;
    Tp::HandleIdentifierMap m_titles;
};

using MemberRolesInterfacePtr = Tp::SharedPtr<MemberRolesInterface>;

class MemberRolesAdaptor : public QDBusAbstractAdaptor
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.Telepathy.Channel.Interface.MemberRoles1")
    Q_PROPERTY(Tp::HandleOwnerMap Roles READ roles)
    Q_PROPERTY(Tp::HandleIdentifierMap Titles READ titles)

public:
    MemberRolesAdaptor(MemberRolesInterface *roles, QObject *object);

    Tp::HandleOwnerMap roles() const { return m_roles->roles(); }
    Tp::HandleIdentifierMap titles() const { return m_roles->titles(); }

private:
    MemberRolesInterface *m_roles;
};
