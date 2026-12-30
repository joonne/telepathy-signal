#include "textchannel.h"

#include <TelepathyQt/BaseConnection>
#include <TelepathyQt/Constants>

#include "messageparts.h"

TextChannel::TextChannel(Tp::BaseConnection *connection, Tp::HandleType targetType,
                         uint targetHandle, const QString &targetID, uint initiatorHandle,
                         const QString &initiatorID, Sender sender, Reactor reactor,
                         Editor editor, Deleter deleter, Acknowledged acknowledged,
                         Typed typed)
    : Tp::BaseChannel(connection->dbusConnection(), connection, TP_QT_IFACE_CHANNEL_TYPE_TEXT,
                      targetType, targetHandle)
    , m_sender(std::move(sender))
    , m_reactor(std::move(reactor))
    , m_editor(std::move(editor))
    , m_deleter(std::move(deleter))
    , m_acknowledged(std::move(acknowledged))
    , m_ownTyping(std::move(typed),
                  [] { return QDateTime::currentMSecsSinceEpoch(); })
{
    setTargetID(targetID);
    setInitiatorHandle(initiatorHandle);
    setInitiatorID(initiatorID);

    m_text = Tp::BaseChannelTextType::create(this);
    m_text->setMessageAcknowledgedCallback(Tp::memFun(this, &TextChannel::onAcknowledged));
    plugInterface(m_text);
    m_messages = Tp::BaseChannelMessagesInterface::create(
        m_text.data(), {QStringLiteral("text/plain")}, {Tp::ChannelTextMessageTypeNormal}, 0, 0);
    m_messages->setSendMessageCallback(Tp::memFun(this, &TextChannel::sendMessage));
    plugInterface(m_messages);
    m_chatState = Tp::BaseChannelChatStateInterface::create();
    m_chatState->setSetChatStateCallback(Tp::memFun(this, &TextChannel::setChatState));
    plugInterface(m_chatState);
    // Signal clients repeat "started" every few seconds; after 15 s without
    // one the typing is over, as Signal's own apps take it.
    m_typists = new Typists(
        [this](uint contact, bool typing) {
            m_chatState->chatStateChanged(
                contact, typing ? Tp::ChannelChatStateComposing : Tp::ChannelChatStateActive);
        },
        15000, this);
    if (targetType == Tp::HandleTypeRoom) {
        // commhistoryd reads the title only from a channel with both.
        plugInterface(Tp::BaseChannelRoomInterface::create(targetID, QString(), QString(), 0,
                                                           QDateTime()));
        m_roomConfig = Tp::BaseChannelRoomConfigInterface::create();
        plugInterface(m_roomConfig);
        m_picture = RoomPictureInterfacePtr(new RoomPictureInterface);
        plugInterface(Tp::AbstractChannelInterfacePtr::dynamicCast(m_picture));
        m_memberRoles = MemberRolesInterfacePtr(new MemberRolesInterface);
        plugInterface(Tp::AbstractChannelInterfacePtr::dynamicCast(m_memberRoles));
        m_group = Tp::BaseChannelGroupInterface::create();
        m_group->setSelfHandle(connection->selfHandle());
        plugInterface(m_group);
    }
}

void TextChannel::announceSent(const Tp::MessagePartList &parts, const QString &token)
{
    m_messages->messageSent(parts, 0, token);
}

// Our own state, as any member's, is told to the channel's clients.
void TextChannel::setChatState(uint state, Tp::DBusError *)
{
    m_ownTyping.set(state);
    m_chatState->chatStateChanged(connection()->selfHandle(), state);
}

void TextChannel::typing(uint contact, bool started)
{
    m_typists->typing(contact, started);
}

void TextChannel::setTitle(const QString &title)
{
    if (m_roomConfig)
        m_roomConfig->setTitle(title);
}

void TextChannel::setDescription(const QString &description)
{
    if (m_roomConfig)
        m_roomConfig->setDescription(description);
}

void TextChannel::setPicture(const QByteArray &picture)
{
    if (m_picture)
        m_picture->setPicture(picture);
}

void TextChannel::setMemberRoles(const Tp::HandleOwnerMap &roles, const Tp::HandleIdentifierMap &titles)
{
    if (m_memberRoles)
        m_memberRoles->setRoles(roles, titles);
}

void TextChannel::setMembers(const Tp::UIntList &members)
{
    if (m_group)
        m_group->setMembers(members + Tp::UIntList{connection()->selfHandle()}, QVariantMap());
}

QString TextChannel::sendMessage(const Tp::MessagePartList &parts, uint, Tp::DBusError *error)
{
    const QString deleted = deletedToken(parts);
    if (!deleted.isEmpty()) {
        const QString token = m_deleter(deleted);
        if (token.isEmpty())
            error->set(TP_QT_ERROR_NOT_AVAILABLE, QStringLiteral("Cannot delete this message"));
        return token;
    }
    const std::optional<ReactionToSend> reaction = outgoingReaction(parts);
    const std::optional<QString> text = outgoingText(parts);
    if (!reaction && !text) {
        error->set(TP_QT_ERROR_INVALID_ARGUMENT, QStringLiteral("Only text/plain can be sent"));
        return QString();
    }
    const std::optional<quint64> superseded = supersededSentAt(parts);
    const QString token = reaction ? m_reactor(*reaction)
        : superseded               ? m_editor(*superseded, text.value_or(QString()), outgoingQuote(parts))
                                   : m_sender(*text, outgoingQuote(parts));
    if (token.isEmpty())
        error->set(TP_QT_ERROR_NOT_AVAILABLE, QStringLiteral("Cannot send to this chat"));
    return token;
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

Tp::RequestableChannelClass TextChannel::roomRequestableClass()
{
    const QString channel = TP_QT_IFACE_CHANNEL + QLatin1Char('.');
    Tp::RequestableChannelClass room;
    room.fixedProperties = {
        {channel + QLatin1String("ChannelType"), TP_QT_IFACE_CHANNEL_TYPE_TEXT},
        {channel + QLatin1String("TargetHandleType"), uint(Tp::HandleTypeRoom)},
    };
    room.allowedProperties = QStringList{channel + QLatin1String("TargetHandle"),
                                         channel + QLatin1String("TargetID")};
    return room;
}

void TextChannel::receive(const Tp::MessagePartList &parts)
{
    m_text->addReceivedMessage(parts);
}
