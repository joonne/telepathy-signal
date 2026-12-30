//! The C interface in src/signal_backend.h.

use std::ffi::{CStr, CString, c_char, c_void};
use std::thread::JoinHandle;

use tokio::sync::mpsc;

use crate::attachment::OutgoingFile;
use crate::contact::Name;
use crate::device::Device;
use crate::group::GroupInfo;
use crate::incoming::Incoming;
use crate::outgoing::SendFailure;
use crate::presage_signal::store_path;
use crate::quote::{IncomingQuote, OutgoingQuote};
use crate::reaction::{OwnReaction, Reaction};
use crate::receipt::Kind;
use crate::session::{self, Command, Events, Failure, Opener};
use crate::timer::TimerChange;
use crate::typing::Typing;

/// SignalBackendCallbacks in signal_backend.h.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct SignalBackendCallbacks {
    pub context: *mut c_void,
    pub connected: Option<extern "C" fn(*mut c_void)>,
    pub failed: Option<extern "C" fn(*mut c_void, i32)>,
    pub message_received: Option<MessageCallback>,
    pub send_failed: Option<extern "C" fn(*mut c_void, *const c_char, u64, i32)>,
    pub receipt: Option<extern "C" fn(*mut c_void, *const c_char, u64, i32)>,
    pub named: Option<extern "C" fn(*mut c_void, *const c_char, *const c_char, *const c_char)>,
    pub listed: Option<extern "C" fn(*mut c_void, *const *const c_char, usize)>,
    pub titled: Option<extern "C" fn(*mut c_void, *const c_char, *const c_char)>,
    pub groups: Option<extern "C" fn(*mut c_void, *const SignalGroup, usize)>,
    pub expiring: Option<extern "C" fn(*mut c_void, *const c_char, u64, u32)>,
    pub timer_changed: Option<extern "C" fn(*mut c_void, *const c_char, *const c_char, u64, u32)>,
    pub message_edited: Option<EditCallback>,
    pub message_deleted: Option<extern "C" fn(*mut c_void, *const c_char, u64)>,
    pub reacted: Option<ReactionCallback>,
    pub avatar: Option<extern "C" fn(*mut c_void, *const c_char, *const c_char, *const u8, usize)>,
    pub discovered:
        Option<extern "C" fn(*mut c_void, *const *const c_char, *const *const c_char, usize)>,
    pub linked:
        Option<extern "C" fn(*mut c_void, *const *const c_char, *const *const c_char, usize)>,
    pub devices: Option<extern "C" fn(*mut c_void, *const SignalDevice, usize)>,
    pub device_linked: Option<extern "C" fn(*mut c_void, bool)>,
    pub sent_elsewhere: Option<MessageCallback>,
    pub read_elsewhere: Option<extern "C" fn(*mut c_void, *const c_char, u64)>,
    pub reacted_elsewhere: Option<ReactionCallback>,
    pub typing: Option<extern "C" fn(*mut c_void, *const c_char, *const c_char, bool)>,
    pub note: Option<extern "C" fn(*mut c_void, *const c_char)>,
    pub edited_elsewhere: Option<EditCallback>,
    pub group_picture:
        Option<extern "C" fn(*mut c_void, *const c_char, *const c_char, *const u8, usize)>,
}

/// A callback given a reaction: context, sender, group (or null), sent at,
/// emoji, the reacted message's author and sent at, disappearing timer.
/// Calls an edit callback with the edited message.
fn call_edit(callback: EditCallback, context: *mut c_void, message: &Incoming) {
    let sender = c_string(&message.sender);
    let group = message.group.as_deref().map(c_string);
    let text = c_string(&message.text);
    with_quote(message.quote.as_ref(), |quote| {
        callback(
            context,
            sender.as_ptr(),
            group
                .as_ref()
                .map_or(std::ptr::null(), |group| group.as_ptr()),
            message.sent_at,
            text.as_ptr(),
            message.expire_timer,
            quote,
        )
    });
}

pub type ReactionCallback = extern "C" fn(
    *mut c_void,
    *const c_char,
    *const c_char,
    u64,
    *const c_char,
    *const c_char,
    u64,
    u32,
);

