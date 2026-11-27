#pragma once

#include <TelepathyQt/BaseChannel>

// A 1:1 Signal chat as a Telepathy Text channel.
class TextChannel : public Tp::BaseChannel
{
public:
    // Registers on the connection's bus; BaseChannel::create() would always
    // use the session bus.
    TextChannel(Tp::BaseConnection *connection, uint targetHandle, const QString &targetID,
                uint initiatorHandle, const QString &initiatorID);

    void receive(const Tp::MessagePartList &parts);

private:
    Tp::BaseChannelTextTypePtr m_text;
};
