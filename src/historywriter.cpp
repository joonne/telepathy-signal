#include "historywriter.h"

#include <CommHistory/ConversationModel>
#include <CommHistory/DatabaseIO>
#include <CommHistory/Event>
#include <CommHistory/EventModel>
#include <CommHistory/Group>
#include <CommHistory/GroupModel>
#include <CommHistory/Recipient>
#include <CommHistory/recipienteventmodel.h>

#include "messageparts.h"

namespace {

// The account's one-to-one conversations with the chat.
QList<int> oneToOne(const QString &account, const QString &chat)
{
    QList<CommHistory::Group> groups;
    CommHistory::DatabaseIO::instance()->getGroups(account, chat, groups);
    QList<int> ids;
    for (const CommHistory::Group &group : groups) {
        if (group.chatType() == CommHistory::Group::ChatTypeP2P && group.recipients().count() == 1)
            ids << group.id();
    }
    return ids;
}

} // namespace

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

bool HistoryWriter::mergeChat(const QString &account, const QString &id, const QString &chat)
{
    const QList<int> from = oneToOne(account, id);
    if (from.isEmpty())
        return true;
    CommHistory::GroupModel groups;
    QList<int> into = oneToOne(account, chat);
    if (into.isEmpty()) {
        CommHistory::Group kept;
        kept.setLocalUid(account);
        kept.setRecipients(CommHistory::Recipient(account, chat));
        kept.setChatType(CommHistory::Group::ChatTypeP2P);
        if (!groups.addGroup(kept))
            return false;
        into << kept.id();
    }
    CommHistory::ConversationModel conversation;
    conversation.setQueryMode(CommHistory::EventModel::SyncQuery);
    if (!conversation.getEvents(from))
        return false;
    QList<CommHistory::Event> moving;
    for (int row = 0; row < conversation.rowCount(); ++row)
        moving << conversation.event(row);
    CommHistory::EventModel events;
    for (CommHistory::Event &event : moving) {
        event.setRecipients(CommHistory::Recipient(account, chat));
        if (!events.modifyEvent(event) || !events.moveEvent(event, into.first()))
            return false;
    }
    // Moving removes a conversation once its last message is gone, so only
    // one that had none is left.
    const QList<int> left = oneToOne(account, id);
    return left.isEmpty() || groups.deleteGroups(left);
}

void relinkTokens(const QString &account, const QString &id, const QString &chat,
                  QObject *context, std::function<void(bool)> done)
{
    auto *found = new CommHistory::RecipientEventModel(context);
    found->setRecipients(CommHistory::RecipientList() << CommHistory::Recipient(account, id)
                                                      << CommHistory::Recipient(account, chat));
    QObject::connect(found, &CommHistory::EventModel::modelReady, context,
                     [found, id, chat, done](bool successful) {
                         bool ok = successful;
                         CommHistory::EventModel events;
                         for (int row = 0; row < found->rowCount(); ++row) {
                             CommHistory::Event event = found->event(found->index(row, 0));
                             if (const std::optional<QString> token =
                                     relinkedToken(event.messageToken(), id, chat)) {
                                 event.setMessageToken(*token);
                                 ok = events.modifyEvent(event) && ok;
                             }
                         }
                         found->deleteLater();
                         done(ok);
                     });
    if (!found->getEvents()) {
        found->deleteLater();
        done(false);
    }
}
