#pragma once

#include <QDBusMessage>
#include <QString>

// Calls to commhistoryd's io.github.sailfish_telepathy.History, which owns
// the conversation history: the connection never writes it itself.

// Removes the account's message with this token from the history: deleted
// for everyone, or disappeared.
QDBusMessage deleteMessageCall(const QString &accountPath, const QString &token);

// Whether commhistoryd's reply to deleteMessageCall says the message is gone.
bool deleted(const QDBusMessage &reply);
