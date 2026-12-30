use std::ffi::{CStr, c_char, c_void};
use std::sync::Mutex;

use signal_backend::contact::Name;
use signal_backend::device::Device;
use signal_backend::ffi::{
    SignalBackend, SignalBackendCallbacks, SignalDevice, SignalFile, SignalGroup, SignalQuote,
    SignalSavedFile, signal_backend_accept_invitation, signal_backend_acknowledge,
    signal_backend_decline_invitation, signal_backend_discover, signal_backend_forget,
    signal_backend_found, signal_backend_free, signal_backend_list_groups,
    signal_backend_mark_read, signal_backend_send, signal_backend_send_delete,
    signal_backend_send_edit, signal_backend_send_files, signal_backend_send_reaction,
    signal_backend_send_to_group, signal_backend_set_profile_name, signal_backend_start,
};
use signal_backend::group::{GroupInfo, MemberRole, Membership};
use signal_backend::incoming::{Incoming, SavedFile};
use signal_backend::outgoing::SendFailure;
use signal_backend::presage_signal::PresageOpener;
use signal_backend::quote::IncomingQuote;
use signal_backend::reaction::Reaction;
use signal_backend::receipt::Kind;
use signal_backend::session::{Events, Failure};
use signal_backend::timer::TimerChange;
use signal_backend::typing::Typing;

#[derive(Debug, Clone, PartialEq, Eq)]
enum Seen {
    Connected,
    Failed(i32),
    /// Sender, group, sent at, text, timer, and the files: path and type.
    Message(
        String,
        Option<String>,
        u64,
        String,
        u32,
        Vec<(String, String)>,
    ),
    SendFailed(String, u64, i32),
    /// What a message or an edit handed over quotes: by whom (None for us),
    /// sent at, and its text.
    Quoted(Option<String>, u64, String),
    Receipt(String, u64, i32),
    Named(String, String, Option<String>),
    Avatar(String, String, Vec<u8>),
    GroupPicture(String, String, Vec<u8>),
    Listed(Vec<String>),
    Titled(String, String),
    /// Id, title, membership and the members.
    Groups(Vec<(String, String, String, i32, Vec<String>)>),
    /// A group's members' roles: their IDs, roles and titles.
    Roles(String, Vec<(String, i32, String)>),
    Expiring(String, u64, u32),
    TimerChanged(String, Option<String>, u64, u32),
    Edited(String, Option<String>, u64, String, u32),
    EditedElsewhere(String, Option<String>, u64, String, u32),
    Deleted(String, u64),
    Reacted(String, Option<String>, u64, String, String, u64, u32),
    Discovered(Vec<(String, String)>),
    Linked(Vec<(String, String)>),
    /// Id, name, created, last seen.
    Devices(Vec<(u32, String, u64, u64)>),
    DeviceLinked(bool),
    /// Chat, group, sent at, text, timer.
    SentElsewhere(String, Option<String>, u64, String, u32),
    ReadElsewhere(String, u64),
    /// Sender, group, emoji, target author, target sent at.
    ReactedElsewhere(String, Option<String>, String, String, u64),
    Typing(String, Option<String>, bool),
}

type Log = Mutex<Vec<Seen>>;

fn log(context: *mut c_void) -> &'static Log {
    unsafe { &*(context as *const Log) }
}

fn string(text: *const c_char) -> String {
    unsafe { CStr::from_ptr(text) }.to_str().unwrap().into()
}

extern "C" fn connected(context: *mut c_void) {
    log(context).lock().unwrap().push(Seen::Connected);
}

extern "C" fn failed(context: *mut c_void, failure: i32) {
    log(context).lock().unwrap().push(Seen::Failed(failure));
}

/// Logs the quote a callback was given, if any.
fn log_quote(context: *mut c_void, quote: *const SignalQuote) {
    if quote.is_null() {
        return;
    }
    let quote = unsafe { &*quote };
    log(context).lock().unwrap().push(Seen::Quoted(
        (!quote.author.is_null()).then(|| string(quote.author)),
        quote.sent_at,
        string(quote.text),
    ));
}

