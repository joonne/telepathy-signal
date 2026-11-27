#pragma once

#include <QDateTime>
#include <TelepathyQt/Types>

#include "backend.h"

// The Telepathy message parts for a Signal message, in the shape commhistoryd
// logs: a header naming the sender and times, then a text/plain body.
Tp::MessagePartList incomingParts(const IncomingMessage &message, uint senderHandle,
                                  const QDateTime &receivedAt);
