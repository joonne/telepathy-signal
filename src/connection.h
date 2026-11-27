#pragma once

#include <TelepathyQt/BaseConnection>

#include <memory>

#include "backend.h"

class SignalConnection : public Tp::BaseConnection
{
    Q_OBJECT

public:
    SignalConnection(const QDBusConnection &dbusConnection, const QString &cmName,
                     const QString &protocolName, const QVariantMap &parameters,
                     const QString &account, std::unique_ptr<Backend> backend);
    ~SignalConnection() override;

private:
    void doConnect(Tp::DBusError *error);
    void onBackendConnected();
    void onBackendFailed(Backend::Failure failure);
    void onDisconnectRequested();
    uint setPresence(const QString &status, const QString &message, Tp::DBusError *error);
    Tp::ContactAttributesMap contactAttributes(const Tp::UIntList &handles,
                                               const QStringList &interfaces, Tp::DBusError *error);

    Tp::BaseConnectionSimplePresenceInterfacePtr m_presence;

    const QString m_account;
    std::unique_ptr<Backend> m_backend;
};
