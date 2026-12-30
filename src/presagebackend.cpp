#include "presagebackend.h"

#include <QLoggingCategory>

#include <vector>

#include "handles.h"

namespace {

Q_LOGGING_CATEGORY(lcBackend, "telepathy.signal.backend", QtInfoMsg)

PresageBackend *backendFor(void *context)
{
    return static_cast<PresageBackend *>(context);
}

void onConnected(void *context)
{
    Q_EMIT backendFor(context)->connected();
}

// Any code but a missing registration ends the connection as unreachable.
Backend::Failure failureFrom(int32_t code)
{
    return code == SIGNAL_FAILURE_NOT_REGISTERED ? Backend::Failure::NotRegistered
                                                 : Backend::Failure::Unreachable;
}

void onFailed(void *context, int32_t code)
{
    Q_EMIT backendFor(context)->failed(failureFrom(code));
}

// A message from the backend; none when its sender or group is not valid.
std::optional<IncomingMessage> incomingFrom(const char *sender, const char *group, uint64_t sentAt,
                                            const char *text, uint32_t expireTimer)
{
    const std::optional<QString> id = parsePeer(QString::fromUtf8(sender));
    const std::optional<QString> groupId =
        group ? parseGroupId(QString::fromUtf8(group)) : std::optional<QString>(QString());
    if (!id || !groupId)
        return std::nullopt;
    IncomingMessage message;
    message.sender = *id;
    message.group = *groupId;
    message.sentAt = sentAt;
    message.text = QString::fromUtf8(text);
    message.expireTimer = expireTimer;
    return message;
}

// What the message quotes: none for no quote, or an author that is no peer.
std::optional<IncomingQuote> quoteFrom(const SignalQuote *quote)
{
    if (!quote)
        return std::nullopt;
    IncomingQuote quoted;
    if (quote->author) {
        const std::optional<QString> author = parsePeer(QString::fromUtf8(quote->author));
        if (!author)
            return std::nullopt;
        quoted.author = *author;
    }
    quoted.sentAt = quote->sent_at;
    quoted.text = QString::fromUtf8(quote->text);
    return quoted;
}

// The message with its saved files and quote; none when its sender or group
// is not valid.
std::optional<IncomingMessage> messageFrom(const char *sender, const char *group, uint64_t sentAt,
                                           const char *text, uint32_t expireTimer,
                                           const SignalSavedFile *files, size_t count,
                                           const SignalQuote *quote)
{
    std::optional<IncomingMessage> message = incomingFrom(sender, group, sentAt, text, expireTimer);
    if (!message)
        return std::nullopt;
    message->quote = quoteFrom(quote);
    for (size_t i = 0; i < count; ++i)
        message->files << SavedFile{QString::fromUtf8(files[i].path),
                                    QString::fromUtf8(files[i].content_type)};
    return message;
}

void onMessageReceived(void *context, const char *sender, const char *group, uint64_t sentAt,
                       const char *text, uint32_t expireTimer, const SignalSavedFile *files,
                       size_t count, const SignalQuote *quote)
{
    if (const auto message =
            messageFrom(sender, group, sentAt, text, expireTimer, files, count, quote))
        Q_EMIT backendFor(context)->messageReceived(*message);
}

void onSentElsewhere(void *context, const char *sender, const char *group, uint64_t sentAt,
                     const char *text, uint32_t expireTimer, const SignalSavedFile *files,
                     size_t count, const SignalQuote *quote)
{
    if (const auto message =
            messageFrom(sender, group, sentAt, text, expireTimer, files, count, quote))
        Q_EMIT backendFor(context)->sentElsewhere(*message);
}

// Any code but a temporary failure is final.
Backend::SendFailure sendFailureFrom(int32_t code)
{
    return code == SIGNAL_SEND_TEMPORARY ? Backend::SendFailure::Temporary
                                         : Backend::SendFailure::Permanent;
}

// The recipient is a peer's ACI or PNI, or a group's public identifier.
void onSendFailed(void *context, const char *recipient, uint64_t sentAt, int32_t code)
{
    if (const std::optional<QString> target = parseChat(QString::fromUtf8(recipient)))
        Q_EMIT backendFor(context)->sendFailed(*target, sentAt, sendFailureFrom(code));
}

std::optional<Backend::Receipt> receiptFrom(int32_t kind)
{
    switch (kind) {
    case SIGNAL_RECEIPT_DELIVERED:
        return Backend::Receipt::Delivered;
    case SIGNAL_RECEIPT_READ:
        return Backend::Receipt::Read;
    }
    return std::nullopt;
}

void onReceipt(void *context, const char *peer, uint64_t sentAt, int32_t kind)
{
    const std::optional<QString> id = parsePeer(QString::fromUtf8(peer));
    const std::optional<Backend::Receipt> receipt = receiptFrom(kind);
    if (!id || !receipt)
        return;
    Q_EMIT backendFor(context)->receiptReceived(*id, sentAt, *receipt);
}

void onNamed(void *context, const char *peer, const char *given, const char *family)
{
    const std::optional<QString> id = parsePeer(QString::fromUtf8(peer));
    if (!id)
        return;
    Q_EMIT backendFor(context)->peerNamed(
        *id, PeerName{QString::fromUtf8(given), family ? QString::fromUtf8(family) : QString()});
}

void onDiscovered(void *context, const char *const *numbers, const char *const *accounts,
                  size_t count)
{
    QMap<QString, QString> found;
    for (size_t i = 0; i < count; ++i) {
        if (const std::optional<QString> peer = parsePeer(QString::fromUtf8(accounts[i])))
            found.insert(QString::fromUtf8(numbers[i]), *peer);
    }
    Q_EMIT backendFor(context)->discovered(found);
}

void onLinked(void *context, const char *const *ids, const char *const *chats, size_t count)
{
    QMap<QString, QString> linked;
    for (size_t i = 0; i < count; ++i) {
        const std::optional<QString> id = parsePeer(QString::fromUtf8(ids[i]));
        const std::optional<QString> chat = parsePeer(QString::fromUtf8(chats[i]));
        if (id && chat)
            linked.insert(*id, *chat);
    }
    Q_EMIT backendFor(context)->linked(linked);
}

void onListed(void *context, const char *const *peers, size_t count)
{
    QStringList listedPeers;
    for (size_t i = 0; i < count; ++i) {
        if (const std::optional<QString> id = parsePeer(QString::fromUtf8(peers[i])))
            listedPeers << *id;
    }
    Q_EMIT backendFor(context)->peersListed(listedPeers);
}

void onTitled(void *context, const char *group, const char *title)
{
    const std::optional<QString> groupId = parseGroupId(QString::fromUtf8(group));
    if (!groupId)
        return;
    Q_EMIT backendFor(context)->groupTitled(*groupId, QString::fromUtf8(title));
}

std::optional<GroupEntry::Membership> membershipFrom(int32_t code)
{
    switch (code) {
    case SIGNAL_GROUP_MEMBER:
        return GroupEntry::Membership::Member;
    case SIGNAL_GROUP_INVITED:
        return GroupEntry::Membership::Invited;
    case SIGNAL_GROUP_INVITED_BY_NUMBER:
        return GroupEntry::Membership::InvitedByNumber;
    }
    return std::nullopt;
}

void onGroups(void *context, const SignalGroup *groups, size_t count)
{
    QList<GroupEntry> entries;
    for (size_t i = 0; i < count; ++i) {
        const std::optional<QString> id = parseGroupId(QString::fromUtf8(groups[i].id));
        const std::optional<GroupEntry::Membership> membership = membershipFrom(groups[i].membership);
        if (!id || !membership)
            continue;
        GroupEntry entry;
        entry.id = *id;
        entry.title = QString::fromUtf8(groups[i].title);
        entry.description = QString::fromUtf8(groups[i].description);
        entry.membership = *membership;
        for (size_t m = 0; m < groups[i].member_count; ++m) {
            if (const std::optional<QString> member = parsePeer(QString::fromUtf8(groups[i].members[m])))
                entry.members << *member;
        }
        for (size_t r = 0; r < groups[i].role_count; ++r) {
            const SignalGroupMember &role = groups[i].roles[r];
            const std::optional<QString> member = parsePeer(QString::fromUtf8(role.id));
            if (!member)
                continue;
            if (role.role != 0)
                entry.roles.insert(*member, uint(role.role));
            if (*role.title)
                entry.titles.insert(*member, QString::fromUtf8(role.title));
        }
        entries << entry;
    }
    Q_EMIT backendFor(context)->groupsListed(entries);
}

void onExpiring(void *context, const char *chat, uint64_t sentAt, uint32_t timer)
{
    if (const std::optional<QString> target = parseChat(QString::fromUtf8(chat)))
        Q_EMIT backendFor(context)->sentExpiring(*target, sentAt, timer);
}

void onTimerChanged(void *context, const char *sender, const char *group, uint64_t sentAt,
                    uint32_t timer)
{
    const std::optional<QString> id = parsePeer(QString::fromUtf8(sender));
    const std::optional<QString> groupId =
        group ? parseGroupId(QString::fromUtf8(group)) : std::optional<QString>(QString());
    if (!id || !groupId)
        return;
    TimerChange change;
    change.sender = *id;
    change.group = *groupId;
    change.sentAt = sentAt;
    change.timer = timer;
    Q_EMIT backendFor(context)->timerChanged(change);
}

void onMessageEdited(void *context, const char *sender, const char *group, uint64_t sentAt,
                     const char *text, uint32_t expireTimer, const SignalQuote *quote)
{
    if (auto edit = incomingFrom(sender, group, sentAt, text, expireTimer)) {
        edit->quote = quoteFrom(quote);
        Q_EMIT backendFor(context)->messageEdited(*edit);
    }
}

void onEditedElsewhere(void *context, const char *sender, const char *group, uint64_t sentAt,
                       const char *text, uint32_t expireTimer, const SignalQuote *quote)
{
    if (auto edit = incomingFrom(sender, group, sentAt, text, expireTimer)) {
        edit->quote = quoteFrom(quote);
        Q_EMIT backendFor(context)->editedElsewhere(*edit);
    }
}

void onMessageDeleted(void *context, const char *chat, uint64_t sentAt)
{
    if (const std::optional<QString> id = parseChat(QString::fromUtf8(chat)))
        Q_EMIT backendFor(context)->messageDeleted(*id, sentAt);
}

// A reaction from the backend; none when an ID in it is not valid.
std::optional<Reaction> reactionFrom(const char *sender, const char *group, uint64_t sentAt,
                                     const char *emoji, const char *targetAuthor,
                                     uint64_t targetSentAt, uint32_t expireTimer)
{
    const std::optional<QString> id = parsePeer(QString::fromUtf8(sender));
    const std::optional<QString> author = parsePeer(QString::fromUtf8(targetAuthor));
    const std::optional<QString> groupId =
        group ? parseGroupId(QString::fromUtf8(group)) : std::optional<QString>(QString());
    if (!id || !author || !groupId)
        return std::nullopt;
    Reaction reaction;
    reaction.sender = *id;
    reaction.group = *groupId;
    reaction.sentAt = sentAt;
    reaction.emoji = QString::fromUtf8(emoji);
    reaction.targetAuthor = *author;
    reaction.targetSentAt = targetSentAt;
    reaction.expireTimer = expireTimer;
    return reaction;
}

void onReacted(void *context, const char *sender, const char *group, uint64_t sentAt,
               const char *emoji, const char *targetAuthor, uint64_t targetSentAt,
               uint32_t expireTimer)
{
    if (const auto reaction =
            reactionFrom(sender, group, sentAt, emoji, targetAuthor, targetSentAt, expireTimer))
        Q_EMIT backendFor(context)->reacted(*reaction);
}

void onReactedElsewhere(void *context, const char *sender, const char *group, uint64_t sentAt,
                        const char *emoji, const char *targetAuthor, uint64_t targetSentAt,
                        uint32_t expireTimer)
{
    if (const auto reaction =
            reactionFrom(sender, group, sentAt, emoji, targetAuthor, targetSentAt, expireTimer))
        Q_EMIT backendFor(context)->reactedElsewhere(*reaction);
}

void onAvatar(void *context, const char *peer, const char *token, const uint8_t *data,
              size_t size)
{
    const std::optional<QString> id = parsePeer(QString::fromUtf8(peer));
    if (!id)
        return;
    // The bytes are the back end's only during the call.
    Q_EMIT backendFor(context)->avatarReceived(
        *id, QString::fromUtf8(token),
        QByteArray(reinterpret_cast<const char *>(data), int(size)));
}

void onGroupPicture(void *context, const char *group, const char *token, const uint8_t *data,
                    size_t size)
{
    const std::optional<QString> id = parseGroupId(QString::fromUtf8(group));
    if (!id)
        return;
    // The bytes are the back end's only during the call.
    Q_EMIT backendFor(context)->groupPictureReceived(
        *id, QString::fromUtf8(token),
        QByteArray(reinterpret_cast<const char *>(data), int(size)));
}

void onDevices(void *context, const SignalDevice *devices, size_t count)
{
    QList<DeviceEntry> entries;
    for (size_t i = 0; i < count; ++i) {
        DeviceEntry entry;
        entry.id = devices[i].id;
        entry.name = QString::fromUtf8(devices[i].name);
        entry.created = devices[i].created;
        entry.lastSeen = devices[i].last_seen;
        entries << entry;
    }
    Q_EMIT backendFor(context)->devicesListed(entries);
}

void onDeviceLinked(void *context, bool linked)
{
    Q_EMIT backendFor(context)->deviceLinked(linked);
}

void onReadElsewhere(void *context, const char *author, uint64_t sentAt)
{
    if (const std::optional<QString> id = parsePeer(QString::fromUtf8(author)))
        Q_EMIT backendFor(context)->readElsewhere(*id, sentAt);
}

void onTyping(void *context, const char *sender, const char *group, bool started)
{
    const std::optional<QString> id = parsePeer(QString::fromUtf8(sender));
    const std::optional<QString> groupId =
        group ? parseGroupId(QString::fromUtf8(group)) : std::optional<QString>(QString());
    if (id && groupId)
        Q_EMIT backendFor(context)->typing(*id, *groupId, started);
}

void onNote(void *, const char *line)
{
    qCInfo(lcBackend).noquote() << QString::fromUtf8(line);
}

SignalBackendCallbacks callbacksFor(PresageBackend *backend)
{
    return {backend,    onConnected,    onFailed,        onMessageReceived, onSendFailed,
            onReceipt,  onNamed,        onListed,        onTitled,          onGroups,
            onExpiring, onTimerChanged, onMessageEdited, onMessageDeleted,  onReacted,
            onAvatar,   onDiscovered,   onLinked,        onDevices,         onDeviceLinked,
            onSentElsewhere, onReadElsewhere, onReactedElsewhere, onTyping, onNote,
            onEditedElsewhere, onGroupPicture};
}

} // namespace