/// Hands the reaction to the callback, its strings alive for the call.
fn react_with(callback: ReactionCallback, context: *mut c_void, reaction: &Reaction) {
    let sender = c_string(&reaction.sender);
    let group = reaction.group.as_deref().map(c_string);
    let emoji = c_string(&reaction.emoji);
    let target_author = c_string(&reaction.target_author);
    callback(
        context,
        sender.as_ptr(),
        group
            .as_ref()
            .map_or(std::ptr::null(), |group| group.as_ptr()),
        reaction.sent_at,
        emoji.as_ptr(),
        target_author.as_ptr(),
        reaction.target_sent_at,
        reaction.expire_timer,
    );
}

/// A callback given a message: context, sender, group (or null), sent at,
/// text, disappearing timer, the saved files, and its quote (or null).
pub type MessageCallback = extern "C" fn(
    *mut c_void,
    *const c_char,
    *const c_char,
    u64,
    *const c_char,
    u32,
    *const SignalSavedFile,
    usize,
    *const SignalQuote,
);

/// A callback given an edit: context, sender, group (or null), the edited
/// message's sent at, its new text, disappearing timer, and its quote (or
/// null).
pub type EditCallback = extern "C" fn(
    *mut c_void,
    *const c_char,
    *const c_char,
    u64,
    *const c_char,
    u32,
    *const SignalQuote,
);

/// Hands the message to the callback, its strings alive for the call.
fn call_with(callback: MessageCallback, context: *mut c_void, message: &Incoming) {
    let sender = c_string(&message.sender);
    let group = message.group.as_deref().map(c_string);
    let text = c_string(&message.text);
    let strings: Vec<(CString, CString)> = message
        .files
        .iter()
        .map(|file| (c_string(&file.path), c_string(&file.content_type)))
        .collect();
    let files: Vec<SignalSavedFile> = strings
        .iter()
        .map(|(path, content_type)| SignalSavedFile {
            path: path.as_ptr(),
            content_type: content_type.as_ptr(),
        })
        .collect();
    with_quote(message.quote.as_ref(), |quote| {
        callback(
            context,
            sender.as_ptr(),
            group
                .as_ref()
                .map_or(std::ptr::null(), |group| group.as_ptr()),
            message.sent_at,
            text.as_ptr(),
            message.expire_timer,
            files.as_ptr(),
            files.len(),
            quote,
        )
    });
}

/// SignalFile in signal_backend.h.
#[repr(C)]
pub struct SignalFile {
    pub data: *const u8,
    pub size: usize,
    pub content_type: *const c_char,
    pub file_name: *const c_char,
}

/// SignalQuote in signal_backend.h: what a reply quotes; a null author is
/// us.
#[repr(C)]
pub struct SignalQuote {
    pub author: *const c_char,
    pub sent_at: u64,
    pub text: *const c_char,
}

/// Calls `call` with the message's quote as C sees it, or null for none, its
/// strings alive for the call.
fn with_quote<R>(quote: Option<&IncomingQuote>, call: impl FnOnce(*const SignalQuote) -> R) -> R {
    let Some(quote) = quote else {
        return call(std::ptr::null());
    };
    let author = quote.author.as_deref().map(c_string);
    let text = c_string(&quote.text);
    let quote = SignalQuote {
        author: author
            .as_ref()
            .map_or(std::ptr::null(), |author| author.as_ptr()),
        sent_at: quote.sent_at,
        text: text.as_ptr(),
    };
    call(&quote)
}

/// SignalSavedFile in signal_backend.h.
#[repr(C)]
pub struct SignalSavedFile {
    pub path: *const c_char,
    pub content_type: *const c_char,
}

/// SignalGroup in signal_backend.h.
#[repr(C)]
pub struct SignalGroup {
    pub id: *const c_char,
    pub title: *const c_char,
    pub membership: i32,
    pub members: *const *const c_char,
    pub member_count: usize,
    pub description: *const c_char,
    pub roles: *const SignalGroupMember,
    pub role_count: usize,
}

/// SignalGroupMember in signal_backend.h.
#[repr(C)]
pub struct SignalGroupMember {
    pub id: *const c_char,
    pub role: i32,
    pub title: *const c_char,
}

