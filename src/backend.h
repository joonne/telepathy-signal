#pragma once

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QMap>
#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>
#include <memory>

#include "peername.h"

// A text message from a Signal peer, to us or to a group.
// An attachment saved on the phone.
struct SavedFile
{
    QString path;
    QString contentType; // MIME type
};

// The message a received reply quotes.
struct IncomingQuote
{
    QString author; // as the message's sender is given; empty for ours
    quint64 sentAt = 0;
    QString text; // on one line
};

struct IncomingMessage
{
    QString sender; // the peer's ACI, or the PNI of the chat it answered
    QString group; // the group's public identifier; empty for a message to us alone
    quint64 sentAt = 0; // Signal timestamp: milliseconds since the epoch
    QString text;
    uint expireTimer = 0; // seconds; 0 when the chat has no disappearing messages
    QList<SavedFile> files; // its attachments saved on the phone, in the order sent
    std::optional<IncomingQuote> quote; // what it replies to, if anything
};

// A text message to a Signal peer or to a group.
// The message a reply quotes.
struct QuoteToSend
{
    QString author; // the ID its sender has here: our number for ours
    quint64 sentAt = 0;
    QString text; // empty for none
};

struct OutgoingMessage
{
    QString recipient; // the peer's ACI; empty for a message to a group
    QString group; // the group's public identifier; empty for a message to one peer
    quint64 sentAt = 0; // Signal timestamp: milliseconds since the epoch
    QString text;
    std::optional<QuoteToSend> quote; // the message replied to, if any
};

// Our reaction to a message: the emoji given, or taken away with remove.
struct ReactionToSend
{
    QString emoji;
    bool remove = false;
    QString targetAuthor; // the ID the message's sender has here: our number for ours
    quint64 targetSentAt = 0;
};

// A file to send, read from what the share plugin handed over.
struct SharedFile
{
    QByteArray contents;
    QString contentType;
    QString fileName;
};

// A peer set a chat's disappearing timer.
struct TimerChange
{
    QString sender; // the peer's ACI, or the PNI of the chat it answered
    QString group; // the group's public identifier; empty for a 1:1 chat
    quint64 sentAt = 0;
    uint timer = 0; // seconds; 0 is off
};

// A peer reacted to a message.
struct Reaction
{
    QString sender; // the reactor's ACI
    QString group; // the group's public identifier; empty for a 1:1 chat
    quint64 sentAt = 0;
    QString emoji;
    QString targetAuthor; // the reacted message's author's ACI
    quint64 targetSentAt = 0;
    uint expireTimer = 0; // the chat's disappearing timer in seconds; 0 for none
};

// A stored Signal group, as the account page lists it.
struct GroupEntry
{
    enum class Membership {
        Member,
        Invited, // invited by our account
        InvitedByNumber, // invited by our number: accepted as our account
    };

    QString id; // the group's public identifier
    QString title; // empty when the group has none
    QString description; // empty when the group has none
    Membership membership = Membership::Member;
    QStringList members; // the other members, as peers, while we are one
    QHash<QString, uint> roles; // Member_Role of the members who have one
    QHash<QString, QString> titles; // the members' titles, of those who have one
};

// A device on our account, as the account page lists it. The primary, this
// phone, has id 1.
struct DeviceEntry
{
    uint id = 0;
    QString name; // empty when it has none
    quint64 created = 0; // when it was linked, ms since the epoch
    quint64 lastSeen = 0; // ms since the epoch
};

// The Signal side of one connection: Presage behind a C interface on the
// device, a fake in tests.
class Backend : public QObject
{
    Q_OBJECT

public:
    enum class Failure {
        // No registered Signal store for the account, or Signal no longer
        // accepts it (for example after the number moved to another phone).
        NotRegistered,
        Unreachable,
    };

    enum class SendFailure {
        Temporary, // worth retrying, for example no network
        Permanent,
    };

    // What became of a message we sent.
    enum class Receipt {
        Delivered, // the peer's phone got it
        Read,
    };

    using QObject::QObject;