extern "C" fn message_received(
    context: *mut c_void,
    sender: *const c_char,
    group: *const c_char,
    sent_at: u64,
    text: *const c_char,
    expire_timer: u32,
    files: *const SignalSavedFile,
    count: usize,
    quote: *const SignalQuote,
) {
    let files = if count == 0 {
        &[][..]
    } else {
        unsafe { std::slice::from_raw_parts(files, count) }
    };
    log(context).lock().unwrap().push(Seen::Message(
        string(sender),
        (!group.is_null()).then(|| string(group)),
        sent_at,
        string(text),
        expire_timer,
        files
            .iter()
            .map(|file| (string(file.path), string(file.content_type)))
            .collect(),
    ));
    log_quote(context, quote);
}

extern "C" fn send_failed(
    context: *mut c_void,
    recipient: *const c_char,
    sent_at: u64,
    failure: i32,
) {
    log(context)
        .lock()
        .unwrap()
        .push(Seen::SendFailed(string(recipient), sent_at, failure));
}

extern "C" fn receipt(context: *mut c_void, peer: *const c_char, sent_at: u64, kind: i32) {
    log(context)
        .lock()
        .unwrap()
        .push(Seen::Receipt(string(peer), sent_at, kind));
}

extern "C" fn named(
    context: *mut c_void,
    peer: *const c_char,
    given: *const c_char,
    family: *const c_char,
) {
    let family = (!family.is_null()).then(|| string(family));
    log(context)
        .lock()
        .unwrap()
        .push(Seen::Named(string(peer), string(given), family));
}

extern "C" fn avatar(
    context: *mut c_void,
    peer: *const c_char,
    token: *const c_char,
    data: *const u8,
    size: usize,
) {
    let picture = unsafe { std::slice::from_raw_parts(data, size) }.to_vec();
    log(context)
        .lock()
        .unwrap()
        .push(Seen::Avatar(string(peer), string(token), picture));
}

extern "C" fn group_picture(
    context: *mut c_void,
    group: *const c_char,
    token: *const c_char,
    data: *const u8,
    size: usize,
) {
    let picture = if size == 0 {
        Vec::new()
    } else {
        unsafe { std::slice::from_raw_parts(data, size) }.to_vec()
    };
    log(context)
        .lock()
        .unwrap()
        .push(Seen::GroupPicture(string(group), string(token), picture));
}

extern "C" fn listed(context: *mut c_void, peers: *const *const c_char, count: usize) {
    let peers = unsafe { std::slice::from_raw_parts(peers, count) };
    log(context).lock().unwrap().push(Seen::Listed(
        peers.iter().map(|peer| string(*peer)).collect(),
    ));
}

extern "C" fn titled(context: *mut c_void, group: *const c_char, title: *const c_char) {
    log(context)
        .lock()
        .unwrap()
        .push(Seen::Titled(string(group), string(title)));
}

extern "C" fn groups(context: *mut c_void, groups: *const SignalGroup, count: usize) {
    let groups = unsafe { std::slice::from_raw_parts(groups, count) };
    for group in groups.iter().filter(|group| group.role_count > 0) {
        let roles = unsafe { std::slice::from_raw_parts(group.roles, group.role_count) };
        log(context).lock().unwrap().push(Seen::Roles(
            string(group.id),
            (roles.iter())
                .map(|role| (string(role.id), role.role, string(role.title)))
                .collect(),
        ));
    }
    log(context).lock().unwrap().push(Seen::Groups(
        groups
            .iter()
            .map(|group| {
                let members =
                    unsafe { std::slice::from_raw_parts(group.members, group.member_count) };
                (
                    string(group.id),
                    string(group.title),
                    string(group.description),
                    group.membership,
                    members.iter().map(|member| string(*member)).collect(),
                )
            })
            .collect(),
    ));
}

extern "C" fn expiring(context: *mut c_void, chat: *const c_char, sent_at: u64, timer: u32) {
    log(context)
        .lock()
        .unwrap()
        .push(Seen::Expiring(string(chat), sent_at, timer));
}

extern "C" fn timer_changed(
    context: *mut c_void,
    sender: *const c_char,
    group: *const c_char,
    sent_at: u64,
    timer: u32,
) {
    log(context).lock().unwrap().push(Seen::TimerChanged(
        string(sender),
        (!group.is_null()).then(|| string(group)),
        sent_at,
        timer,
    ));
}

