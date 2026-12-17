#pragma once

#include <QHash>
#include <QObject>

#include <functional>

class QTimer;

// Who is typing in a chat. Signal clients repeat "started" while their user
// types and send "stopped" after; one that never stops, as when its phone
// goes away, counts as stopped once it has not repeated for the timeout.
class Typists : public QObject
{
public:
    // Told when a contact starts or stops typing.
    using Changed = std::function<void(uint contact, bool typing)>;

    Typists(Changed changed, int timeoutMs, QObject *parent = nullptr);

    void typing(uint contact, bool started);

private:
    void stop(uint contact);

    Changed m_changed;
    int m_timeoutMs;
    QHash<uint, QTimer *> m_typing;
};
