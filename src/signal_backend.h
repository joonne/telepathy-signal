#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// One Signal account's connection, implemented in Rust on top of Presage.
typedef struct SignalBackend SignalBackend;

// Values of SignalBackendCallbacks.failed.
enum {
    SIGNAL_FAILURE_NOT_REGISTERED = 0,
    SIGNAL_FAILURE_UNREACHABLE = 1,
};

// Values of SignalBackendCallbacks.send_failed.
enum {
    SIGNAL_SEND_TEMPORARY = 0,
    SIGNAL_SEND_PERMANENT = 1,
};

// Values of SignalBackendCallbacks.receipt.
enum {
    SIGNAL_RECEIPT_DELIVERED = 0,
    SIGNAL_RECEIPT_READ = 1,
};

// A file to send; file_name may be NULL.
typedef struct {
    const uint8_t *data;
    size_t size;
    const char *content_type;
    const char *file_name;
} SignalFile;

// An attachment saved on the phone: its path and MIME type.
typedef struct {
    const char *path;
    const char *content_type;
} SignalSavedFile;

// What a received reply quotes: its author (NULL for us), when it was sent,
// and its text on one line.
typedef struct {
    const char *author;
    uint64_t sent_at;
    const char *text;
} SignalQuote;

// Values of SignalGroup.membership.
enum {
    SIGNAL_GROUP_MEMBER = 0,
    SIGNAL_GROUP_INVITED = 1, // invited by our account: can be accepted
    SIGNAL_GROUP_INVITED_BY_NUMBER = 2, // invited by our number: can only be declined
};

// A group member's role, Telepathy's Member_Role (0 member, 1 administrator),
// and their title; empty when they have none.
typedef struct {
    const char *id; // the member's ACI
    int32_t role;
    const char *title;
} SignalGroupMember;

// A stored group; title and description are empty when the group has none.
// members are the other members' ACIs while we are a member, and roles the
// members who are admins or have a title.
typedef struct {
    const char *id; // the group's public identifier
    const char *title;
    int32_t membership;
    const char *const *members;
    size_t member_count;
    const char *description;
    const SignalGroupMember *roles;
    size_t role_count;
} SignalGroup;

// A device on our account; name is empty when it has none. The primary, this
// phone, has id 1. Times are milliseconds since the epoch.
typedef struct {
    uint32_t id;
    const char *name;
    uint64_t created;
    uint64_t last_seen;
} SignalDevice;