extern "C" fn message_edited(
    context: *mut c_void,
    sender: *const c_char,
    group: *const c_char,
    sent_at: u64,
    text: *const c_char,
    expire_timer: u32,
    quote: *const SignalQuote,
) {
    log(context).lock().unwrap().push(Seen::Edited(
        string(sender),
        (!group.is_null()).then(|| string(group)),
        sent_at,
        string(text),
        expire_timer,
    ));
    log_quote(context, quote);
}

extern "C" fn edited_elsewhere(
    context: *mut c_void,
    sender: *const c_char,
    group: *const c_char,
    sent_at: u64,
    text: *const c_char,
    expire_timer: u32,
    _quote: *const SignalQuote,
) {
    log(context).lock().unwrap().push(Seen::EditedElsewhere(
        string(sender),
        (!group.is_null()).then(|| string(group)),
        sent_at,
        string(text),
        expire_timer,
    ));
}

extern "C" fn message_deleted(context: *mut c_void, sender: *const c_char, sent_at: u64) {
    log(context)
        .lock()
        .unwrap()
        .push(Seen::Deleted(string(sender), sent_at));
}

#[allow(clippy::too_many_arguments)]
extern "C" fn reacted(
    context: *mut c_void,
    sender: *const c_char,
    group: *const c_char,
    sent_at: u64,
    emoji: *const c_char,
    target_author: *const c_char,
    target_sent_at: u64,
    expire_timer: u32,
) {
    log(context).lock().unwrap().push(Seen::Reacted(
        string(sender),
        (!group.is_null()).then(|| string(group)),
        sent_at,
        string(emoji),
        string(target_author),
        target_sent_at,
        expire_timer,
    ));
}

extern "C" fn discovered(
    context: *mut c_void,
    numbers: *const *const c_char,
    accounts: *const *const c_char,
    count: usize,
) {
    let numbers = unsafe { std::slice::from_raw_parts(numbers, count) };
    let accounts = unsafe { std::slice::from_raw_parts(accounts, count) };
    log(context).lock().unwrap().push(Seen::Discovered(
        numbers
            .iter()
            .zip(accounts)
            .map(|(number, account)| (string(*number), string(*account)))
            .collect(),
    ));
}

extern "C" fn linked(
    context: *mut c_void,
    ids: *const *const c_char,
    chats: *const *const c_char,
    count: usize,
) {
    let ids = unsafe { std::slice::from_raw_parts(ids, count) };
    let chats = unsafe { std::slice::from_raw_parts(chats, count) };
    log(context).lock().unwrap().push(Seen::Linked(
        ids.iter()
            .zip(chats)
            .map(|(id, chat)| (string(*id), string(*chat)))
            .collect(),
    ));
}

extern "C" fn devices(context: *mut c_void, devices: *const SignalDevice, count: usize) {
    let devices = unsafe { std::slice::from_raw_parts(devices, count) };
    log(context).lock().unwrap().push(Seen::Devices(
        devices
            .iter()
            .map(|device| {
                (
                    device.id,
                    string(device.name),
                    device.created,
                    device.last_seen,
                )
            })
            .collect(),
    ));
}

extern "C" fn device_linked(context: *mut c_void, linked: bool) {
    log(context)
        .lock()
        .unwrap()
        .push(Seen::DeviceLinked(linked));
}

#[allow(clippy::too_many_arguments)]
extern "C" fn sent_elsewhere(
    context: *mut c_void,
    chat: *const c_char,
    group: *const c_char,
    sent_at: u64,
    text: *const c_char,
    timer: u32,
    _files: *const SignalSavedFile,
    _count: usize,
    quote: *const SignalQuote,
) {
    let group = (!group.is_null()).then(|| string(group));
    log(context).lock().unwrap().push(Seen::SentElsewhere(
        string(chat),
        group,
        sent_at,
        string(text),
        timer,
    ));
    log_quote(context, quote);
}

extern "C" fn read_elsewhere(context: *mut c_void, author: *const c_char, sent_at: u64) {
    log(context)
        .lock()
        .unwrap()
        .push(Seen::ReadElsewhere(string(author), sent_at));
}

#[allow(clippy::too_many_arguments)]
extern "C" fn reacted_elsewhere(
    context: *mut c_void,
    sender: *const c_char,
    group: *const c_char,
    _sent_at: u64,
    emoji: *const c_char,
    target_author: *const c_char,
    target_sent_at: u64,
    _timer: u32,
) {
    let group = (!group.is_null()).then(|| string(group));
    log(context).lock().unwrap().push(Seen::ReactedElsewhere(
        string(sender),
        group,
        string(emoji),
        string(target_author),
        target_sent_at,
    ));
}