PresageBackend::PresageBackend(const QString &account, bool saveToGallery)
    : m_backend(signal_backend_new(account.toUtf8().constData(), callbacksFor(this), saveToGallery))
{
    // Callbacks emit on a Presage thread; receivers here get them queued.
    qRegisterMetaType<IncomingMessage>();
    qRegisterMetaType<PeerName>();
    qRegisterMetaType<TimerChange>();
    qRegisterMetaType<Reaction>();
    qRegisterMetaType<QList<GroupEntry>>();
    qRegisterMetaType<QList<DeviceEntry>>();
    qRegisterMetaType<QMap<QString, QString>>();
    qRegisterMetaType<Backend::Failure>();
    qRegisterMetaType<Backend::SendFailure>();
    qRegisterMetaType<Backend::Receipt>();
}

PresageBackend::~PresageBackend()
{
    signal_backend_free(m_backend);
}

void PresageBackend::start()
{
    signal_backend_start(m_backend);
}

void PresageBackend::stop()
{
    signal_backend_stop(m_backend);
}

void PresageBackend::markRead(const QString &sender, quint64 sentAt)
{
    signal_backend_mark_read(m_backend, sender.toUtf8().constData(), sentAt);
}

void PresageBackend::acknowledge(const QString &sender, quint64 sentAt)
{
    signal_backend_acknowledge(m_backend, sender.toUtf8().constData(), sentAt);
}

