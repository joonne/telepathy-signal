#pragma once

#include <QString>
#include <TelepathyQt/Types>

// A peer's name as their Signal profile gives it.
struct PeerName
{
    QString given;
    QString family; // empty when they gave none
};

// The name Telepathy shows for the peer.
QString alias(const PeerName &name);

// The peer's vCard fields, from which contactsd names their contact.
Tp::ContactInfoFieldList contactInfo(const PeerName &name);
