#include "protocol.h"

#include "connection.h"
#include "textchannel.h"

#include <QRegularExpression>
#include <TelepathyQt/BaseConnection>
#include <TelepathyQt/ProtocolParameterList>
#include <TelepathyQt/RequestableChannelClassSpec>

#include <optional>

namespace {

const QString AccountParameter = QStringLiteral("account");
const QString SaveToGalleryParameter = QStringLiteral("save-to-gallery");

// The Signal account in Settings stores the registered number in E.164.
std::optional<QString> parseAccount(const QVariantMap &parameters)
{
    static const QRegularExpression e164(QStringLiteral("^\\+[0-9]{7,15}$"));
    const QString account = parameters.value(AccountParameter).toString();
    if (!e164.match(account).hasMatch())
        return std::nullopt;
    return account;
}

} // namespace

bool saveToGallery(const QVariantMap &parameters)
{
    return parameters.value(SaveToGalleryParameter, true).toBool();
}

SignalProtocol::SignalProtocol(const QDBusConnection &dbusConnection, const QString &name,
                               BackendFactory backendFactory, Discovery::ReadBook readBook)
    : Tp::BaseProtocol(dbusConnection, name)
    , m_backendFactory(std::move(backendFactory))
    , m_readBook(std::move(readBook))
{
    setParameters(Tp::ProtocolParameterList()
                  << Tp::ProtocolParameter(AccountParameter, QStringLiteral("s"),
                                           Tp::ConnMgrParamFlagRequired)
                  << Tp::ProtocolParameter(SaveToGalleryParameter, QStringLiteral("b"),
                                           Tp::ConnMgrParamFlagHasDefault, true));
    setRequestableChannelClasses(
        Tp::RequestableChannelClassSpecList()
        << Tp::RequestableChannelClassSpec(TextChannel::requestableClass())
        << Tp::RequestableChannelClassSpec(TextChannel::roomRequestableClass()));
    setCreateConnectionCallback(Tp::memFun(this, &SignalProtocol::connectionFor));
}

Tp::BaseConnectionPtr SignalProtocol::connectionFor(const QVariantMap &parameters,
                                                    Tp::DBusError *error)
{
    const std::optional<QString> account = parseAccount(parameters);
    if (!account) {
        error->set(TP_QT_ERROR_INVALID_ARGUMENT,
                   QStringLiteral("account must be a phone number in E.164 format"));
        return Tp::BaseConnectionPtr();
    }
    return Tp::BaseConnectionPtr(new SignalConnection(dbusConnection(), QStringLiteral("signal"),
                                                      name(), parameters, *account,
                                                      m_backendFactory(*account, saveToGallery(parameters)),
                                                      m_readBook));
}