void PresageBackend::setProfileName(const QString &displayName)
{
    signal_backend_set_profile_name(m_backend, displayName.toUtf8().constData());
}

void PresageBackend::forget(const QString &chat, quint64 sentAt)
{
    signal_backend_forget(m_backend, chat.toUtf8().constData(), sentAt);
}

void PresageBackend::sendFiles(const QString &chat, quint64 sentAt,
                               const QList<SharedFile> &files, const QString &caption)
{
    // The UTF-8 strings must live until the call returns; the back end copies.
    QList<QByteArray> strings;
    std::vector<SignalFile> signalFiles;
    for (const SharedFile &file : files) {
        strings << file.contentType.toUtf8() << file.fileName.toUtf8();
        signalFiles.push_back({reinterpret_cast<const uint8_t *>(file.contents.constData()),
                               size_t(file.contents.size()), strings[strings.size() - 2].constData(),
                               file.fileName.isEmpty() ? nullptr : strings.last().constData()});
    }
    const QByteArray captionText = caption.toUtf8();
    signal_backend_send_files(m_backend, chat.toUtf8().constData(), sentAt,
                              caption.isEmpty() ? nullptr : captionText.constData(),
                              signalFiles.data(), signalFiles.size());
}

void PresageBackend::listGroups()
{
    signal_backend_list_groups(m_backend);
}


