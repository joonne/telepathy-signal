#include "typists.h"

#include <QTimer>

#include <utility>

Typists::Typists(Changed changed, int timeoutMs, QObject *parent)
    : QObject(parent)
    , m_changed(std::move(changed))
    , m_timeoutMs(timeoutMs)
{
}

void Typists::typing(uint contact, bool started)
{
    if (!started) {
        stop(contact);
        return;
    }
    QTimer *timer = m_typing.value(contact);
    if (!timer) {
        timer = new QTimer(this);
        timer->setSingleShot(true);
        timer->setInterval(m_timeoutMs);
        connect(timer, &QTimer::timeout, this, [this, contact] { stop(contact); });
        m_typing.insert(contact, timer);
        m_changed(contact, true);
    }
    timer->start();
}

void Typists::stop(uint contact)
{
    QTimer *timer = m_typing.take(contact);
    if (!timer)
        return;
    timer->deleteLater();
    m_changed(contact, false);
}
