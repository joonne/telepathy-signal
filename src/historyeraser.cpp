#include "historyeraser.h"

#include <CommHistory/DatabaseIO>
#include <CommHistory/Event>
#include <CommHistory/EventModel>

bool HistoryEraser::erase(const QString &token)
{
    CommHistory::EventModel events;
    CommHistory::Event event;
    if (!events.databaseIO().getEventByMessageToken(token, event) || !event.isValid())
        return true;
    return events.deleteEvent(event);
}
