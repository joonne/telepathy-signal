#pragma once

#include <QtGlobal>

#include <functional>

// Our typing in a chat, from the chat states a Telepathy client sets, as
// Signal tells it: "started" when composing, "stopped" when no longer.
// Signal's apps take typing as over 15 s after the last "started", so while
// the client keeps composing it is told again every 10 s, not more.
class OwnTyping
{
public:
    using Send = std::function<void(bool started)>;
    // Milliseconds on a steady clock.
    using Now = std::function<qint64()>;

    OwnTyping(Send send, Now now);

    // A Tp::ChannelChatState.
    void set(uint state);

private:
    Send m_send;
    Now m_now;
    bool m_composing = false;
    qint64 m_startedAt = 0;
};