namespace {
// Strings as UTF-8 C strings, alive as long as this is.
class CStrings
{
public:
    explicit CStrings(const QStringList &strings)
    {
        for (const QString &string : strings)
            m_utf8.push_back(string.toUtf8());
        for (const QByteArray &utf8 : m_utf8)
            m_pointers.push_back(utf8.constData());
    }
    const char *const *data() const { return m_pointers.data(); }
    size_t size() const { return m_pointers.size(); }

private:
    std::vector<QByteArray> m_utf8;
    std::vector<const char *> m_pointers;
};
} // namespace

void PresageBackend::discover(const QStringList &numbers,
                              const QMap<QString, QString> &foundBefore)
{
    QStringList before;
    for (const QString &number : numbers)
        before.append(foundBefore.value(number));
    const CStrings cNumbers(numbers);
    const CStrings cBefore(before);
    signal_backend_discover(m_backend, cNumbers.data(), cBefore.data(), cNumbers.size());
}

void PresageBackend::found(const QMap<QString, QString> &found)
{
    const CStrings numbers(found.keys());
    const CStrings accounts(found.values());
    signal_backend_found(m_backend, numbers.data(), accounts.data(), numbers.size());
}

void PresageBackend::acceptInvitation(const QString &group)
{
    signal_backend_accept_invitation(m_backend, group.toUtf8().constData());
}