    virtual void start() = 0;
    virtual void stop() = 0;
    virtual void send(const OutgoingMessage &message) = 0;
    // The received message from sender, sent at sentAt, is in the history.
    virtual void acknowledge(const QString &sender, quint64 sentAt) = 0;
    // Tells the sender that the user read its message sent at sentAt.
    virtual void markRead(const QString &sender, quint64 sentAt) = 0;
    // Our profile name from the account's display name; ignored when it is
    // the account's number.
    virtual void setProfileName(const QString &displayName) = 0;
    // Report the stored groups through groupsListed(), once connected.
    virtual void listGroups() = 0;
    // Delete the expired message sent at sentAt in the chat (a peer's ACI or a
    // group's public identifier) from the store, while connected.
    virtual void forget(const QString &chat, quint64 sentAt) = 0;
    // Files, with a caption (empty for none), in one message to the chat: a
    // peer's ACI or a group's public identifier. Failures name the chat.
    virtual void sendFiles(const QString &chat, quint64 sentAt, const QList<SharedFile> &files,
                           const QString &caption) = 0;
    // Find which address book numbers are on Signal, once connected; the
    // answer comes through discovered().
    // foundBefore: what the last lookup found, by number.
    virtual void discover(const QStringList &numbers, const QMap<QString, QString> &foundBefore) = 0;
    // What the last lookup found, by number, given before start(): a message
    // from someone not found there, bringing their profile key, repeats it.
    virtual void found(const QMap<QString, QString> &found) = 0;
    virtual void acceptInvitation(const QString &group) = 0;
    virtual void declineInvitation(const QString &group) = 0;
    // Once connected: report the devices on our account through devicesListed().
    virtual void listDevices() = 0;
    // Link the device showing this link (its QR code's text); deviceLinked()
    // tells how it went, also when not connected.
    virtual void linkDevice(const QString &url) = 0;
    // Unlink the device; devicesListed() then reports the rest.
    virtual void unlinkDevice(uint id) = 0;
    // The user started or stopped typing in the chat: a peer's ACI or a
    // group's public identifier.
    virtual void sendTyping(const QString &chat, bool started) = 0;
    // Our edit, sent at sentAt, of our message sent at targetSentAt in the
    // chat: a peer's ACI or a group's public identifier; an edit of our reply
    // quotes again. Failures name the chat.
    virtual void sendEdit(const QString &chat, quint64 sentAt, quint64 targetSentAt,
                          const QString &text, const std::optional<QuoteToSend> &quote) = 0;
    // Our delete for everyone, sent at sentAt, of our message sent at
    // targetSentAt in the chat: a peer's ACI or a group's public identifier.
    // Failures name the chat.
    virtual void sendDelete(const QString &chat, quint64 sentAt, quint64 targetSentAt) = 0;
    // Our reaction, sent at sentAt, in the chat: a peer's ACI or a group's
    // public identifier. Failures name the chat.
    virtual void sendReaction(const QString &chat, quint64 sentAt,
                              const ReactionToSend &reaction) = 0;

Q_SIGNALS:
    void connected();
    void failed(Backend::Failure failure);
    void messageReceived(const IncomingMessage &message);
    void sendFailed(const QString &recipient, quint64 sentAt, Backend::SendFailure failure);
    void receiptReceived(const QString &peer, quint64 sentAt, Backend::Receipt receipt);
    void peerNamed(const QString &peer, const PeerName &name);
    // The peer's profile picture, named by token (its SHA-256 in hex).
    void avatarReceived(const QString &peer, const QString &token, const QByteArray &picture);
    // The group's picture, named by token; an empty token when it has none.
    void groupPictureReceived(const QString &group, const QString &token,
                              const QByteArray &picture);
    // Once connected: the peers who have written to us, by ACI.
    void peersListed(const QStringList &peers);
    void groupTitled(const QString &group, const QString &title);
    void groupsListed(const QList<GroupEntry> &groups);
    // Our message sent at sentAt in the chat (a peer's ACI or a group's public
    // identifier) disappears timer seconds after sending.
    void sentExpiring(const QString &chat, quint64 sentAt, uint timer);
    void timerChanged(const TimerChange &change);
    // The sender (an ACI) edited their message sent at sentAt, in its group if
    // any; it now reads text.
    void messageEdited(const IncomingMessage &edit);
    // The sender deleted their message sent at sentAt for everyone.
    void messageDeleted(const QString &sender, quint64 sentAt);
    void reacted(const Reaction &reaction);
    // These address book numbers, as given to discover(), are on Signal:
    // number to ACI. Not emitted when Signal could not be asked.
    void discovered(const QMap<QString, QString> &found);
    // Each linked ID (a PNI or an ACI) to the chat it is kept under, every
    // link: before connected if there are any, and whenever a link changes.
    void linked(const QMap<QString, QString> &chats);
    // Our message sent on another of our devices, such as Signal Desktop:
    // message.sender is the peer it went to; a group's has message.group.
    void sentElsewhere(const IncomingMessage &message);
    // Our edit made on another of our devices, of our message sent at
    // sentAt, named as sentElsewhere names our messages; it now reads text.
    void editedElsewhere(const IncomingMessage &edit);
    // The sender started or stopped typing in the group (empty for a 1:1
    // chat).
    void typing(const QString &sender, const QString &group, bool started);
    // Our reaction made on another device: reaction.sender is the peer's
    // chat it was made in; a group's has reaction.group.
    void reactedElsewhere(const Reaction &reaction);
    // The user read the author's message sent at sentAt on another device.
    void readElsewhere(const QString &author, quint64 sentAt);
    void devicesListed(const QList<DeviceEntry> &devices);
    void deviceLinked(bool linked);
};

Q_DECLARE_METATYPE(IncomingMessage)
Q_DECLARE_METATYPE(PeerName)
Q_DECLARE_METATYPE(GroupEntry)
Q_DECLARE_METATYPE(TimerChange)
Q_DECLARE_METATYPE(Reaction)
Q_DECLARE_METATYPE(QList<GroupEntry>)
Q_DECLARE_METATYPE(DeviceEntry)
Q_DECLARE_METATYPE(QList<DeviceEntry>)
Q_DECLARE_METATYPE(Backend::Failure)
Q_DECLARE_METATYPE(Backend::SendFailure)
Q_DECLARE_METATYPE(Backend::Receipt)

// A backend for the account; with saveToGallery, received media are saved
// where the phone's own apps look.
using BackendFactory =
    std::function<std::unique_ptr<Backend>(const QString &account, bool saveToGallery)>;
