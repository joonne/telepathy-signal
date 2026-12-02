#include "historywriter.h"

#include <algorithm>

#include <CommHistory/DatabaseIO>
#include <CommHistory/Event>
#include <CommHistory/EventModel>
#include <CommHistory/Group>
#include <CommHistory/GroupModel>
#include <CommHistory/Recipient>

std::optional<int> HistoryWriter::storeSent(const SentMessage &sent)
{
    CommHistory::EventModel events;
    QList<CommHistory::Group> groups;
    if (!events.databaseIO().getGroups(sent.account, sent.chat, groups) || groups.isEmpty())
        return std::nullopt;

    const QDateTime sentAt = QDateTime::fromMSecsSinceEpoch(qint64(sent.sentAt / 1000) * 1000);
    CommHistory::Event event;
    event.setType(CommHistory::Event::IMEvent);
    event.setDirection(CommHistory::Event::Outbound);
    event.setStatus(CommHistory::Event::SentStatus);
    event.setIsRead(true);
    event.setLocalUid(sent.account);
    event.setRecipients(CommHistory::Recipient(sent.account, sent.chat));
    event.setGroupId(groups.first().id());
    event.setFreeText(sent.text);
    event.setMessageToken(sent.token);
    event.setStartTime(sentAt);
    event.setEndTime(sentAt);
    if (!events.addEvent(event))
        return std::nullopt;
    return event.id();
}

std::optional<QString> HistoryWriter::text(const QString &token)
{
    CommHistory::EventModel events;
    CommHistory::Event event;
    if (!events.databaseIO().getEventByMessageToken(token, event) || !event.isValid())
        return std::nullopt;
    return event.freeText();
}

bool HistoryWriter::replaceText(const QString &token, const QString &text)
{
    CommHistory::EventModel events;
    CommHistory::Event event;
    if (!events.databaseIO().getEventByMessageToken(token, event) || !event.isValid())
        return false;
    event.setFreeText(text);
    return events.modifyEvent(event);
}

bool HistoryWriter::ensureRoom(const QString &account, const QString &group, const QString &title)
{
    CommHistory::GroupModel groups;
    QList<CommHistory::Group> existing;
    if (!groups.databaseIO().getGroups(account, group, existing))
        return false;
    if (std::any_of(existing.cbegin(), existing.cend(), [](const CommHistory::Group &known) {
            return known.chatType() == CommHistory::Group::ChatTypeRoom;
        }))
        return true;
    CommHistory::Group room;
    room.setLocalUid(account);
    room.setRecipients(CommHistory::Recipient(account, group));
    room.setChatType(CommHistory::Group::ChatTypeRoom);
    room.setChatName(title);
    return groups.addGroup(room);
}
