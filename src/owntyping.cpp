#include "owntyping.h"

#include <TelepathyQt/Constants>

#include <utility>

namespace {
const qint64 Repeat = 10000;
}

OwnTyping::OwnTyping(Send send, Now now)
    : m_send(std::move(send))
    , m_now(std::move(now))
{
}

void OwnTyping::set(uint state)
{
    if (state != Tp::ChannelChatStateComposing) {
        if (m_composing)
            m_send(false);
        m_composing = false;
        return;
    }
    const qint64 now = m_now();
    if (m_composing && now - m_startedAt < Repeat)
        return;
    m_composing = true;
    m_startedAt = now;
    m_send(true);
}