extern "C" fn typing(
    context: *mut c_void,
    sender: *const c_char,
    group: *const c_char,
    started: bool,
) {
    let group = (!group.is_null()).then(|| string(group));
    log(context)
        .lock()
        .unwrap()
        .push(Seen::Typing(string(sender), group, started));
}

fn callbacks(log: &'static Log) -> SignalBackendCallbacks {
    SignalBackendCallbacks {
        context: log as *const Log as *mut c_void,
        connected: Some(connected),
        failed: Some(failed),
        message_received: Some(message_received),
        send_failed: Some(send_failed),
        receipt: Some(receipt),
        named: Some(named),
        listed: Some(listed),
        titled: Some(titled),
        groups: Some(groups),
        expiring: Some(expiring),
        timer_changed: Some(timer_changed),
        message_edited: Some(message_edited),
        message_deleted: Some(message_deleted),
        reacted: Some(reacted),
        avatar: Some(avatar),
        discovered: Some(discovered),
        linked: Some(linked),
        devices: Some(devices),
        device_linked: Some(device_linked),
        sent_elsewhere: Some(sent_elsewhere),
        read_elsewhere: Some(read_elsewhere),
        reacted_elsewhere: Some(reacted_elsewhere),
        typing: Some(typing),
        note: None,
        edited_elsewhere: Some(edited_elsewhere),
        group_picture: Some(group_picture),
    }
}

fn new_log() -> &'static Log {
    Box::leak(Box::new(Mutex::new(Vec::new())))
}

#[test]
fn events_reach_the_c_callbacks() {
    let log = new_log();
    let events = callbacks(log);

    events.connected();
    events.failed(Failure::Unreachable);
    events.message_received(&Incoming {
        sender: "peer".into(),
        group: None,
        sent_at: 7,
        text: "hello".into(),
        expire_timer: 0,
        files: Vec::new(),
        quote: None,
    });
    events.message_received(&Incoming {
        sender: "peer".into(),
        group: Some("group".into()),
        sent_at: 7,
        text: "hello".into(),
        expire_timer: 0,
        files: Vec::new(),
        quote: None,
    });
    events.send_failed("peer", 8, SendFailure::Permanent);
    events.receipt("peer", 9, Kind::Delivered);
    events.receipt("peer", 9, Kind::Read);
    events.named(
        "peer",
        &Name {
            given: "Ada".into(),
            family: Some("Lovelace".into()),
        },
    );
    events.named(
        "peer",
        &Name {
            given: "Ada".into(),
            family: None,
        },
    );
    events.avatar("peer", "token", b"jpeg");
    events.listed(&["peer".into(), "other".into()]);
    events.listed(&[]);
    events.titled("group", "Book club");
    events.groups(&[GroupInfo {
        id: "group".into(),
        title: "Book club".into(),
        description: "Weekly reads".into(),
        membership: Membership::InvitedByNumber,
        members: vec!["peer".into(), "other".into()],
        roles: vec![],
    }]);
    events.expiring("peer", 13, 3600);
    events.timer_changed(&TimerChange {
        sender: "peer".into(),
        group: Some("group".into()),
        sent_at: 14,
        timer: 0,
    });
    events.edited(&Incoming {
        sender: "peer".into(),
        group: None,
        sent_at: 15,
        text: "fixed".into(),
        expire_timer: 0,
        files: Vec::new(),
        quote: None,
    });
    events.edited(&Incoming {
        sender: "peer".into(),
        group: Some("group".into()),
        sent_at: 15,
        text: "fixed".into(),
        expire_timer: 60,
        files: Vec::new(),
        quote: None,
    });
    events.edited_elsewhere(&Incoming {
        sender: "peer".into(),
        group: None,
        sent_at: 15,
        text: "ours fixed".into(),
        expire_timer: 0,
        files: Vec::new(),
        quote: None,
    });
    events.deleted("peer", 16);
    events.reacted(&Reaction {
        sender: "peer".into(),
        group: Some("group".into()),
        sent_at: 17,
        emoji: "👍".into(),
        target_author: "me".into(),
        target_sent_at: 7,
        expire_timer: 60,
    });
    events.discovered(&[("+447700900123".into(), "peer".into())]);
    events.linked(&[("PNI:peer".into(), "peer".into())]);

    assert_eq!(
        *log.lock().unwrap(),
        vec![
            Seen::Connected,
            Seen::Failed(1),
            Seen::Message("peer".into(), None, 7, "hello".into(), 0, vec![]),
            Seen::Message(
                "peer".into(),
                Some("group".into()),
                7,
                "hello".into(),
                0,
                vec![]
            ),
            Seen::SendFailed("peer".into(), 8, 1),
            Seen::Receipt("peer".into(), 9, 0),
            Seen::Receipt("peer".into(), 9, 1),
            Seen::Named("peer".into(), "Ada".into(), Some("Lovelace".into())),
            Seen::Named("peer".into(), "Ada".into(), None),
            Seen::Avatar("peer".into(), "token".into(), b"jpeg".to_vec()),
            Seen::Listed(vec!["peer".into(), "other".into()]),
            Seen::Listed(vec![]),
            Seen::Titled("group".into(), "Book club".into()),
            Seen::Groups(vec![(
                "group".into(),
                "Book club".into(),
                "Weekly reads".into(),
                2,
                vec!["peer".into(), "other".into()]
            )]),
            Seen::Expiring("peer".into(), 13, 3600),
            Seen::TimerChanged("peer".into(), Some("group".into()), 14, 0),
            Seen::Edited("peer".into(), None, 15, "fixed".into(), 0),
            Seen::Edited("peer".into(), Some("group".into()), 15, "fixed".into(), 60),
            Seen::EditedElsewhere("peer".into(), None, 15, "ours fixed".into(), 0),
            Seen::Deleted("peer".into(), 16),
            Seen::Reacted(
                "peer".into(),
                Some("group".into()),
                17,
                "👍".into(),
                "me".into(),
                7,
                60
            ),
            Seen::Discovered(vec![("+447700900123".into(), "peer".into())]),
            Seen::Linked(vec![("PNI:peer".into(), "peer".into())]),
        ]
    );
}

