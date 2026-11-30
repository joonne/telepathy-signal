#pragma once

#include <QString>

// Deletes messages from the conversation history (commhistory), which tells
// Messages and commhistoryd.
class HistoryEraser
{
public:
    // Deletes the message with this token. True when it is gone, including
    // when it was not stored or the user deleted it already.
    bool erase(const QString &token);
};