/// SignalDevice in signal_backend.h.
#[repr(C)]
pub struct SignalDevice {
    pub id: u32,
    pub name: *const c_char,
    pub created: u64,
    pub last_seen: u64,
}

// signal_backend.h lets the callbacks run on any thread.
unsafe impl Send for SignalBackendCallbacks {}

/// C strings end at NUL, so a NUL inside Signal text shows as U+FFFD.
fn c_string(text: &str) -> CString {
    CString::new(text.replace('\0', "\u{FFFD}")).expect("no NUL left")
}

impl Events for SignalBackendCallbacks {
    fn connected(&self) {
        if let Some(connected) = self.connected {
            connected(self.context);
        }
    }

    fn failed(&self, failure: Failure) {
        if let Some(failed) = self.failed {
            failed(self.context, failure as i32);
        }
    }

    fn message_received(&self, message: &Incoming) {
        if let Some(callback) = self.message_received {
            call_with(callback, self.context, message);
        }
    }

    fn read_elsewhere(&self, author: &str, sent_at: u64) {
        if let Some(read_elsewhere) = self.read_elsewhere {
            let author = c_string(author);
            read_elsewhere(self.context, author.as_ptr(), sent_at);
        }
    }

    fn sent_elsewhere(&self, message: &Incoming) {
        if let Some(callback) = self.sent_elsewhere {
            call_with(callback, self.context, message);
        }
    }

    fn send_failed(&self, recipient: &str, sent_at: u64, failure: SendFailure) {
        if let Some(send_failed) = self.send_failed {
            let recipient = c_string(recipient);
            send_failed(self.context, recipient.as_ptr(), sent_at, failure as i32);
        }
    }

    fn receipt(&self, peer: &str, sent_at: u64, kind: Kind) {
        if let Some(receipt) = self.receipt {
            let peer = c_string(peer);
            receipt(self.context, peer.as_ptr(), sent_at, kind as i32);
        }
    }

    fn group_picture(&self, group: &str, token: &str, picture: &[u8]) {
        if let Some(group_picture) = self.group_picture {
            let group = c_string(group);
            let token = c_string(token);
            group_picture(
                self.context,
                group.as_ptr(),
                token.as_ptr(),
                picture.as_ptr(),
                picture.len(),
            );
        }
    }

    fn avatar(&self, peer: &str, token: &str, picture: &[u8]) {
        if let Some(avatar) = self.avatar {
            let peer = c_string(peer);
            let token = c_string(token);
            avatar(
                self.context,
                peer.as_ptr(),
                token.as_ptr(),
                picture.as_ptr(),
                picture.len(),
            );
        }
    }

    fn named(&self, peer: &str, name: &Name) {
        if let Some(named) = self.named {
            let peer = c_string(peer);
            let given = c_string(&name.given);
            let family = name.family.as_deref().map(c_string);
            named(
                self.context,
                peer.as_ptr(),
                given.as_ptr(),
                family
                    .as_ref()
                    .map_or(std::ptr::null(), |family| family.as_ptr()),
            );
        }
    }

    fn listed(&self, peers: &[String]) {
        if let Some(listed) = self.listed {
            let peers: Vec<CString> = peers.iter().map(|peer| c_string(peer)).collect();
            let pointers: Vec<*const c_char> = peers.iter().map(|peer| peer.as_ptr()).collect();
            listed(self.context, pointers.as_ptr(), pointers.len());
        }
    }

    fn titled(&self, group: &str, title: &str) {
        if let Some(titled) = self.titled {
            let group = c_string(group);
            let title = c_string(title);
            titled(self.context, group.as_ptr(), title.as_ptr());
        }
    }

