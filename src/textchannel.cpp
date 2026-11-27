#include "textchannel.h"

#include <TelepathyQt/BaseConnection>
#include <TelepathyQt/Constants>

TextChannel::TextChannel(Tp::BaseConnection *connection, uint targetHandle,
                         const QString &targetID, uint initiatorHandle,
                         const QString &initiatorID)
    : Tp::BaseChannel(connection->dbusConnection(), connection, TP_QT_IFACE_CHANNEL_TYPE_TEXT,
                      Tp::HandleTypeContact, targetHandle)
{
    setTargetID(targetID);
    setInitiatorHandle(initiatorHandle);
    setInitiatorID(initiatorID);
    setRequested(initiatorHandle == connection->selfHandle());

    m_text = Tp::BaseChannelTextType::create(this);
    plugInterface(m_text);
    plugInterface(Tp::BaseChannelMessagesInterface::create(
        m_text.data(), {QStringLiteral("text/plain")}, {Tp::ChannelTextMessageTypeNormal}, 0, 0));
}

void TextChannel::receive(const Tp::MessagePartList &parts)
{
    m_text->addReceivedMessage(parts);
}
