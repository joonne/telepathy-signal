#pragma once

#include <TelepathyQt/BaseChannel>

#include <functional>

// A 1:1 Signal chat as a Telepathy Text channel.
class TextChannel : public Tp::BaseChannel
{
public:
    // Sends text to the target and returns the message token.
    using Sender = std::function<QString(const QString &text)>;
    // Told the token of each received message the client has stored.
    using Acknowledged = std::function<void(const QString &token)>;

    // Registers on the connection's bus; BaseChannel::create() would always
    // use the session bus.
    TextChannel(Tp::BaseConnection *connection, uint targetHandle, const QString &targetID,
                uint initiatorHandle, const QString &initiatorID, Sender sender,
                Acknowledged acknowledged);

    void receive(const Tp::MessagePartList &parts);

    // 1:1 text chats, requestable by handle or by TargetID (Messages uses
    // TargetID).
    static Tp::RequestableChannelClass requestableClass();

private:
    QString sendMessage(const Tp::MessagePartList &parts, uint flags, Tp::DBusError *error);
    void onAcknowledged(QString token);

    Tp::BaseChannelTextTypePtr m_text;
    Sender m_sender;
    Acknowledged m_acknowledged;
};