    fn groups(&self, groups: &[GroupInfo]) {
        if let Some(callback) = self.groups {
            let strings: Vec<(CString, CString, CString, Vec<CString>)> = groups
                .iter()
                .map(|group| {
                    let members = group.members.iter().map(|m| c_string(m)).collect();
                    (
                        c_string(&group.id),
                        c_string(&group.title),
                        c_string(&group.description),
                        members,
                    )
                })
                .collect();
            let members: Vec<Vec<*const c_char>> = strings
                .iter()
                .map(|(_, _, _, members)| members.iter().map(|m| m.as_ptr()).collect())
                .collect();
            let role_strings: Vec<Vec<(CString, CString)>> = groups
                .iter()
                .map(|group| {
                    (group.roles.iter())
                        .map(|role| (c_string(&role.member), c_string(&role.title)))
                        .collect()
                })
                .collect();
            let roles: Vec<Vec<SignalGroupMember>> = groups
                .iter()
                .zip(&role_strings)
                .map(|(group, strings)| {
                    (group.roles.iter().zip(strings))
                        .map(|(role, (id, title))| SignalGroupMember {
                            id: id.as_ptr(),
                            role: i32::from(role.admin),
                            title: title.as_ptr(),
                        })
                        .collect()
                })
                .collect();
            let entries: Vec<SignalGroup> = groups
                .iter()
                .zip(&strings)
                .zip(&members)
                .zip(&roles)
                .map(
                    |(((group, (id, title, description, _)), members), roles)| SignalGroup {
                        id: id.as_ptr(),
                        title: title.as_ptr(),
                        membership: group.membership as i32,
                        members: members.as_ptr(),
                        member_count: members.len(),
                        description: description.as_ptr(),
                        roles: roles.as_ptr(),
                        role_count: roles.len(),
                    },
                )
                .collect();
            callback(self.context, entries.as_ptr(), entries.len());
        }
    }

    fn timer_changed(&self, change: &TimerChange) {
        if let Some(timer_changed) = self.timer_changed {
            let sender = c_string(&change.sender);
            let group = change.group.as_deref().map(c_string);
            timer_changed(
                self.context,
                sender.as_ptr(),
                group
                    .as_ref()
                    .map_or(std::ptr::null(), |group| group.as_ptr()),
                change.sent_at,
                change.timer,
            );
        }
    }

    fn edited(&self, message: &Incoming) {
        if let Some(message_edited) = self.message_edited {
            call_edit(message_edited, self.context, message);
        }
    }

    fn edited_elsewhere(&self, message: &Incoming) {
        if let Some(edited_elsewhere) = self.edited_elsewhere {
            call_edit(edited_elsewhere, self.context, message);
        }
    }

    fn linked(&self, chats: &[(String, String)]) {
        if let Some(linked) = self.linked {
            let ids: Vec<CString> = chats.iter().map(|(id, _)| c_string(id)).collect();
            let kept: Vec<CString> = chats.iter().map(|(_, chat)| c_string(chat)).collect();
            let ids: Vec<*const c_char> = ids.iter().map(|id| id.as_ptr()).collect();
            let kept: Vec<*const c_char> = kept.iter().map(|chat| chat.as_ptr()).collect();
            linked(self.context, ids.as_ptr(), kept.as_ptr(), chats.len());
        }
    }

    fn discovered(&self, found: &[(String, String)]) {
        if let Some(discovered) = self.discovered {
            let numbers: Vec<CString> = found.iter().map(|(number, _)| c_string(number)).collect();
            let accounts: Vec<CString> = found.iter().map(|(_, aci)| c_string(aci)).collect();
            let numbers: Vec<*const c_char> = numbers.iter().map(|n| n.as_ptr()).collect();
            let accounts: Vec<*const c_char> = accounts.iter().map(|a| a.as_ptr()).collect();
            discovered(
                self.context,
                numbers.as_ptr(),
                accounts.as_ptr(),
                found.len(),
            );
        }
    }

    fn reacted(&self, reaction: &Reaction) {
        if let Some(callback) = self.reacted {
            react_with(callback, self.context, reaction);
        }
    }

    fn typing(&self, typing: &Typing) {
        if let Some(callback) = self.typing {
            let sender = c_string(&typing.sender);
            let group = typing.group.as_deref().map(c_string);
            callback(
                self.context,
                sender.as_ptr(),
                group
                    .as_ref()
                    .map_or(std::ptr::null(), |group| group.as_ptr()),
                typing.started,
            );
        }
    }

    fn reacted_elsewhere(&self, reaction: &Reaction) {
        if let Some(callback) = self.reacted_elsewhere {
            react_with(callback, self.context, reaction);
        }
    }

    fn deleted(&self, sender: &str, sent_at: u64) {
        if let Some(message_deleted) = self.message_deleted {
            let sender = c_string(sender);
            message_deleted(self.context, sender.as_ptr(), sent_at);
        }
    }