// A reply's quote reaches the C callbacks, ours without an author, for
// messages, our messages sent elsewhere and edits alike.
#[test]
fn quotes_reach_the_c_callbacks() {
    let log = new_log();
    let events = callbacks(log);
    let reply = |quote| Incoming {
        sender: "peer".into(),
        group: None,
        sent_at: 7,
        text: "Sure".into(),
        expire_timer: 0,
        files: Vec::new(),
        quote: Some(quote),
    };

    events.message_received(&reply(IncomingQuote {
        author: Some("peer".into()),
        sent_at: 3,
        text: "Lunch?".into(),
    }));
    events.sent_elsewhere(&reply(IncomingQuote {
        author: None,
        sent_at: 4,
        text: "Coffee?".into(),
    }));
    events.edited(&reply(IncomingQuote {
        author: None,
        sent_at: 5,
        text: "Tea?".into(),
    }));

    let quoted: Vec<Seen> = log
        .lock()
        .unwrap()
        .iter()
        .filter(|seen| matches!(seen, Seen::Quoted(..)))
        .cloned()
        .collect();
    assert_eq!(
        quoted,
        vec![
            Seen::Quoted(Some("peer".into()), 3, "Lunch?".into()),
            Seen::Quoted(None, 4, "Coffee?".into()),
            Seen::Quoted(None, 5, "Tea?".into()),
        ]
    );
}

#[test]
fn nul_characters_cannot_cut_a_message_short() {
    let log = new_log();

    callbacks(log).message_received(&Incoming {
        sender: "peer".into(),
        group: None,
        sent_at: 7,
        text: "a\0b".into(),
        expire_timer: 0,
        files: Vec::new(),
        quote: None,
    });

    assert_eq!(
        *log.lock().unwrap(),
        vec![Seen::Message(
            "peer".into(),
            None,
            7,
            "a\u{FFFD}b".into(),
            0,
            vec![]
        )]
    );
}

