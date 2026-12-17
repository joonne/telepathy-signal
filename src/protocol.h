#pragma once

#include <TelepathyQt/BaseProtocol>

#include "backend.h"
#include "discovery.h"

// Whether the account's received media are saved to the gallery (the
// save-to-gallery parameter, on by default).
bool saveToGallery(const QVariantMap &parameters);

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
