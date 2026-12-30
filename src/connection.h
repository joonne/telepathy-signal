#pragma once

#include <TelepathyQt/BaseConnection>

#include <QPair>
#include <QHash>
#include <QMap>
#include <QSet>

#include <memory>

#include "readreceipts.h"
#include "backend.h"
#include "discovery.h"
#include "handles.h"

class Disappearing;
class Expirer;
class TextChannel;

class SignalConnection : public Tp::BaseConnection
{
    Q_OBJECT

public:
    SignalConnection(const QDBusConnection &dbusConnection, const QString &cmName,
                     const QString &protocolName, const QVariantMap &parameters,
                     const QString &account, std::unique_ptr<Backend> backend,
                     Discovery::ReadBook readBook);
    ~SignalConnection() override;

protected:
    bool matchChannel(const Tp::BaseChannelPtr &channel, const QVariantMap &request,
                      Tp::DBusError *error) override;

private:
    void doConnect(Tp::DBusError *error);
    void onBackendConnected();
    void ensureRooms();
    void mergeLinkedChats();
    void onBackendFailed(Backend::Failure failure);
    void onDisconnectRequested();
    void onMessageReceived(const IncomingMessage &message);
    void onSentElsewhere(const IncomingMessage &message);
    void onMessageEdited(const IncomingMessage &edit);
    void onEditedElsewhere(const IncomingMessage &edit);
    void awaitReading(const IncomingMessage &message);
    void onSendFailed(const QString &recipient, quint64 sentAt, Backend::SendFailure failure);
    void onReceipt(const QString &recipient, quint64 sentAt, Backend::Receipt receipt);
    void onPeersListed(const QStringList &peers);
    void list(uint peer, const QString &id);
    void onFound(const QList<QPair<QString, BookEntry>> &peers);
    Tp::ContactInfoFieldList infoOf(uint handle) const;
    QString aliasOf(uint handle, const QString &id) const;
    QString nameOf(uint handle) const;
    Tp::ContactAttributesMap contactListAttributes(const QStringList &interfaces, bool hold,
                                                   Tp::DBusError *error);
    void onTimerChanged(const TimerChange &change);
    void onReacted(const Reaction &reaction);
    void onReactedElsewhere(const Reaction &reaction);
    void onTyping(const QString &sender, const QString &group, bool started);
    Tp::MessagePartList reactionParts(const Reaction &reaction, const QString &token, uint sender,
                                      const QString &senderId) const;
    void onPeerNamed(const QString &peer, const PeerName &name);
    void onAvatarReceived(const QString &peer, const QString &token, const QByteArray &picture);
    void reportInRoom(const QString &group, quint64 sentAt, uint reporter,
                      const QString &reporterId, Tp::DeliveryStatus status);
    void reportDelivery(const QString &recipient, quint64 sentAt, Tp::DeliveryStatus status);
    TextChannel *channelWith(uint peer);
    TextChannel *roomWith(uint room, uint sender);
    Tp::BaseChannelPtr roomFor(const QVariantMap &request, Tp::DBusError *error);
    void onGroupTitled(const QString &group, const QString &title);
    // The open room channel of a group, or none.
    TextChannel *existingRoom(const QString &group);
    Tp::UIntList handlesOf(const QStringList &peers);
    // Member roles by the members' handles.
    Tp::HandleOwnerMap rolesOf(const QHash<QString, uint> &roles);
    // Member titles by the members' handles.
    Tp::HandleIdentifierMap titlesOf(const QHash<QString, QString> &titles);
    void onAcknowledged(const QString &token);
    Tp::BaseChannelPtr channelFor(const QVariantMap &request, Tp::DBusError *error);
    QStringList inspectHandles(uint handleType, const Tp::UIntList &handles, Tp::DBusError *error);
    Tp::UIntList requestHandles(uint handleType, const QStringList &ids, Tp::DBusError *error);
    QString idFor(uint handle) const;
    QString send(const QString &recipient, const QString &text,
                 const std::optional<QuoteToSend> &quote = std::nullopt);
    QString sendToGroup(const QString &group, const QString &text,
                        const std::optional<QuoteToSend> &quote = std::nullopt);
    std::optional<QuoteToSend> fromUs(std::optional<QuoteToSend> quote) const;
    QString react(const QString &peer, const ReactionToSend &reaction);
    QString reactInGroup(const QString &group, const ReactionToSend &reaction);
    ReactionToSend fromUs(ReactionToSend reaction) const;
    QString edit(const QString &peer, quint64 targetSentAt, const QString &text,
                 const std::optional<QuoteToSend> &quote = std::nullopt);
    QString deleteOurs(const QString &chat, const QString &token, bool group);
    QString editInGroup(const QString &group, quint64 targetSentAt, const QString &text,
                        const std::optional<QuoteToSend> &quote = std::nullopt);
    bool shareFiles(const QString &chat, const QVariantMap &configuration, const QString &caption);
    quint64 nextSentAt();
    uint setPresence(const QString &status, const QString &message, Tp::DBusError *error);
    Tp::ContactAttributesMap contactAttributes(const Tp::UIntList &handles,
                                               const QStringList &interfaces, Tp::DBusError *error);

    Tp::BaseConnectionSimplePresenceInterfacePtr m_presence;
    Tp::BaseConnectionAliasingInterfacePtr m_aliasing;
    Tp::BaseConnectionContactInfoInterfacePtr m_contactInfo;
    Tp::BaseConnectionContactListInterfacePtr m_contactList;
    QObject *m_groups = nullptr;
    Expirer *m_expirer = nullptr;
    Disappearing *m_disappearing = nullptr;
    // Received messages waiting for the user to read them.
    std::unique_ptr<ReadReceipts> m_readReceipts;

    const QString m_account;
    // Our account in Mission Control, once found: the history's localUid.
    QString m_accountPath;
    // The groups we are a member of, as last listed: each gets a room in
    // the history once m_accountPath is known.
    QList<GroupEntry> m_joined;
    std::unique_ptr<Backend> m_backend;
    Handles m_handles;
    // Linked IDs to the chats they are kept under, as the back end told.
    QMap<QString, QString> m_chats;
    // Room handles for groups, keyed by their public identifier.
    Handles m_rooms;
    // Group titles by group, for rooms opened later.
    QHash<QString, QString> m_titles;
    // Each group's picture, by group, as the backend last told it.
    QHash<QString, QByteArray> m_groupPictures;
    // Signal identifies a message by its sender and timestamp. Presage does not
    // replay acknowledged messages, so remembering this connection's is enough.
    QSet<QPair<QString, quint64>> m_delivered;
    // The tokens of our messages from other devices shown this connection.
    QSet<QString> m_sentElsewhere;
    // Received media are in the gallery, not kept privately.
    bool m_saveToGallery = true;
    // Received messages the client has not stored yet, by message token.
    QHash<QString, QPair<QString, quint64>> m_unacknowledged;
    QHash<uint, PeerName> m_names;
    // Profile pictures by contact handle: token and picture.
    QHash<uint, QPair<QString, QByteArray>> m_pictures;
    Tp::BaseConnectionAvatarsInterfacePtr m_avatars;
    // Finds the address book's people on Signal; their entries by handle.
    std::unique_ptr<Discovery> m_discovery;
    QHash<uint, BookEntry> m_book;
    // The contact list: peers who have written to us.
    QSet<uint> m_listed;
    quint64 m_lastSentAt = 0;
    // Our group messages by timestamp, which receipts name, and the delivery
    // statuses already reported for them.
    QHash<quint64, QString> m_groupSends;
    QSet<QPair<quint64, uint>> m_groupReported;
};