    fn expiring(&self, chat: &str, sent_at: u64, timer: u32) {
        if let Some(expiring) = self.expiring {
            let chat = c_string(chat);
            expiring(self.context, chat.as_ptr(), sent_at, timer);
        }
    }

    fn devices(&self, devices: &[Device]) {
        if let Some(callback) = self.devices {
            let names: Vec<CString> = devices
                .iter()
                .map(|device| c_string(&device.name))
                .collect();
            let entries: Vec<SignalDevice> = devices
                .iter()
                .zip(&names)
                .map(|(device, name)| SignalDevice {
                    id: device.id,
                    name: name.as_ptr(),
                    created: device.created,
                    last_seen: device.last_seen,
                })
                .collect();
            callback(self.context, entries.as_ptr(), entries.len());
        }
    }

    fn device_linked(&self, linked: bool) {
        if let Some(device_linked) = self.device_linked {
            device_linked(self.context, linked);
        }
    }

    fn note(&self, line: &str) {
        if let Some(note) = self.note {
            let line = c_string(line);
            note(self.context, line.as_ptr());
        }
    }
}

/// SignalBackend in signal_backend.h: the session on a thread of its own.
pub struct SignalBackend {
    commands: mpsc::UnboundedSender<Command>,
    thread: JoinHandle<()>,
    /// The registered number, which a display name must not repeat.
    account: String,
}

impl SignalBackend {
    /// Starts a session for the account `opener` opens; free it with
    /// signal_backend_free().
    pub fn spawn(
        opener: impl Opener + Send + 'static,
        callbacks: SignalBackendCallbacks,
        account: String,
        media: Option<crate::attachment::Media>,
        links: Option<std::path::PathBuf>,
    ) -> *mut SignalBackend {
        let (commands, receiver) = mpsc::unbounded_channel();
        let thread = std::thread::spawn(move || {
            let Ok(runtime) = tokio::runtime::Builder::new_current_thread()
                .enable_all()
                .build()
            else {
                return;
            };
            let local = tokio::task::LocalSet::new();
            // Dropping the LocalSet cancels any send still in flight.
            local.block_on(
                &runtime,
                session::run(opener, callbacks, receiver, media, links),
            );
        });
        Box::into_raw(Box::new(SignalBackend {
            commands,
            thread,
            account,
        }))
    }

    fn command(&self, command: Command) {
        // The session outlives every command: it ends only in signal_backend_free().
        let _ = self.commands.send(command);
    }
}

fn rust_string(text: *const c_char) -> String {
    unsafe { CStr::from_ptr(text) }
        .to_string_lossy()
        .into_owned()
}

/// # Safety
/// `account` is a NUL-terminated string. With `save_to_gallery`, received
/// attachments are saved where the phone's own apps look; without, they are
/// kept in a private folder only to go with their message.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn signal_backend_new(
    account: *const c_char,
    callbacks: SignalBackendCallbacks,
    save_to_gallery: bool,
) -> *mut SignalBackend {
    let account = rust_string(account);
    // Without a home there is no store, and the session reports NotRegistered.
    let store = store_path(
        std::env::var_os("XDG_DATA_HOME"),
        std::env::var_os("HOME"),
        &account,
    )
    .unwrap_or_default();
    let media = media_for(
        save_to_gallery,
        std::env::var_os("XDG_CACHE_HOME"),
        std::env::var_os("HOME"),
    );
    // Linked chats are kept beside the store, in the account's folder.
    let links = store.parent().map(|folder| folder.join("links"));
    // Built for the end-to-end tests: the script beside the store stands in
    // for Signal.
    #[cfg(feature = "scripted")]
    let opener = crate::scripted::ScriptedOpener {
        path: store
            .parent()
            .map(|folder| folder.join("script"))
            .unwrap_or_default(),
    };
    #[cfg(not(feature = "scripted"))]
    let opener = crate::presage_signal::PresageOpener::new(store);
    SignalBackend::spawn(opener, callbacks, account, media, links)
}

