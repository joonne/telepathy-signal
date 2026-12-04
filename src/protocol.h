#pragma once

#include <TelepathyQt/BaseProtocol>

#include "backend.h"
#include "discovery.h"

class SignalProtocol : public Tp::BaseProtocol
{
    Q_OBJECT

public:
    SignalProtocol(const QDBusConnection &dbusConnection, const QString &name,
                   BackendFactory backendFactory, Discovery::ReadBook readBook);

private:
    Tp::BaseConnectionPtr connectionFor(const QVariantMap &parameters, Tp::DBusError *error);

    BackendFactory m_backendFactory;
    Discovery::ReadBook m_readBook;
};
