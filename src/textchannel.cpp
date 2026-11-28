#include "textchannel.h"

#include <TelepathyQt/BaseConnection>
#include <TelepathyQt/Constants>

#include "messageparts.h"

TextChannel::TextChannel(Tp::BaseConnection *connection, uint targetHandle,
                         const QString &targetID, uint initiatorHandle,
                         const QString &initiatorID, Sender sender,
                         Acknowledged acknowledged)
    : Tp::BaseChannel(connection->dbusConnection(), connection, TP_QT_IFACE_CHANNEL_TYPE_TEXT,
                      Tp::HandleTypeContact, targetHandle)
    , m_sender(std::move(sender))
    , m_acknowledged(std::move(acknowledged))
{
    setTargetID(targetID);
    setInitiatorHandle(initiatorHandle);
    setInitiatorID(initiatorID);

    m_text = Tp::BaseChannelTextType::create(this);
    m_text->setMessageAcknowledgedCallback(Tp::memFun(this, &TextChannel::onAcknowledged));
    plugInterface(m_text);
    auto messages = Tp::BaseChannelMessagesInterface::create(
        m_text.data(), {QStringLiteral("text/plain")}, {Tp::ChannelTextMessageTypeNormal}, 0, 0);
    messages->setSendMessageCallback(Tp::memFun(this, &TextChannel::sendMessage));
    plugInterface(messages);
}

QString TextChannel::sendMessage(const Tp::MessagePartList &parts, uint, Tp::DBusError *error)
{
    const std::optional<QString> text = outgoingText(parts);
    if (!text) {
        error->set(TP_QT_ERROR_INVALID_ARGUMENT, QStringLiteral("Only text/plain can be sent"));
        return QString();
    }
    return m_sender(*text);
}

void TextChannel::onAcknowledged(QString token)
{
    m_acknowledged(token);
}

Tp::RequestableChannelClass TextChannel::requestableClass()
{
    const QString channel = TP_QT_IFACE_CHANNEL + QLatin1Char('.');
    Tp::RequestableChannelClass textChat;
    textChat.fixedProperties = {
        {channel + QLatin1String("ChannelType"), TP_QT_IFACE_CHANNEL_TYPE_TEXT},
        {channel + QLatin1String("TargetHandleType"), uint(Tp::HandleTypeContact)},
    };
    textChat.allowedProperties = QStringList{channel + QLatin1String("TargetHandle"),
                                             channel + QLatin1String("TargetID")};
    return textChat;
}

void TextChannel::receive(const Tp::MessagePartList &parts)
{
    m_text->addReceivedMessage(parts);
}