/// Where received attachments go: the gallery's folders under the home
/// folder, or the private media folder in the cache; none without a home.
pub fn media_for(
    save_to_gallery: bool,
    xdg_cache_home: Option<std::ffi::OsString>,
    home: Option<std::ffi::OsString>,
) -> Option<crate::attachment::Media> {
    use crate::attachment::Media;
    let home = std::path::PathBuf::from(home?);
    if save_to_gallery {
        return Some(Media::Gallery(home));
    }
    let cache = xdg_cache_home
        .map(std::path::PathBuf::from)
        .unwrap_or_else(|| home.join(".cache"));
    Some(Media::Private(cache.join("telepathy-signal/media")))
}

/// # Safety
/// `backend` comes from signal_backend_new() and is not freed.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn signal_backend_start(backend: *mut SignalBackend) {
    unsafe { &*backend }.command(Command::Start);
}

/// # Safety
/// `backend` comes from signal_backend_new() and is not freed.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn signal_backend_stop(backend: *mut SignalBackend) {
    unsafe { &*backend }.command(Command::Stop);
}

/// The message a reply quotes, from the C arguments: none without an author.
fn quote_of(author: *const c_char, sent_at: u64, text: *const c_char) -> Option<OutgoingQuote> {
    (!author.is_null()).then(|| OutgoingQuote {
        author: rust_string(author),
        sent_at,
        text: rust_string(text),
    })
}

/// A text message, replying to the message `quote_author` (our number for
/// ours; null for no reply) sent at `quote_sent_at`, whose text is
/// `quote_text`.
///
/// # Safety
/// `backend` comes from signal_backend_new() and is not freed; `recipient`
/// and `text` are NUL-terminated strings, as are `quote_author` and
/// `quote_text` unless `quote_author` is null.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn signal_backend_send(
    backend: *mut SignalBackend,
    recipient: *const c_char,
    sent_at: u64,
    text: *const c_char,
    quote_author: *const c_char,
    quote_sent_at: u64,
    quote_text: *const c_char,
) {
    unsafe { &*backend }.command(Command::Send {
        recipient: rust_string(recipient),
        sent_at,
        text: rust_string(text),
        quote: quote_of(quote_author, quote_sent_at, quote_text),
    });
}

/// A text message to a group, replying as for signal_backend_send().
///
/// # Safety
/// `backend` comes from signal_backend_new() and is not freed; `group` and
/// `text` are NUL-terminated strings, as are `quote_author` and
/// `quote_text` unless `quote_author` is null.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn signal_backend_send_to_group(
    backend: *mut SignalBackend,
    group: *const c_char,
    sent_at: u64,
    text: *const c_char,
    quote_author: *const c_char,
    quote_sent_at: u64,
    quote_text: *const c_char,
) {
    unsafe { &*backend }.command(Command::SendToGroup {
        group: rust_string(group),
        sent_at,
        text: rust_string(text),
        quote: quote_of(quote_author, quote_sent_at, quote_text),
    });
}

/// Our edit, sent at `sent_at`, of our message sent at `target_sent_at` in
/// the chat with this peer's ACI or group's public identifier. An edit of
/// our reply quotes again, as signal_backend_send() does.
///
/// # Safety
/// `backend` comes from signal_backend_new() and is not freed; `chat`,
/// `text` and `quote_text` are NUL-terminated strings, and `quote_author`
/// one too or null for no quote.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn signal_backend_send_edit(
    backend: *mut SignalBackend,
    chat: *const c_char,
    sent_at: u64,
    target_sent_at: u64,
    text: *const c_char,
    quote_author: *const c_char,
    quote_sent_at: u64,
    quote_text: *const c_char,
) {
    unsafe { &*backend }.command(Command::SendEdit {
        chat: rust_string(chat),
        sent_at,
        target_sent_at,
        text: rust_string(text),
        quote: quote_of(quote_author, quote_sent_at, quote_text),
    });
}

/// Our delete for everyone, sent at `sent_at`, of our message sent at
/// `target_sent_at` in the chat with this peer's ACI or group's public
/// identifier.
///
/// # Safety
/// `backend` comes from signal_backend_new() and is not freed; `chat` is a
/// NUL-terminated string.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn signal_backend_send_delete(
    backend: *mut SignalBackend,
    chat: *const c_char,
    sent_at: u64,
    target_sent_at: u64,
) {
    unsafe { &*backend }.command(Command::SendDelete {
        chat: rust_string(chat),
        sent_at,
        target_sent_at,
    });
}