// commhistoryd keeps each saved file with its message.
#[test]
fn saved_files_go_with_their_message() {
    let log = new_log();

    callbacks(log).message_received(&Incoming {
        sender: "peer".into(),
        group: None,
        sent_at: 7,
        text: "[image] saved in Pictures/Signal".into(),
        expire_timer: 0,
        files: vec![SavedFile {
            path: "/home/user/Pictures/Signal/view.jpg".into(),
            content_type: "image/jpeg".into(),
        }],
        quote: None,
    });

    assert_eq!(
        *log.lock().unwrap(),
        vec![Seen::Message(
            "peer".into(),
            None,
            7,
            "[image] saved in Pictures/Signal".into(),
            0,
            vec![(
                "/home/user/Pictures/Signal/view.jpg".into(),
                "image/jpeg".into()
            )]
        )]
    );
}

#[test]
fn a_backend_without_a_store_reports_not_registered_before_free_returns() {
    let log = new_log();
    let home = tempfile::tempdir().unwrap();
    let backend = SignalBackend::spawn(
        PresageOpener::new(home.path().join("store.db3")),
        callbacks(log),
        "+358401234567".into(),
        None,
        None,
    );

    unsafe {
        signal_backend_start(backend);
        signal_backend_send(
            backend,
            c"peer".as_ptr(),
            9,
            c"hi".as_ptr(),
            std::ptr::null(),
            0,
            std::ptr::null(),
        );
        signal_backend_send_to_group(
            backend,
            c"group".as_ptr(),
            11,
            c"hi all".as_ptr(),
            c"peer".as_ptr(),
            5,
            c"Lunch?".as_ptr(),
        );
        // Offline: the receipt is dropped without an event.
        signal_backend_acknowledge(backend, c"peer".as_ptr(), 10);
        signal_backend_mark_read(backend, c"peer".as_ptr(), 10);
        // Offline: kept for the next connection, without an event.
        signal_backend_set_profile_name(backend, c"Ada Lovelace".as_ptr());
        // Offline: nothing to list or answer, and no event.
        signal_backend_list_groups(backend);
        signal_backend_accept_invitation(backend, c"group".as_ptr());
        signal_backend_decline_invitation(backend, c"group".as_ptr());
        signal_backend_forget(backend, c"peer".as_ptr(), 12);
        // Offline: nothing is found, and no event.
        let numbers = [c"07700 900123".as_ptr()];
        let found_before = [c"".as_ptr()];
        signal_backend_discover(
            backend,
            numbers.as_ptr(),
            found_before.as_ptr(),
            numbers.len(),
        );
        let accounts = [c"PNI:7c8d9e0f-1a2b-4c3d-8e4f-5a6b7c8d9e0f".as_ptr()];
        signal_backend_found(backend, numbers.as_ptr(), accounts.as_ptr(), numbers.len());
        let file = SignalFile {
            data: b"jpeg".as_ptr(),
            size: 4,
            content_type: c"image/jpeg".as_ptr(),
            file_name: std::ptr::null(),
        };
        signal_backend_send_files(backend, c"peer".as_ptr(), 15, std::ptr::null(), &file, 1);
        signal_backend_send_reaction(
            backend,
            c"group".as_ptr(),
            16,
            c"👍".as_ptr(),
            false,
            c"peer".as_ptr(),
            9,
        );
        signal_backend_send_edit(
            backend,
            c"peer".as_ptr(),
            17,
            9,
            c"hi again".as_ptr(),
            std::ptr::null(),
            0,
            std::ptr::null(),
        );
        signal_backend_send_delete(backend, c"group".as_ptr(), 18, 9);
        signal_backend_free(backend);
    }

    assert_eq!(
        *log.lock().unwrap(),
        vec![
            Seen::Failed(0),
            Seen::SendFailed("peer".into(), 9, 0),
            Seen::SendFailed("group".into(), 11, 0),
            Seen::SendFailed("peer".into(), 15, 0),
            Seen::SendFailed("group".into(), 16, 0),
            Seen::SendFailed("peer".into(), 17, 0),
            Seen::SendFailed("group".into(), 18, 0)
        ]
    );
}

// Roles are Telepathy's Member_Role: 1 for an administrator.
#[test]
fn group_roles_reach_their_c_callback() {
    let log = new_log();
    let events = callbacks(log);

    events.groups(&[GroupInfo {
        id: "group".into(),
        title: "Book club".into(),
        description: String::new(),
        membership: Membership::Member,
        members: vec!["peer".into(), "other".into()],
        roles: vec![
            MemberRole {
                member: "peer".into(),
                admin: true,
                title: "🦊 Fox".into(),
            },
            MemberRole {
                member: "other".into(),
                admin: false,
                title: "Scribe".into(),
            },
        ],
    }]);

    assert_eq!(
        log.lock().unwrap()[0],
        Seen::Roles(
            "group".into(),
            vec![
                ("peer".into(), 1, "🦊 Fox".into()),
                ("other".into(), 0, "Scribe".into()),
            ]
        )
    );
}