// Called from any thread until signal_backend_free() returns. Strings are
// UTF-8 and valid only during the call. sender, recipient and peer are ACIs;
// timestamps are milliseconds since the epoch; expire_timer is in seconds.
typedef struct {
    void *context;
    void (*connected)(void *context);
    void (*failed)(void *context, int32_t failure);
    // group is the group's public identifier, NULL for a message to us alone.
    // files are the message's attachments saved on the phone, count of them.
    // quote is what the message replies to, NULL for none.
    void (*message_received)(void *context, const char *sender, const char *group,
                             uint64_t sent_at, const char *text, uint32_t expire_timer,
                             const SignalSavedFile *files, size_t count,
                             const SignalQuote *quote);
    void (*send_failed)(void *context, const char *recipient, uint64_t sent_at,
                        int32_t failure);
    // The peer's phone got, or the peer read, our message sent at sent_at.
    void (*receipt)(void *context, const char *peer, uint64_t sent_at, int32_t kind);
    // The peer's Signal profile names them; family is NULL when they gave none.
    void (*named)(void *context, const char *peer, const char *given, const char *family);
    // Once connected: the peers in the store, those who have written to us.
    void (*listed)(void *context, const char *const *peers, size_t count);
    // The group, by its public identifier, has this title.
    void (*titled)(void *context, const char *group, const char *title);
    // The stored groups we are in or invited to, after signal_backend_list_groups()
    // or an answered invitation.
    void (*groups)(void *context, const SignalGroup *groups, size_t count);
    // Our message sent at sent_at in the chat (a peer's ACI or a group's public
    // identifier) disappears timer seconds after sending.
    void (*expiring)(void *context, const char *chat, uint64_t sent_at, uint32_t timer);
    // A peer set the disappearing timer, in seconds (0 is off), of the chat
    // with them, or of the group (its public identifier; NULL for a 1:1 chat).
    void (*timer_changed)(void *context, const char *sender, const char *group, uint64_t sent_at,
                          uint32_t timer);
    // The sender edited their message sent at sent_at, in the group (NULL for
    // a 1:1 chat) whose disappearing timer is expire_timer seconds (0 for
    // none); it now reads text, replying to quote (NULL for none).
    void (*message_edited)(void *context, const char *sender, const char *group, uint64_t sent_at,
                           const char *text, uint32_t expire_timer, const SignalQuote *quote);
    // A message sent at sent_at was deleted for everyone, named as the
    // history names it: by its sender, or ours by its chat (a peer or a group).
    void (*message_deleted)(void *context, const char *chat, uint64_t sent_at);
    // The sender reacted with emoji to target_author's message sent at
    // target_sent_at, in the group (NULL for a 1:1 chat) whose disappearing
    // timer is expire_timer seconds (0 for none).
    void (*reacted)(void *context, const char *sender, const char *group, uint64_t sent_at,
                    const char *emoji, const char *target_author, uint64_t target_sent_at,
                    uint32_t expire_timer);
    // The peer's profile picture: size bytes at data, named by token (its
    // SHA-256 in hex). The bytes are only valid during the call.
    void (*avatar)(void *context, const char *peer, const char *token, const uint8_t *data,
                   size_t size);
    // After signal_backend_discover(): these count numbers, as given, are on
    // Signal, the accounts' ACIs at the same index. Not called when Signal
    // could not be asked.
    void (*discovered)(void *context, const char *const *numbers, const char *const *accounts,
                       size_t count);
    // Each of the count linked IDs (a PNI or an ACI) belongs to the chat at
    // the same index in chats: a request for the ID is for that chat. Called
    // with every link: before connected if there are any, and whenever a link
    // changes.
    void (*linked)(void *context, const char *const *ids, const char *const *chats, size_t count);
    // After signal_backend_list_devices(), and after linking or unlinking:
    // the devices on our account, this phone included.
    void (*devices)(void *context, const SignalDevice *devices, size_t count);
    // After signal_backend_link_device(): whether the device is now linked.
    void (*device_linked)(void *context, bool linked);
    // Our message sent on another of our devices, such as Signal Desktop, as
    // message_received gives one: sender is the peer it went to (an ACI or a
    // PNI), or our own ACI for a message to the group.
    void (*sent_elsewhere)(void *context, const char *sender, const char *group,
                           uint64_t sent_at, const char *text, uint32_t expire_timer,
                           const SignalSavedFile *files, size_t count, const SignalQuote *quote);
    // The user read the author's (an ACI or a PNI) message sent at sent_at on
    // another of our devices.
    void (*read_elsewhere)(void *context, const char *author, uint64_t sent_at);
    // Our reaction made on another of our devices, as reacted gives one:
    // sender is the peer's chat it was made in, or our own ACI in a group.
    void (*reacted_elsewhere)(void *context, const char *sender, const char *group,
                              uint64_t sent_at, const char *emoji, const char *target_author,
                              uint64_t target_sent_at, uint32_t expire_timer);
    // The sender started or stopped typing, in the group (NULL for a 1:1
    // chat).
    void (*typing)(void *context, const char *sender, const char *group, bool started);
    // A line for the log, without IDs or content.
    void (*note)(void *context, const char *line);
    // Our edit made on another of our devices, as message_edited gives one:
    // sender is the peer's chat it was made in (an ACI or a PNI), or our own
    // ACI for a message to the group.
    void (*edited_elsewhere)(void *context, const char *sender, const char *group,
                             uint64_t sent_at, const char *text, uint32_t expire_timer,
                             const SignalQuote *quote);
    // The group's picture, by its public identifier, named by its token; an
    // empty token (and no data) when the group has none.
    void (*group_picture)(void *context, const char *group, const char *token,
                          const uint8_t *data, size_t size);
} SignalBackendCallbacks;

// account is the registered phone number in E.164 form.
// With save_to_gallery, received attachments are saved where the phone's own
// apps look; without, they are kept privately, only to go with their message.
SignalBackend *signal_backend_new(const char *account, SignalBackendCallbacks callbacks,
                                  bool save_to_gallery);
void signal_backend_start(SignalBackend *backend);
void signal_backend_stop(SignalBackend *backend);
// quote_author: the sender of the message replied to (our number for ours),
// or NULL for no reply; quote_text its text.
void signal_backend_send(SignalBackend *backend, const char *recipient, uint64_t sent_at,
                         const char *text, const char *quote_author, uint64_t quote_sent_at,
                         const char *quote_text);