/// Our reaction to the message `target_author` sent at `target_sent_at`, in
/// the chat with this peer's ACI or group's public identifier; `remove`
/// takes the emoji away. `target_author` is our number for our own message.
///
/// # Safety
/// `backend` comes from signal_backend_new() and is not freed; `chat`,
/// `emoji` and `target_author` are NUL-terminated strings.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn signal_backend_send_reaction(
    backend: *mut SignalBackend,
    chat: *const c_char,
    sent_at: u64,
    emoji: *const c_char,
    remove: bool,
    target_author: *const c_char,
    target_sent_at: u64,
) {
    unsafe { &*backend }.command(Command::SendReaction {
        chat: rust_string(chat),
        sent_at,
        reaction: OwnReaction {
            emoji: rust_string(emoji),
            remove,
            target_author: rust_string(target_author),
            target_sent_at,
        },
    });
}

/// # Safety
/// `backend` comes from signal_backend_new() and is not freed; `sender` is a
/// NUL-terminated string.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn signal_backend_acknowledge(
    backend: *mut SignalBackend,
    sender: *const c_char,
    sent_at: u64,
) {
    unsafe { &*backend }.command(Command::Acknowledge {
        sender: rust_string(sender),
        sent_at,
    });
}

/// Tells `sender` that the user read its message sent at `sent_at`.
///
/// # Safety
/// `backend` comes from signal_backend_new() and is not freed; `sender` is a
/// NUL-terminated string.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn signal_backend_mark_read(
    backend: *mut SignalBackend,
    sender: *const c_char,
    sent_at: u64,
) {
    unsafe { &*backend }.command(Command::MarkRead {
        sender: rust_string(sender),
        sent_at,
    });
}

/// The user started or stopped typing in the chat: a peer's ACI or a
/// group's public identifier.
///
/// # Safety
/// `backend` comes from signal_backend_new() and is not freed; `chat` is a
/// NUL-terminated string.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn signal_backend_send_typing(
    backend: *mut SignalBackend,
    chat: *const c_char,
    started: bool,
) {
    unsafe { &*backend }.command(Command::Typing {
        chat: rust_string(chat),
        started,
    });
}

/// Sets our profile name from the account's display name; a display name
/// that is the account's number is ignored.
///
/// # Safety
/// `backend` comes from signal_backend_new() and is not freed; `display_name`
/// is a NUL-terminated string.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn signal_backend_set_profile_name(
    backend: *mut SignalBackend,
    display_name: *const c_char,
) {
    let backend = unsafe { &*backend };
    backend.command(Command::SetProfileName {
        display_name: rust_string(display_name),
        account: backend.account.clone(),
    });
}

/// Sends the files, with an optional caption, in one message to the chat (a
/// peer's ACI or a group's public identifier). The contents are copied before
/// this returns.
///
/// # Safety
/// `backend` comes from signal_backend_new() and is not freed; `chat` is a
/// NUL-terminated string, `caption` one or NULL; `files` points to `count`
/// files whose `data` holds `size` bytes, `content_type` is a NUL-terminated
/// string and `file_name` one or NULL.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn signal_backend_send_files(
    backend: *mut SignalBackend,
    chat: *const c_char,
    sent_at: u64,
    caption: *const c_char,
    files: *const SignalFile,
    count: usize,
) {
    let files = if count == 0 {
        &[][..]
    } else {
        unsafe { std::slice::from_raw_parts(files, count) }
    };
    let files = files
        .iter()
        .map(|file| OutgoingFile {
            contents: if file.size == 0 {
                Vec::new()
            } else {
                unsafe { std::slice::from_raw_parts(file.data, file.size) }.to_vec()
            },
            content_type: rust_string(file.content_type),
            file_name: (!file.file_name.is_null()).then(|| rust_string(file.file_name)),
        })
        .collect();
    unsafe { &*backend }.command(Command::SendFiles {
        chat: rust_string(chat),
        sent_at,
        files,
        caption: (!caption.is_null()).then(|| rust_string(caption)),
    });
}

