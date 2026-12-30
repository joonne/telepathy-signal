#pragma once

#include <TelepathyQt/BaseChannel>
#include "roompicture.h"
#include "memberroles.h"

#include <functional>
#include <optional>

#include "backend.h"
#include "owntyping.h"
#include "typists.h"

// A Signal chat as a Telepathy Text channel: 1:1 with a contact, or a group
// as a room.
class TextChannel : public Tp::BaseChannel
{
public:
    // Sends text to the target and returns the message token, or an empty
    // token when the chat cannot send.
    using Sender =
        std::function<QString(const QString &text, const std::optional<QuoteToSend> &quote)>;
    // Sends our reaction here and returns its token, or an empty token when
    // the chat cannot send.
    using Reactor = std::function<QString(const ReactionToSend &reaction)>;
    // Sends our edit, with its new text, of our message sent at targetSentAt
    // and returns its token, or an empty token when the chat cannot send.
    using Editor = std::function<QString(quint64 targetSentAt, const QString &text,
                                         const std::optional<QuoteToSend> &quote)>;
    // Deletes for everyone our message with this token and returns the
    // delete's token, or an empty token when it cannot be deleted.
    using Deleter = std::function<QString(const QString &token)>;
    // Told the token of each received message the client has stored.
    using Acknowledged = std::function<void(const QString &token)>;
    // Told when we start or stop typing here.
    using Typed = std::function<void(bool started)>;

    // Registers on the connection's bus; BaseChannel::create() would always
    // use the session bus.
    TextChannel(Tp::BaseConnection *connection, Tp::HandleType targetType, uint targetHandle,
                const QString &targetID,
                uint initiatorHandle, const QString &initiatorID, Sender sender,
                Reactor reactor, Editor editor, Deleter deleter, Acknowledged acknowledged,
                Typed typed);

    void receive(const Tp::MessagePartList &parts);
    // The contact started or stopped typing here: their chat state.
    void typing(uint contact, bool started);
    // A room's title, which Messages shows as the conversation's name.
    void setTitle(const QString &title);
    // What a room is about, which the group's page shows.
    void setDescription(const QString &description);
    // A room's picture, which the group's page shows; empty for none.
    void setPicture(const QByteArray &picture);
    // A room's members other than us, by their contact handles.
    void setMembers(const Tp::UIntList &members);
    // The members' roles, by their contact handles, which the group's page
    // marks.
    void setMemberRoles(const Tp::HandleOwnerMap &roles, const Tp::HandleIdentifierMap &titles);
    // Tells that we sent a message on another way than this channel's
    // SendMessage, such as by sharing files: commhistoryd stores it.
    void announceSent(const Tp::MessagePartList &parts, const QString &token);

    // 1:1 text chats, requestable by handle or by TargetID (Messages uses
    // TargetID).
    static Tp::RequestableChannelClass requestableClass();
    // Group rooms, requestable by handle or by TargetID (Messages uses
    // ensureTextChatroom with the TargetID).
    static Tp::RequestableChannelClass roomRequestableClass();

private:
    QString sendMessage(const Tp::MessagePartList &parts, uint flags, Tp::DBusError *error);
    void onAcknowledged(QString token);
    void setChatState(uint state, Tp::DBusError *error);

    Tp::BaseChannelTextTypePtr m_text;
    Tp::BaseChannelRoomConfigInterfacePtr m_roomConfig;
    RoomPictureInterfacePtr m_picture;
    MemberRolesInterfacePtr m_memberRoles;
    Tp::BaseChannelGroupInterfacePtr m_group;
    Tp::BaseChannelMessagesInterfacePtr m_messages;
    Tp::BaseChannelChatStateInterfacePtr m_chatState;
    Typists *m_typists;
    OwnTyping m_ownTyping;
    Sender m_sender;
    Reactor m_reactor;
    Editor m_editor;
    Deleter m_deleter;
    Acknowledged m_acknowledged;
};