// The received message from sender (an ACI), sent at sent_at, reached the
// history: Signal tells the sender it was delivered.
// Files, with an optional caption (NULL for none), in one message to the chat:
// a peer's ACI or a group's public identifier. The contents are copied before
// this returns; failures name the chat.
void signal_backend_send_files(SignalBackend *backend, const char *chat, uint64_t sent_at,
                               const char *caption, const SignalFile *files, size_t count);
// group is the group's public identifier; a failure names the group.
void signal_backend_send_to_group(SignalBackend *backend, const char *group, uint64_t sent_at,
                                  const char *text, const char *quote_author,
                                  uint64_t quote_sent_at, const char *quote_text);
// Our edit, sent at sent_at, of our message sent at target_sent_at in the
// chat with a peer's ACI or a group's public identifier; an edit of our reply
// quotes again, as signal_backend_send() (quote_author null for none).
void signal_backend_send_edit(SignalBackend *backend, const char *chat, uint64_t sent_at,
                              uint64_t target_sent_at, const char *text, const char *quote_author,
                              uint64_t quote_sent_at, const char *quote_text);
// Our delete for everyone, sent at sent_at, of our message sent at
// target_sent_at in the chat with a peer's ACI or a group's public identifier.
void signal_backend_send_delete(SignalBackend *backend, const char *chat, uint64_t sent_at,
                                uint64_t target_sent_at);
// Our reaction to the message target_author sent at target_sent_at, in the
// chat with a peer's ACI or a group's public identifier; remove takes the
// emoji away. target_author is our number for our own message.
void signal_backend_send_reaction(SignalBackend *backend, const char *chat, uint64_t sent_at,
                                  const char *emoji, bool remove, const char *target_author,
                                  uint64_t target_sent_at);
void signal_backend_acknowledge(SignalBackend *backend, const char *sender, uint64_t sent_at);

// Tells the sender that the user read its message sent at sent_at.
void signal_backend_mark_read(SignalBackend *backend, const char *sender, uint64_t sent_at);
// Our profile name from the account's display name; ignored when it is the
// account's number. Uploaded once connected, if Signal has another name.
void signal_backend_set_profile_name(SignalBackend *backend, const char *display_name);
// Delete the expired message sent at sent_at in the chat (a peer's ACI or a
// group's public identifier) from the store. Ignored while not connected.
void signal_backend_forget(SignalBackend *backend, const char *chat, uint64_t sent_at);
// Once connected: find which of the count address book numbers are on Signal
// and report them through the discovered callback. Numbers without a country
// code take ours. found_before gives, for each number, what the last lookup
// found ("" if nothing): a number found by its PNI and now as an account
// links the two. Ignored while not connected.
void signal_backend_discover(SignalBackend *backend, const char *const *numbers,
                             const char *const *found_before, size_t count);
// What the last lookup found: count address book numbers, as written, and
// the accounts or PNIs they gave. Given before connecting, so a message from
// someone not found among them, bringing a profile key, repeats the lookup.
void signal_backend_found(SignalBackend *backend, const char *const *numbers,
                          const char *const *accounts, size_t count);
// Once connected: report the groups through the groups callback.
void signal_backend_list_groups(SignalBackend *backend);
// Answer the invitation of the group with this public identifier; the groups
// callback then reports the groups as they are.
void signal_backend_accept_invitation(SignalBackend *backend, const char *group);
void signal_backend_decline_invitation(SignalBackend *backend, const char *group);
// Once connected: report the devices through the devices callback.
void signal_backend_list_devices(SignalBackend *backend);
// Link the device showing this link, its QR code's text
// ("sgnl://linkdevice?uuid=…&pub_key=…"), giving it our account; the
// device_linked callback tells how it went, also when not connected.
void signal_backend_link_device(SignalBackend *backend, const char *url);
// Unlink the device with this id; the devices callback then reports the rest.
void signal_backend_unlink_device(SignalBackend *backend, uint32_t id);
// The user started or stopped typing in the chat: a peer's ACI or a group's
// public identifier. Sent only to devices online now; not told if it fails.
void signal_backend_send_typing(SignalBackend *backend, const char *chat, bool started);
// No callback runs after this returns.
void signal_backend_free(SignalBackend *backend);

#ifdef __cplusplus
}
#endif