/// Deletes the expired message sent at `sent_at` in the chat (a peer's ACI or
/// a group's public identifier) from Presage's store; offline it is ignored.
///
/// # Safety
/// `backend` comes from signal_backend_new() and is not freed; `chat` is a
/// NUL-terminated string.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn signal_backend_forget(
    backend: *mut SignalBackend,
    chat: *const c_char,
    sent_at: u64,
) {
    unsafe { &*backend }.command(Command::Forget {
        chat: rust_string(chat),
        sent_at,
    });
}

/// Reports the stored groups through the groups callback, once connected.
///
/// # Safety
/// `backend` comes from signal_backend_new() and is not freed.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn signal_backend_list_groups(backend: *mut SignalBackend) {
    unsafe { &*backend }.command(Command::ListGroups);
}

/// # Safety
/// `backend` comes from signal_backend_new() and is not freed; `numbers` and
/// `found_before` each point to `count` NUL-terminated strings.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn signal_backend_discover(
    backend: *mut SignalBackend,
    numbers: *const *const c_char,
    found_before: *const *const c_char,
    count: usize,
) {
    let numbers = unsafe { strings(numbers, count) };
    // An empty string: the number was not found before.
    let found_before = numbers
        .iter()
        .cloned()
        .zip(unsafe { strings(found_before, count) })
        .filter(|(_, account)| !account.is_empty())
        .collect();
    unsafe { &*backend }.command(Command::Discover {
        numbers,
        found_before,
    });
}

/// The `count` strings at `strings`; none if it is null.
///
/// # Safety
/// `strings` is null or holds `count` NUL-terminated strings.
unsafe fn strings(strings: *const *const c_char, count: usize) -> Vec<String> {
    if count == 0 || strings.is_null() {
        return Vec::new();
    }
    unsafe { std::slice::from_raw_parts(strings, count) }
        .iter()
        .map(|string| rust_string(*string))
        .collect()
}

/// # Safety
/// `backend` comes from signal_backend_new() and is not freed; `numbers` and
/// `accounts` hold `count` NUL-terminated strings each.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn signal_backend_found(
    backend: *mut SignalBackend,
    numbers: *const *const c_char,
    accounts: *const *const c_char,
    count: usize,
) {
    let found = unsafe {
        strings(numbers, count)
            .into_iter()
            .zip(strings(accounts, count))
    }
    .collect();
    unsafe { &*backend }.command(Command::Found { found });
}

/// # Safety
/// `backend` comes from signal_backend_new() and is not freed; `group` is a
/// NUL-terminated string.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn signal_backend_accept_invitation(
    backend: *mut SignalBackend,
    group: *const c_char,
) {
    unsafe { &*backend }.command(Command::AcceptInvitation {
        group: rust_string(group),
    });
}

/// # Safety
/// `backend` comes from signal_backend_new() and is not freed; `group` is a
/// NUL-terminated string.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn signal_backend_decline_invitation(
    backend: *mut SignalBackend,
    group: *const c_char,
) {
    unsafe { &*backend }.command(Command::DeclineInvitation {
        group: rust_string(group),
    });
}

/// Reports the devices through the devices callback, once connected.
///
/// # Safety
/// `backend` comes from signal_backend_new() and is not freed.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn signal_backend_list_devices(backend: *mut SignalBackend) {
    unsafe { &*backend }.command(Command::ListDevices);
}

/// # Safety
/// `backend` comes from signal_backend_new() and is not freed; `url` is a
/// NUL-terminated string.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn signal_backend_link_device(
    backend: *mut SignalBackend,
    url: *const c_char,
) {
    unsafe { &*backend }.command(Command::LinkDevice {
        url: rust_string(url),
    });
}

/// # Safety
/// `backend` comes from signal_backend_new() and is not freed.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn signal_backend_unlink_device(backend: *mut SignalBackend, id: u32) {
    unsafe { &*backend }.command(Command::UnlinkDevice { id });
}

/// Ends the session; no callback runs after this returns.
///
/// # Safety
/// `backend` comes from signal_backend_new() and is not freed.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn signal_backend_free(backend: *mut SignalBackend) {
    let SignalBackend {
        commands, thread, ..
    } = *unsafe { Box::from_raw(backend) };
    drop(commands);
    let _ = thread.join();
}