void PresageBackend::declineInvitation(const QString &group)
{
    signal_backend_decline_invitation(m_backend, group.toUtf8().constData());
}

void PresageBackend::listDevices()
{
    signal_backend_list_devices(m_backend);
}

void PresageBackend::linkDevice(const QString &url)
{
    signal_backend_link_device(m_backend, url.toUtf8().constData());
}

void PresageBackend::unlinkDevice(uint id)
{
    signal_backend_unlink_device(m_backend, id);
}

void PresageBackend::sendReaction(const QString &chat, quint64 sentAt,
                                  const ReactionToSend &reaction)
{
    signal_backend_send_reaction(m_backend, chat.toUtf8().constData(), sentAt,
                                 reaction.emoji.toUtf8().constData(), reaction.remove,
                                 reaction.targetAuthor.toUtf8().constData(),
                                 reaction.targetSentAt);
}

void PresageBackend::sendEdit(const QString &chat, quint64 sentAt, quint64 targetSentAt,
                              const QString &text, const std::optional<QuoteToSend> &quote)
{
    const QByteArray quoteAuthor = quote ? quote->author.toUtf8() : QByteArray();
    const QByteArray quoteText = quote ? quote->text.toUtf8() : QByteArray();
    signal_backend_send_edit(m_backend, chat.toUtf8().constData(), sentAt, targetSentAt,
                             text.toUtf8().constData(), quote ? quoteAuthor.constData() : nullptr,
                             quote ? quote->sentAt : 0, quoteText.constData());
}

void PresageBackend::sendDelete(const QString &chat, quint64 sentAt, quint64 targetSentAt)
{
    signal_backend_send_delete(m_backend, chat.toUtf8().constData(), sentAt, targetSentAt);
}

void PresageBackend::sendTyping(const QString &chat, bool started)
{
    signal_backend_send_typing(m_backend, chat.toUtf8().constData(), started);
}

void PresageBackend::send(const OutgoingMessage &message)
{
    const QByteArray quoteAuthor = message.quote ? message.quote->author.toUtf8() : QByteArray();
    const QByteArray quoteText = message.quote ? message.quote->text.toUtf8() : QByteArray();
    const char *author = message.quote ? quoteAuthor.constData() : nullptr;
    const quint64 quoteSentAt = message.quote ? message.quote->sentAt : 0;
    if (!message.group.isEmpty()) {
        signal_backend_send_to_group(m_backend, message.group.toUtf8().constData(),
                                     message.sentAt, message.text.toUtf8().constData(), author,
                                     quoteSentAt, quoteText.constData());
        return;
    }
    signal_backend_send(m_backend, message.recipient.toUtf8().constData(), message.sentAt,
                        message.text.toUtf8().constData(), author, quoteSentAt,
                        quoteText.constData());
}