#[test]
fn group_pictures_reach_their_c_callback() {
    let log = new_log();
    let events = callbacks(log);

    events.group_picture("group", "token", b"png");
    events.group_picture("group", "", &[]);

    assert_eq!(
        *log.lock().unwrap(),
        vec![
            Seen::GroupPicture("group".into(), "token".into(), b"png".to_vec()),
            Seen::GroupPicture("group".into(), String::new(), Vec::new()),
        ]
    );
}

#[test]
fn device_events_reach_the_c_callbacks() {
    let log = new_log();
    let events = callbacks(log);

    events.devices(&[Device {
        id: 2,
        name: "Signal Desktop".into(),
        created: 1_700_000_050_000,
        last_seen: 1_700_000_090_000,
    }]);
    events.device_linked(true);
    events.device_linked(false);

    assert_eq!(
        *log.lock().unwrap(),
        vec![
            Seen::Devices(vec![(
                2,
                "Signal Desktop".into(),
                1_700_000_050_000,
                1_700_000_090_000
            )]),
            Seen::DeviceLinked(true),
            Seen::DeviceLinked(false),
        ]
    );
}

#[test]
fn messages_sent_elsewhere_reach_their_c_callback() {
    let log = new_log();
    let events = callbacks(log);

    events.sent_elsewhere(&Incoming {
        sender: "peer".into(),
        group: Some("group".into()),
        sent_at: 21,
        text: "On my way".into(),
        expire_timer: 60,
        files: Vec::new(),
        quote: None,
    });

    assert_eq!(
        *log.lock().unwrap(),
        vec![Seen::SentElsewhere(
            "peer".into(),
            Some("group".into()),
            21,
            "On my way".into(),
            60
        )]
    );
}

#[test]
fn messages_read_elsewhere_reach_their_c_callback() {
    let log = new_log();
    let events = callbacks(log);

    events.read_elsewhere("peer", 21);

    assert_eq!(
        *log.lock().unwrap(),
        vec![Seen::ReadElsewhere("peer".into(), 21)]
    );
}

#[test]
fn reactions_made_elsewhere_reach_their_c_callback() {
    let log = new_log();
    let events = callbacks(log);

    events.reacted_elsewhere(&Reaction {
        sender: "peer".into(),
        group: None,
        sent_at: 30,
        emoji: "👍".into(),
        target_author: "peer".into(),
        target_sent_at: 21,
        expire_timer: 0,
    });

    assert_eq!(
        *log.lock().unwrap(),
        vec![Seen::ReactedElsewhere(
            "peer".into(),
            None,
            "👍".into(),
            "peer".into(),
            21
        )]
    );
}

#[test]
fn typing_reaches_its_c_callback() {
    let log = new_log();
    let events = callbacks(log);

    events.typing(&Typing {
        sender: "peer".into(),
        group: Some("group".into()),
        started: true,
    });

    assert_eq!(
        *log.lock().unwrap(),
        vec![Seen::Typing("peer".into(), Some("group".into()), true)]
    );
}

// Saving to the gallery: the gallery's folders under the home folder.
#[test]
fn media_saved_to_the_gallery_go_under_home() {
    assert_eq!(
        signal_backend::ffi::media_for(true, Some("/c".into()), Some("/h".into())),
        Some(signal_backend::attachment::Media::Gallery("/h".into()))
    );
}

// Not saving: a private folder in the cache, by default under the home folder.
#[test]
fn media_kept_privately_go_in_the_cache() {
    use signal_backend::attachment::Media;
    assert_eq!(
        signal_backend::ffi::media_for(false, Some("/c".into()), Some("/h".into())),
        Some(Media::Private("/c/telepathy-signal/media".into()))
    );
    assert_eq!(
        signal_backend::ffi::media_for(false, None, Some("/h".into())),
        Some(Media::Private("/h/.cache/telepathy-signal/media".into()))
    );
    assert_eq!(signal_backend::ffi::media_for(false, None, None), None);
}
