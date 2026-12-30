//! One account's connection to Signal, independent of Presage and of C.
//!
//! Presage futures are not `Send`: the session runs on one thread, so its
//! traits need no `Send` bounds.
#![allow(async_fn_in_trait)]

use std::cell::RefCell;
use std::collections::{HashMap, HashSet};
use std::path::PathBuf;
use std::rc::Rc;

use futures_util::StreamExt;
use futures_util::stream::LocalBoxStream;
use presage::libsignal_service::Profile;
use presage::libsignal_service::content::{
    AttachmentPointer, Content, ContentBody, DataMessage, EditMessage,
};
use presage::libsignal_service::prelude::Uuid;
use presage::libsignal_service::proto::data_message::Delete;
use presage::libsignal_service::protocol::{Aci, ServiceId};
use presage::libsignal_service::sender::AttachmentSpec;
use tokio::sync::{Notify, mpsc};
use url::Url;

use crate::attachment::{
    LARGEST_DOWNLOAD, Media, Outcome, OutgoingFile, attachments, file_name, kind, note, spec,
    unused_path,
};
use crate::avatar::avatar_token;
use crate::contact::{Name, name, own_name};
use crate::device::{Device, link_url};
use crate::discovery::e164;
use crate::group::{
    GroupInfo, Ids, Membership, StoredGroup, group_id, group_outgoing, master_key, membership,
    other_members, title,
};
use crate::incoming::{
    Incoming, SavedFile, compose, incoming, message as message_of, sent_elsewhere,
    storage_changed_elsewhere,
};
use crate::linked::{LinkBook, Linked};
use crate::lookups::{Lookup, Lookups};
use crate::outgoing::{self, SendFailure};
use crate::quote::{OutgoingQuote, Quoted, incoming_quote, quoted, replying};
use crate::reaction::{OwnReaction, Reaction, own_reaction, reaction, reaction_of};
use crate::receipt::{Kind, read_elsewhere, receipt};
use crate::revision::{Edit, Revision, deleted_elsewhere, edited_elsewhere, revision};
use crate::storage::keep_storage;
use crate::timer::{TimerChange, timer_change};
use crate::typing::{Typing, typing};

/// A conversation in Presage's store.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Chat {
    /// With the peer with this ACI.
    Peer(Uuid),
    /// In the group with this master key.
    Group(Vec<u8>),
}

/// Why the connection failed; the values of SIGNAL_FAILURE_* in signal_backend.h.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[repr(i32)]
pub enum Failure {
    NotRegistered = 0,
    Unreachable = 1,
}

/// What telepathy-signal hears from the session.
pub trait Events {
    fn connected(&self);
    fn failed(&self, failure: Failure);
    fn message_received(&self, message: &Incoming);
    fn send_failed(&self, recipient: &str, sent_at: u64, failure: SendFailure);
    /// The peer's phone got, or the peer read, our message sent at `sent_at`.
    fn receipt(&self, peer: &str, sent_at: u64, kind: Kind);
    /// The peer's profile gives this name.
    fn named(&self, peer: &str, name: &Name);
    /// The peer's profile picture, named by its token.
    fn avatar(&self, peer: &str, token: &str, picture: &[u8]);
    /// The peers in the store: those who have written to us.
    fn listed(&self, peers: &[String]);
    /// The group, by its public identifier, has this title.
    fn titled(&self, group: &str, title: &str);
    /// The stored groups we are in or invited to.
    fn groups(&self, groups: &[GroupInfo]);
    /// The group's picture, by the group's public identifier, named by its
    /// token.
    fn group_picture(&self, group: &str, token: &str, picture: &[u8]);
    /// A peer set a chat's disappearing timer.
    fn timer_changed(&self, change: &TimerChange);
    /// The sender edited their message sent at `message.sent_at`: it now
    /// reads `message.text`.
    fn edited(&self, message: &Incoming);
    /// The sender deleted their message sent at `sent_at` for everyone.
    fn deleted(&self, sender: &str, sent_at: u64);
    /// A peer reacted to a message.
    fn reacted(&self, reaction: &Reaction);
    /// These address book numbers, as written there, are on Signal, with
    /// their ACIs.
    fn discovered(&self, found: &[(String, String)]);
    /// Our message sent at `sent_at` in the chat (a peer's ACI or a group's
    /// public identifier) disappears `timer` seconds after sending.
    fn expiring(&self, chat: &str, sent_at: u64, timer: u32);
    /// Each linked ID that is not its chat's, with the chat's ID: told before
    /// connecting if there are any, and whenever a link changes.
    fn linked(&self, chats: &[(String, String)]);
    /// Our message sent on another of our devices: `message.sender` is the
    /// peer it went to, or for a group (`message.group`) our own account.
    fn sent_elsewhere(&self, message: &Incoming);
    /// Our edit made on another of our devices of our message sent at
    /// `message.sent_at`, in its chat as for `sent_elsewhere`: it now reads
    /// `message.text`.
    fn edited_elsewhere(&self, message: &Incoming);
    /// A peer started or stopped typing to us or in a group.
    fn typing(&self, typing: &Typing);
    /// Our reaction made on another of our devices: `reaction.sender` is the
    /// peer's chat it was made in, or for a group our own account.
    fn reacted_elsewhere(&self, reaction: &Reaction);
    /// The user read the author's message sent at `sent_at` on another of
    /// our devices.
    fn read_elsewhere(&self, author: &str, sent_at: u64);
    /// The devices on our account, this phone included.
    fn devices(&self, devices: &[Device]);
    /// Whether the device whose link was given is now linked.
    fn device_linked(&self, linked: bool);
    /// A line for the CM's log: never an ID or content.
    fn note(&self, line: &str);
}

/// What comes from Signal while connected.
pub enum Arrival {
    Content(Box<Content>),
    /// Signal on the main phone sent its contacts, now in the store: how
    /// many were saved (none if they could not be), and whether that is all
    /// of them.
    Contacts {
        saved: Option<usize>,
        complete: bool,
    },
}

/// A registered Signal account.
pub trait Signal: Clone {
    async fn messages(&mut self) -> Result<LocalBoxStream<'static, Arrival>, Failure>;
    /// This device is linked to Signal on another phone, its main device.
    fn is_linked_device(&self) -> bool;
    /// Asks the main device for its contacts; they arrive as
    /// `Arrival::Contacts`.
    async fn request_contacts(&mut self) -> Result<(), Failure>;
    /// Stores the contacts and profile keys the account's Storage Service
    /// holds; how many keys were new.
    async fn contacts_from_storage(&mut self) -> Result<usize, Failure>;
    /// The chat's disappearing timer and its version, if the chat has one.
    async fn chat_timer(&self, peer: &ServiceId) -> Option<(u32, u32)>;
    async fn send(
        &mut self,
        peer: ServiceId,
        message: DataMessage,
        sent_at: u64,
    ) -> Result<(), SendFailure>;
    /// Sends our edit of a message to the peer.
    async fn send_edit(
        &mut self,
        peer: ServiceId,
        edit: EditMessage,
        sent_at: u64,
    ) -> Result<(), SendFailure>;
    /// Sends our edit of a message to the group with this master key.
    async fn send_edit_to_group(
        &mut self,
        master_key: &[u8],
        edit: EditMessage,
        sent_at: u64,
    ) -> Result<(), SendFailure>;
    /// Tells the peer its message sent at `sent_at` was delivered.
    async fn acknowledge(&mut self, peer: ServiceId, sent_at: u64) -> Result<(), SendFailure>;
    /// Tells the chat we started or stopped typing, for devices online now
    /// only; what became of it is only for the log.
    async fn send_typing(&mut self, to: Chat, started: bool) -> String;
    /// Tells the peer we read their message sent at `sent_at`, and our other
    /// devices that it is read.
    async fn mark_read(&mut self, peer: ServiceId, sent_at: u64) -> Result<(), SendFailure>;
    /// The peer's profile, if their profile key is known.
    async fn profile(&mut self, peer: &ServiceId) -> Option<Profile>;
    /// The name the store keeps for the peer, if any: from the Storage
    /// Service's record of them.
    async fn stored_name(&self, peer: &ServiceId) -> Option<String>;
    /// The peer's profile picture, if it has one.
    async fn avatar(&mut self, peer: &ServiceId) -> Option<Vec<u8>>;
    /// The group's picture, if it has one.
    async fn group_picture(&mut self, master_key: &[u8]) -> Option<Vec<u8>>;
    /// Our own profile key.
    fn profile_key(&self) -> [u8; 32];
    /// The attachment's contents, downloaded and decrypted.
    async fn download(&mut self, attachment: &AttachmentPointer) -> Option<Vec<u8>>;
    /// Encrypts and uploads the files, giving pointers to send them by.
    async fn upload(
        &mut self,
        files: Vec<(AttachmentSpec, Vec<u8>)>,
    ) -> Result<Vec<AttachmentPointer>, SendFailure>;
    /// Our own profile as Signal last gave it.
    async fn own_profile(&mut self) -> Option<Profile>;
    /// Publishes our profile with this name.
    async fn upload_profile(&mut self, name: &Name) -> Result<(), Failure>;
    /// Brings the Storage Service up to date with the groups and contacts.
    async fn sync_storage(&mut self) -> Result<(), Failure>;
    /// The UUIDs of the peers in the store.
    async fn contacts(&self) -> Vec<Uuid>;
    /// The group with this master key, as stored.
    async fn group(&self, master_key: &[u8]) -> Option<StoredGroup>;
    /// The master keys of the stored groups.
    async fn group_keys(&self) -> Vec<Vec<u8>>;
    async fn send_to_group(
        &mut self,
        master_key: &[u8],
        message: DataMessage,
        sent_at: u64,
    ) -> Result<(), SendFailure>;
    /// Deletes the stored message sent at `sent_at` in the chat.
    async fn forget(&mut self, chat: Chat, sent_at: u64);
    /// The stored message by the account with this ACI, sent at `sent_at`.
    async fn message_by(&self, author: &str, sent_at: u64) -> Option<DataMessage>;
    /// Our account's and our phone number's service IDs.
    fn own_ids(&self) -> Ids;
    /// Our phone number, `+<country><number>`.
    fn own_number(&self) -> String;
    /// Which of the numbers (`+<country><number>`) are on Signal, with their
    /// accounts, or their phone number identities where the account stays
    /// hidden; `None` when Signal could not be asked.
    /// `known` are profile keys to look up with beyond the store's.
    async fn discover(
        &mut self,
        numbers: Vec<String>,
        known: Vec<(Aci, [u8; 32])>,
    ) -> Option<Vec<(String, ServiceId)>>;
    /// Accepts the invitation sent to `invitee`, one of our own service IDs.
    async fn accept_invitation(&mut self, master_key: &[u8], invitee: &str) -> Result<(), Failure>;
    /// Declines the invitation sent to `invitee`, one of our own service IDs.
    async fn decline_invitation(&mut self, master_key: &[u8], invitee: &str)
    -> Result<(), Failure>;
    /// The devices on our account, this phone included.
    async fn devices(&self) -> Result<Vec<Device>, Failure>;
    /// Links the device that shows this link, giving it our account.
    async fn link_device(&mut self, url: Url) -> Result<(), Failure>;
    /// Unlinks the device with Signal's number `id`.
    async fn unlink_device(&mut self, id: u32) -> Result<(), Failure>;
}

/// Opens the account the session is for.
pub trait Opener {
    type Signal: Signal + 'static;
    async fn open(&self) -> Result<Self::Signal, Failure>;
}

#[derive(Debug)]
pub enum Command {
    Start,
    Stop,
    /// A text message to the peer with this ACI, replying to the quoted one.
    Send {
        recipient: String,
        sent_at: u64,
        text: String,
        quote: Option<OutgoingQuote>,
    },
    /// The peer's message sent at `sent_at` is in the history.
    Acknowledge {
        sender: String,
        sent_at: u64,
    },
    /// The user started or stopped typing in the chat: a peer's ACI, or a
    /// group's public identifier.
    Typing {
        chat: String,
        started: bool,
    },
    /// The user read the peer's message sent at `sent_at`.
    MarkRead {
        sender: String,
        sent_at: u64,
    },
    /// A text message to the group with this public identifier, replying to
    /// the quoted one.
    SendToGroup {
        group: String,
        sent_at: u64,
        text: String,
        quote: Option<OutgoingQuote>,
    },
    /// Delete the expired message sent at `sent_at` in the chat with this
    /// peer's ACI or group's public identifier from Presage's store.
    Forget {
        chat: String,
        sent_at: u64,
    },
    /// Files, with an optional caption, to the peer with this ACI or the group
    /// with this public identifier, in one message.
    SendFiles {
        chat: String,
        sent_at: u64,
        files: Vec<OutgoingFile>,
        caption: Option<String>,
    },
    /// Our edit, sent at `sent_at`, of our message sent at `target_sent_at`
    /// in the chat with this peer's ACI or group's public identifier; an
    /// edit of our reply quotes again.
    SendEdit {
        chat: String,
        sent_at: u64,
        target_sent_at: u64,
        text: String,
        quote: Option<OutgoingQuote>,
    },
    /// Our delete for everyone, sent at `sent_at`, of our message sent at
    /// `target_sent_at` in the chat with this peer's ACI or group's public
    /// identifier.
    SendDelete {
        chat: String,
        sent_at: u64,
        target_sent_at: u64,
    },
    /// Our reaction, sent at `sent_at`, to a message in the chat with this
    /// peer's ACI or group's public identifier.
    SendReaction {
        chat: String,
        sent_at: u64,
        reaction: OwnReaction,
    },
    /// Report the stored groups we are in or invited to.
    ListGroups,
    /// Find which of these address book numbers are on Signal.
    Discover {
        numbers: Vec<String>,
        /// What the last lookup found for these numbers, by number.
        found_before: Vec<(String, String)>,
    },
    /// What the last lookup found, by number, for repeating it.
    Found {
        found: Vec<(String, String)>,
    },
    /// Join the group with this public identifier, which invited our account.
    AcceptInvitation {
        group: String,
    },
    /// Decline the group's invitation.
    DeclineInvitation {
        group: String,
    },
    /// Our profile name: the account's display name, unless that is the
    /// account's number.
    SetProfileName {
        display_name: String,
        account: String,
    },
    /// Report the devices on our account.
    ListDevices,
    /// Link the device showing this link (its QR code's text).
    LinkDevice {
        url: String,
    },
    /// Unlink the device with Signal's number `id`.
    UnlinkDevice {
        id: u32,
    },
}

/// Serves `commands` until their sender is gone. Runs inside a `LocalSet`.
pub async fn run(
    opener: impl Opener,
    events: impl Events + 'static,
    mut commands: mpsc::UnboundedReceiver<Command>,
    // Where attachments are written; without it they are not downloaded.
    media: Option<Media>,
    // Chats begun at a phone number identity, linked to the accounts that
    // answered them; without a file the links last only this session.
    links: Option<PathBuf>,
) {
    let book = Rc::new(LinkBook::open(links));
    let events = Rc::new(Linked {
        events,
        book: book.clone(),
    });
    book.on_change({
        let events = Rc::downgrade(&events);
        move |chats| {
            if let Some(events) = events.upgrade() {
                events.linked(chats);
            }
        }
    });
    let lookups = Rc::new(Lookups::default());
    let mut connection: Option<Connection<_>> = None;
    let mut profile_name = None;
    while let Some(command) = commands.recv().await {
        match book.command(command) {
            Command::Start if connection.is_some() => {}
            Command::Start => match opener.open().await {
                Ok(signal) => {
                    let groups = GroupKeys::default();
                    let named = Named::default();
                    let pictured = Pictured::default();
                    let storage = Rc::new(Notify::new());
                    let receiving = tokio::task::spawn_local(receive(
                        signal.clone(),
                        events.clone(),
                        profile_name.clone(),
                        groups.clone(),
                        named.clone(),
                        Shared {
                            media: media.clone(),
                            book: book.clone(),
                            lookups: lookups.clone(),
                            pictured: pictured.clone(),
                        },
                        storage.clone(),
                    ));
                    let keeping = tokio::task::spawn_local(keep_storage(storage, {
                        let signal = signal.clone();
                        move || sync_storage(signal.clone())
                    }));
                    connection = Some(Connection {
                        signal,
                        groups,
                        named,
                        pictured,
                        receiving,
                        keeping,
                    });
                }
                Err(failure) => events.failed(failure),
            },
            Command::Stop => connection = None,
            Command::SetProfileName {
                display_name,
                account,
            } => {
                profile_name = own_name(&display_name, &account);
                if let (Some(connection), Some(name)) = (&connection, &profile_name) {
                    tokio::task::spawn_local(publish_name(connection.signal.clone(), name.clone()));
                }
            }
            Command::Send {
                recipient,
                sent_at,
                text,
                quote,
            } => match &connection {
                Some(connection) => {
                    tokio::task::spawn_local(send(
                        connection.signal.clone(),
                        events.clone(),
                        recipient,
                        sent_at,
                        (text, quote),
                    ));
                }
                None => events.send_failed(&recipient, sent_at, SendFailure::Temporary),
            },
            Command::SendToGroup {
                group,
                sent_at,
                text,
                quote,
            } => match &connection {
                Some(connection) => {
                    let key = connection.groups.borrow().get(&group).cloned();
                    tokio::task::spawn_local(send_to_group(
                        connection.signal.clone(),
                        events.clone(),
                        key,
                        group,
                        sent_at,
                        (text, quote),
                    ));
                }
                None => events.send_failed(&group, sent_at, SendFailure::Temporary),
            },
            Command::SendFiles {
                chat,
                sent_at,
                files,
                caption,
            } => match &connection {
                Some(connection) => {
                    let key = connection.groups.borrow().get(&chat).cloned();
                    tokio::task::spawn_local(send_files(
                        connection.signal.clone(),
                        events.clone(),
                        key,
                        chat,
                        sent_at,
                        (files, caption),
                    ));
                }
                None => events.send_failed(&chat, sent_at, SendFailure::Temporary),
            },
            Command::SendEdit {
                chat,
                sent_at,
                target_sent_at,
                text,
                quote,
            } => match &connection {
                Some(connection) => {
                    let key = connection.groups.borrow().get(&chat).cloned();
                    tokio::task::spawn_local(send_edit(
                        connection.signal.clone(),
                        events.clone(),
                        key,
                        chat,
                        sent_at,
                        (target_sent_at, text, quote),
                    ));
                }
                None => events.send_failed(&chat, sent_at, SendFailure::Temporary),
            },
            Command::SendDelete {
                chat,
                sent_at,
                target_sent_at,
            } => match &connection {
                Some(connection) => {
                    let key = connection.groups.borrow().get(&chat).cloned();
                    tokio::task::spawn_local(send_delete(
                        connection.signal.clone(),
                        events.clone(),
                        key,
                        chat,
                        sent_at,
                        target_sent_at,
                    ));
                }
                None => events.send_failed(&chat, sent_at, SendFailure::Temporary),
            },
            Command::SendReaction {
                chat,
                sent_at,
                reaction,
            } => match &connection {
                Some(connection) => {
                    let key = connection.groups.borrow().get(&chat).cloned();
                    tokio::task::spawn_local(send_reaction(
                        connection.signal.clone(),
                        events.clone(),
                        key,
                        chat,
                        sent_at,
                        reaction,
                    ));
                }
                None => events.send_failed(&chat, sent_at, SendFailure::Temporary),
            },
            // Offline the store is closed: telepathy-signal asks again on
            // the next connection.
            Command::Forget { chat, sent_at } => {
                if let Some(connection) = &connection {
                    let group = connection.groups.borrow().get(&chat).cloned();
                    let chat = match (group, Uuid::parse_str(&chat)) {
                        (Some(key), _) => Some(Chat::Group(key)),
                        (None, Ok(peer)) => Some(Chat::Peer(peer)),
                        (None, Err(_)) => None,
                    };
                    if let Some(chat) = chat {
                        let mut signal = connection.signal.clone();
                        tokio::task::spawn_local(async move { signal.forget(chat, sent_at).await });
                    }
                }
            }
            // Offline, the groups are unknown and invitations wait.
            Command::ListGroups => {
                if let Some(connection) = &connection {
                    tokio::task::spawn_local(list_groups(
                        connection.signal.clone(),
                        events.clone(),
                        connection.named.clone(),
                        connection.pictured.clone(),
                    ));
                }
            }
            Command::Found { found } => lookups.done(Lookup {
                numbers: found.iter().map(|(number, _)| number.clone()).collect(),
                found,
            }),
            // Offline, nothing is found: telepathy-signal asks on connecting.
            Command::Discover {
                numbers,
                found_before,
            } => {
                if let Some(connection) = &connection {
                    tokio::task::spawn_local(discover(
                        connection.signal.clone(),
                        events.clone(),
                        book.clone(),
                        lookups.clone(),
                        numbers,
                        found_before,
                        Vec::new(),
                    ));
                }
            }
            Command::AcceptInvitation { group } => {
                answer(&connection, &events, &group, true);
            }
            Command::DeclineInvitation { group } => {
                answer(&connection, &events, &group, false);
            }
            // Offline, the devices are unknown.
            Command::ListDevices => {
                if let Some(connection) = &connection {
                    tokio::task::spawn_local(list_devices(
                        connection.signal.clone(),
                        events.clone(),
                    ));
                }
            }
            Command::LinkDevice { url } => match (&connection, link_url(&url)) {
                (Some(connection), Some(url)) => {
                    tokio::task::spawn_local(link_device(
                        connection.signal.clone(),
                        events.clone(),
                        url,
                    ));
                }
                _ => events.device_linked(false),
            },
            Command::UnlinkDevice { id } => {
                if let Some(connection) = &connection {
                    let mut signal = connection.signal.clone();
                    let events = events.clone();
                    tokio::task::spawn_local(async move {
                        let _ = signal.unlink_device(id).await;
                        list_devices(signal, events).await;
                    });
                }
            }
            // Offline, the receipt is lost: the peer only misses a tick.
            Command::Acknowledge { sender, sent_at } => {
                if let (Some(connection), Ok(peer)) = (&connection, outgoing::recipient(&sender)) {
                    let mut signal = connection.signal.clone();
                    tokio::task::spawn_local(async move {
                        let _ = signal.acknowledge(peer, sent_at).await;
                    });
                }
            }
            Command::Typing { chat, started } => {
                if let Some(connection) = &connection {
                    match typing_chat(&connection.groups.borrow(), &chat) {
                        Some(to) => {
                            let mut signal = connection.signal.clone();
                            let events = events.clone();
                            tokio::task::spawn_local(async move {
                                events.note(&signal.send_typing(to, started).await);
                            });
                        }
                        None => events.note("typing: no chat"),
                    }
                }
            }
            Command::MarkRead { sender, sent_at } => {
                if let (Some(connection), Ok(peer)) = (&connection, outgoing::recipient(&sender)) {
                    let mut signal = connection.signal.clone();
                    tokio::task::spawn_local(async move {
                        let _ = signal.mark_read(peer, sent_at).await;
                    });
                }
            }
        }
    }
}

/// The profile key a message carries.
fn profile_key_of(content: &Content) -> Option<[u8; 32]> {
    match &content.body {
        ContentBody::DataMessage(message) => message.profile_key.as_deref()?.try_into().ok(),
        _ => None,
    }
}

/// Reports which of the address book's numbers are on Signal, as the
/// address book writes them.
async fn discover(
    mut signal: impl Signal + 'static,
    events: Rc<impl Events + 'static>,
    book: Rc<LinkBook>,
    lookups: Rc<Lookups>,
    numbers: Vec<String>,
    found_before: Vec<(String, String)>,
    known: Vec<(Aci, [u8; 32])>,
) {
    let own = signal.own_number();
    let written: Vec<(String, String)> = numbers
        .iter()
        .cloned()
        .filter_map(|number| Some((e164(&number, &own)?, number)))
        .collect();
    let lookup: Vec<String> = written
        .iter()
        .map(|(e164, _)| e164.clone())
        .collect::<HashSet<_>>()
        .into_iter()
        .collect();
    // A failed lookup reports nothing: what was found before still holds.
    let Some(accounts) = signal.discover(lookup, known).await else {
        return;
    };
    let accounts: HashMap<String, ServiceId> = accounts.into_iter().collect();
    let found: Vec<(String, String)> = written
        .into_iter()
        .filter_map(|(e164, number)| {
            let account = accounts.get(&e164)?;
            Some((number, account.service_id_string()))
        })
        .collect();
    // A number that gave its phone number identity before and its account
    // now is one person: the account joins the chat begun at the PNI.
    let before: HashMap<String, String> = found_before.into_iter().collect();
    for (number, account) in &found {
        let parsed = (
            before
                .get(number)
                .and_then(|id| ServiceId::parse_from_service_id_string(id)),
            ServiceId::parse_from_service_id_string(account),
        );
        if let (Some(ServiceId::Pni(pni)), Some(ServiceId::Aci(aci))) = parsed {
            book.link(pni, aci);
        }
    }
    lookups.done(Lookup {
        numbers,
        found: found.clone(),
    });
    events.discovered(&found);
}

/// Learns the profile keys in the Storage Service; with new ones, the last
/// lookup again, if it found some number only by its phone number identity:
/// the keys now find their accounts, which join the chats begun there.
async fn keys_from_storage(
    mut signal: impl Signal + 'static,
    events: Rc<impl Events + 'static>,
    book: Rc<LinkBook>,
    lookups: Rc<Lookups>,
    first_lookup_by: tokio::time::Instant,
) {
    let Ok(new) = signal.contacts_from_storage().await else {
        return events.note("storage not read");
    };
    events.note(&format!("profile keys from storage: {new} new"));
    if new == 0 {
        return;
    }
    let _ = tokio::time::timeout_at(first_lookup_by, lookups.looked_up()).await;
    if let Some(again) = lookups.again() {
        discover(
            signal,
            events,
            book,
            lookups,
            again.numbers,
            again.found,
            Vec::new(),
        )
        .await;
    }
}

/// Group titles announced on a connection, by public identifier.
type Titles = Rc<RefCell<HashMap<String, String>>>;

/// The master keys of the groups this connection knows, by public identifier.
type GroupKeys = Rc<RefCell<HashMap<String, Vec<u8>>>>;

/// The peers this connection has named, by service ID: each once.
type Named = Rc<RefCell<HashSet<String>>>;
/// The picture this connection last told for each group, by its token; a
/// group not in it was told none.
type Pictured = Rc<RefCell<HashMap<String, String>>>;

/// Answers the group's invitation on the connection; offline it waits.
fn answer<S: Signal + 'static>(
    connection: &Option<Connection<S>>,
    events: &Rc<impl Events + 'static>,
    group: &str,
    accept: bool,
) {
    if let Some(connection) = connection {
        let key = connection.groups.borrow().get(group).cloned();
        tokio::task::spawn_local(answer_invitation(
            connection.signal.clone(),
            events.clone(),
            connection.named.clone(),
            connection.pictured.clone(),
            key,
            accept,
        ));
    }
}

/// A started session: receiving until dropped.
/// What a session's connections share: where attachments are saved, the
/// chats linked to accounts, and the address book lookups.
struct Shared {
    media: Option<Media>,
    book: Rc<LinkBook>,
    lookups: Rc<Lookups>,
    pictured: Pictured,
}

/// What a connection told of its groups: their titles and pictures.
#[derive(Clone)]
struct GroupsTold {
    titles: Titles,
    pictured: Pictured,
}

struct Connection<S> {
    signal: S,
    groups: GroupKeys,
    named: Named,
    pictured: Pictured,
    receiving: tokio::task::JoinHandle<()>,
    keeping: tokio::task::JoinHandle<()>,
}

impl<S> Drop for Connection<S> {
    fn drop(&mut self) {
        self.receiving.abort();
        self.keeping.abort();
    }
}

/// A failed sync is tried again at the next change or connection.
async fn sync_storage(mut signal: impl Signal) {
    let _ = signal.sync_storage().await;
}

/// How long a message waits for the lookup it set off.
const RELOOKUP_WAIT: std::time::Duration = std::time::Duration::from_secs(15);

/// How long a sender's first message waits for their name.
const NAME_WAIT: std::time::Duration = std::time::Duration::from_secs(5);

async fn receive(
    mut signal: impl Signal + 'static,
    events: Rc<impl Events + 'static>,
    profile_name: Option<Name>,
    groups: GroupKeys,
    named: Named,
    shared: Shared,
    // Told when the Storage Service should learn what this device knows.
    storage: Rc<Notify>,
) {
    let Shared {
        media,
        book,
        lookups,
        pictured,
    } = shared;
    let mut messages = match signal.messages().await {
        Ok(messages) => messages,
        Err(failure) => return events.failed(failure),
    };
    events.connected();
    storage.notify_one();
    // Messages waiting on the server arrive at once, before the address book
    // is looked up: until then, or this long, they wait for its links.
    let first_lookup_by = tokio::time::Instant::now() + RELOOKUP_WAIT;
    if let Some(profile_name) = profile_name {
        tokio::task::spawn_local(publish_name(signal.clone(), profile_name));
    }
    let stored: Vec<ServiceId> = signal
        .contacts()
        .await
        .into_iter()
        .map(|uuid| Aci::from(uuid).into())
        .collect();
    events.listed(
        &stored
            .iter()
            .map(ServiceId::service_id_string)
            .collect::<Vec<_>>(),
    );
    // A linked device starts with none: the main phone sends them.
    if stored.is_empty() && signal.is_linked_device() {
        let mut signal = signal.clone();
        let events = events.clone();
        tokio::task::spawn_local(async move {
            events.note(match signal.request_contacts().await {
                Ok(()) => "contacts requested",
                Err(_) => "contacts not requested",
            });
        });
    }
    // Its contacts' profile keys are in the Storage Service.
    if signal.is_linked_device() {
        tokio::task::spawn_local(keys_from_storage(
            signal.clone(),
            events.clone(),
            book.clone(),
            lookups.clone(),
            first_lookup_by,
        ));
    }
    // Each connection names a peer once: when listed, when they first write,
    // or as a member of a group listed.
    for peer in stored {
        named.borrow_mut().insert(peer.service_id_string());
        tokio::task::spawn_local(name_peer(signal.clone(), events.clone(), peer));
    }
    for key in signal.group_keys().await {
        if let Some(group) = group_id(&key) {
            groups.borrow_mut().insert(group, key);
        }
    }
    // The titles and pictures announced on this connection, by group.
    let told = GroupsTold {
        titles: Titles::default(),
        pictured,
    };
    let own = ServiceId::parse_from_service_id_string(&signal.own_ids().aci);
    loop {
        while let Some(arrival) = messages.next().await {
            let content = match arrival {
                Arrival::Content(content) => *content,
                Arrival::Contacts { saved, complete } => {
                    events.note(&contacts_note(saved, complete));
                    list_stored(&signal, &events, &named).await;
                    continue;
                }
            };
            // A reply to our message at their phone number identity proves
            // the account is theirs: it joins the chat begun there.
            if let (Some(pni), ServiceId::Aci(aci)) =
                (content.metadata.pni_verified, content.metadata.sender)
            {
                book.link(pni, aci);
            }
            // Someone not yet linked brings their profile key: looked up
            // with it, their number gives their account and links at once.
            if let (ServiceId::Aci(aci), Some(key)) =
                (content.metadata.sender, profile_key_of(&content))
            {
                let sender = content.metadata.sender.service_id_string();
                if !book.linked(&sender) {
                    let _ = tokio::time::timeout_at(first_lookup_by, lookups.looked_up()).await;
                }
                if let Some(again) = lookups.again_for(&sender).filter(|_| !book.linked(&sender)) {
                    let lookup = tokio::task::spawn_local(discover(
                        signal.clone(),
                        events.clone(),
                        book.clone(),
                        lookups.clone(),
                        again.numbers,
                        again.found,
                        vec![(aci, key)],
                    ));
                    // The message waits for the link, to land in the chat it
                    // belongs to; a slow lookup still links, later.
                    let _ = tokio::time::timeout(RELOOKUP_WAIT, lookup).await;
                }
            }
            match revision(&content) {
                Some(Revision::Edited(edit)) => events.edited(&edited_message(&signal, edit)),
                Some(Revision::Deleted { sender, sent_at }) => events.deleted(&sender, sent_at),
                None => {}
            }
            if let Some(reaction) = reaction(&content) {
                events.reacted(&reaction);
            }
            if let Some(typing) = typing(&content) {
                events.typing(&typing);
            }
            if let Some(own) = &own
                && let Some(sent) = sent_elsewhere(&content, own)
            {
                if let Some(reaction) = reaction_of(&sent) {
                    events.reacted_elsewhere(&reaction);
                }
                if let Some(edit) = edited_elsewhere(&sent) {
                    events.edited_elsewhere(&edited_message(&signal, edit));
                }
                if let Some((chat, sent_at)) = deleted_elsewhere(&sent) {
                    events.deleted(&chat, sent_at);
                }
                if let Some(ours) = message_of(&sent) {
                    if ours.expire_timer > 0 {
                        let chat = ours.group.as_ref().unwrap_or(&ours.sender);
                        events.expiring(chat, ours.sent_at, ours.expire_timer);
                    }
                    let events = events.clone();
                    deliver(&signal, &sent, ours, media.clone(), move |message| {
                        events.sent_elsewhere(message)
                    });
                }
            }
            if let Some(own) = &own {
                for (author, sent_at) in read_elsewhere(&content, own) {
                    events.read_elsewhere(&author, sent_at);
                }
            }
            if let Some(own) = &own
                && signal.is_linked_device()
                && storage_changed_elsewhere(&content, own)
            {
                tokio::task::spawn_local(keys_from_storage(
                    signal.clone(),
                    events.clone(),
                    book.clone(),
                    lookups.clone(),
                    first_lookup_by,
                ));
            }
            let message = incoming(&content);
            // Messages shows a group sender's name under their line: their
            // first line waits for it; a slow profile names them later.
            if let Some(message) = &message
                && named.borrow_mut().insert(message.sender.clone())
            {
                storage.notify_one();
                let naming = tokio::task::spawn_local(name_peer(
                    signal.clone(),
                    events.clone(),
                    content.metadata.sender,
                ));
                let _ = tokio::time::timeout(NAME_WAIT, naming).await;
            }
            let shown = message.is_some();
            if let Some(message) = message {
                let events = events.clone();
                deliver(&signal, &content, message, media.clone(), move |message| {
                    events.message_received(message)
                });
            }
            // Presage has stored the group as this message left it.
            if let Some(key) = master_key(&content)
                && let Some(group) = group_id(key)
            {
                if groups
                    .borrow_mut()
                    .insert(group.clone(), key.to_vec())
                    .is_none()
                {
                    storage.notify_one();
                }
                tokio::task::spawn_local(follow_group(
                    signal.clone(),
                    events.clone(),
                    named.clone(),
                    told.clone(),
                    key.to_vec(),
                    group,
                    !shown,
                ));
            }
            if let Some(change) = timer_change(&content) {
                events.timer_changed(&change);
            }
            if let Some(receipt) = receipt(&content) {
                for sent_at in receipt.sent_at {
                    events.receipt(&receipt.peer, sent_at, receipt.kind);
                }
            }
        }
        // Signal's websocket closes now and then: open it again, as its apps
        // do, rather than lose the connection.
        messages = match reopen(&mut signal).await {
            Ok(messages) => messages,
            Err(failure) => return events.failed(failure),
        };
    }
}

/// The log line for contacts from the main phone: counts only.
pub fn contacts_note(saved: Option<usize>, complete: bool) -> String {
    let saved = match saved {
        Some(count) => format!("{count} saved"),
        None => "none saved".into(),
    };
    let complete = if complete { "complete" } else { "incomplete" };
    format!("contacts from the main phone: {saved}, {complete}")
}

/// Lists the stored peers again, and names those not named yet.
async fn list_stored(
    signal: &(impl Signal + 'static),
    events: &Rc<impl Events + 'static>,
    named: &Named,
) {
    let stored: Vec<ServiceId> = signal
        .contacts()
        .await
        .into_iter()
        .map(|uuid| Aci::from(uuid).into())
        .collect();
    events.listed(
        &stored
            .iter()
            .map(ServiceId::service_id_string)
            .collect::<Vec<_>>(),
    );
    for peer in stored {
        if named.borrow_mut().insert(peer.service_id_string()) {
            tokio::task::spawn_local(name_peer(signal.clone(), events.clone(), peer));
        }
    }
}

/// How long to wait before the next attempt to reopen the message stream:
/// at once, then doubling from a second up to a minute.
pub fn backoff(failures: u32) -> std::time::Duration {
    match failures {
        0 => std::time::Duration::ZERO,
        n => std::time::Duration::from_secs(1 << (n - 1).min(6))
            .min(std::time::Duration::from_secs(60)),
    }
}

/// Reopens the message stream until it opens, or the account is gone.
async fn reopen(signal: &mut impl Signal) -> Result<LocalBoxStream<'static, Arrival>, Failure> {
    let mut failures = 0;
    loop {
        // The first attempt goes at once: even a zero sleep waits for a timer tick.
        if failures > 0 {
            tokio::time::sleep(backoff(failures)).await;
        }
        match signal.messages().await {
            Ok(messages) => return Ok(messages),
            Err(Failure::NotRegistered) => return Err(Failure::NotRegistered),
            Err(Failure::Unreachable) => failures += 1,
        }
    }
}

/// Names the peer, then fetches their picture without holding anyone up.
async fn name_peer(
    mut signal: impl Signal + 'static,
    events: Rc<impl Events + 'static>,
    peer: ServiceId,
) {
    let named = match signal.profile(&peer).await.as_ref().and_then(name) {
        Some(name) => Some(name),
        None => signal.stored_name(&peer).await.map(|given| Name {
            given,
            family: None,
        }),
    };
    if let Some(name) = named {
        events.named(&peer.service_id_string(), &name);
    }
    tokio::task::spawn_local(picture_peer(signal, events, peer));
}

async fn picture_peer(mut signal: impl Signal, events: Rc<impl Events>, peer: ServiceId) {
    if let Some(picture) = signal.avatar(&peer).await {
        events.avatar(&peer.service_id_string(), &avatar_token(&picture), &picture);
    }
}

/// Delivers the content's message at once, or once its attachments are saved
/// and the quote it hands over is known.
fn deliver(
    signal: &(impl Signal + 'static),
    content: &Content,
    message: Incoming,
    media: Option<Media>,
    delivered: impl FnOnce(&Incoming) + 'static,
) {
    let (attached, body) = attachments(content);
    let quote = quoted(content);
    if attached.is_empty() && quote.is_none() {
        return delivered(&message);
    }
    tokio::task::spawn_local(deliver_composed(
        signal.clone(),
        Incoming {
            text: body.unwrap_or_default().to_owned(),
            ..message
        },
        (attached.to_vec(), quote),
        media,
        delivered,
    ));
}

/// Delivers the message once its attachments are saved, each told by a line
/// of its own, with what it quotes, if any, handed over for the UI. A
/// disappearing message's attachments are not saved: the copy would outlive
/// it.
async fn deliver_composed(
    mut signal: impl Signal,
    mut message: Incoming,
    (attachments, quote): (Vec<AttachmentPointer>, Option<Quoted>),
    media: Option<Media>,
    delivered: impl FnOnce(&Incoming),
) {
    let mut lines = Vec::new();
    for (index, attachment) in attachments.iter().enumerate() {
        let outcome = if message.expire_timer > 0 {
            Outcome::Disappearing
        } else if attachment.size() > LARGEST_DOWNLOAD {
            Outcome::TooLarge
        } else {
            match save(&mut signal, attachment, &message, index, media.as_ref()).await {
                Some(path) => {
                    message.files.push(SavedFile {
                        path: path.to_string_lossy().into_owned(),
                        content_type: attachment.content_type().to_owned(),
                    });
                    media.as_ref().map_or(Outcome::Saved, Media::outcome)
                }
                None => Outcome::Failed,
            }
        };
        lines.push(note(kind(attachment), &outcome));
    }
    let body = Some(message.text.as_str()).filter(|text| !text.is_empty());
    message.text = compose(body, lines).unwrap_or_default();
    if let Some(quote) = quote {
        message.quote = Some(incoming_quote(&quote, &signal.own_ids().aci));
    }
    delivered(&message);
}

/// The edited message, with what it quotes, if any, handed over for the UI.
fn edited_message(signal: &impl Signal, mut edit: Edit) -> Incoming {
    if let Some(quote) = edit.quote {
        edit.message.quote = Some(incoming_quote(&quote, &signal.own_ids().aci));
    }
    edit.message
}

/// Writes the attachment where the media go (the gallery's folder for its
/// kind, or the private one): its path, or None when it could not be
/// downloaded or written.
async fn save(
    signal: &mut impl Signal,
    attachment: &AttachmentPointer,
    message: &Incoming,
    index: usize,
    media: Option<&Media>,
) -> Option<PathBuf> {
    let (Some(media), Some(contents)) = (media, signal.download(attachment).await) else {
        return None;
    };
    let dir = media.folder_for(kind(attachment));
    let name = file_name(attachment, message.sent_at, index);
    let path = unused_path(&dir, &name, std::path::Path::exists);
    std::fs::create_dir_all(&dir)
        .and_then(|()| std::fs::write(&path, contents))
        .ok()
        .map(|()| path)
}

/// Uploads our profile unless Signal already has this name. A failed upload
/// is tried again on the next connection.
async fn publish_name(mut signal: impl Signal, profile_name: Name) {
    if signal.own_profile().await.as_ref().and_then(name) != Some(profile_name.clone()) {
        let _ = signal.upload_profile(&profile_name).await;
    }
}

/// Announces the group's title when it differs from the last one announced,
/// and after an update without text, which may have renamed, joined or left
/// it, reports the groups.
async fn follow_group(
    signal: impl Signal + 'static,
    events: Rc<impl Events + 'static>,
    named: Named,
    told: GroupsTold,
    key: Vec<u8>,
    group: String,
    update: bool,
) {
    if let Some(stored) = signal.group(&key).await
        && let Some(title) = title(&stored.title)
        && told.titles.borrow().get(&group) != Some(&title)
    {
        told.titles
            .borrow_mut()
            .insert(group.clone(), title.clone());
        events.titled(&group, &title);
    }
    if update {
        list_groups(signal, events, named, told.pictured).await;
    }
}
async fn list_groups(
    signal: impl Signal + 'static,
    events: Rc<impl Events + 'static>,
    named: Named,
    pictured: Pictured,
) {
    let ours = signal.own_ids();
    let mut groups = Vec::new();
    for key in signal.group_keys().await {
        let (Some(id), Some(stored)) = (group_id(&key), signal.group(&key).await) else {
            continue;
        };
        if let Some(membership) = membership(&stored, &ours) {
            let members = other_members(&stored, &ours, membership);
            // The group's page names them, also those who never wrote.
            for member in &members {
                if let Some(peer) = ServiceId::parse_from_service_id_string(member)
                    && named.borrow_mut().insert(member.clone())
                {
                    tokio::task::spawn_local(name_peer(signal.clone(), events.clone(), peer));
                }
            }
            tokio::task::spawn_local(picture_group(
                signal.clone(),
                events.clone(),
                pictured.clone(),
                key.clone(),
                id.clone(),
            ));
            groups.push(GroupInfo {
                id,
                title: title(&stored.title).unwrap_or_default(),
                description: stored.description.clone(),
                membership,
                members,
                roles: if membership == Membership::Member {
                    stored.roles.clone()
                } else {
                    Vec::new()
                },
            });
        }
    }
    events.groups(&groups);
}

/// Tells the group's picture when it differs from the one last told, an
/// empty token telling that the group has none.
async fn picture_group(
    mut signal: impl Signal,
    events: Rc<impl Events>,
    pictured: Pictured,
    key: Vec<u8>,
    id: String,
) {
    let picture = signal.group_picture(&key).await.unwrap_or_default();
    let token = if picture.is_empty() {
        String::new()
    } else {
        avatar_token(&picture)
    };
    let told = pictured.borrow().get(&id).cloned().unwrap_or_default();
    if token != told {
        pictured.borrow_mut().insert(id.clone(), token.clone());
        events.group_picture(&id, &token, &picture);
    }
}

async fn list_devices(signal: impl Signal, events: Rc<impl Events>) {
    if let Ok(devices) = signal.devices().await {
        events.devices(&devices);
    }
}

/// Links the device, then reports the devices as they now are.
async fn link_device(mut signal: impl Signal, events: Rc<impl Events>, url: Url) {
    let linked = signal.link_device(url).await.is_ok();
    events.device_linked(linked);
    if linked {
        list_devices(signal, events).await;
    }
}

/// Accepts or declines the group's invitation, sent to our account or our
/// number's identity, then reports the groups as they now are.
async fn answer_invitation(
    mut signal: impl Signal + 'static,
    events: Rc<impl Events + 'static>,
    named: Named,
    pictured: Pictured,
    key: Option<Vec<u8>>,
    accept: bool,
) {
    if let Some(key) = key
        && let Some(stored) = signal.group(&key).await
    {
        let ours = signal.own_ids();
        let invitee = match membership(&stored, &ours) {
            Some(Membership::Invited) => Some(&ours.aci),
            Some(Membership::InvitedByNumber) => Some(&ours.pni),
            _ => None,
        };
        let _ = match (invitee, accept) {
            (Some(invitee), true) => signal.accept_invitation(&key, invitee).await,
            (Some(invitee), false) => signal.decline_invitation(&key, invitee).await,
            (None, _) => Ok(()),
        };
    }
    list_groups(signal, events, named, pictured).await;
}

/// Tells how a send to the chat went: failed, or sent with a disappearing
/// timer that now runs for our copy.
fn report(events: &impl Events, chat: &str, sent_at: u64, sent: Result<u32, SendFailure>) {
    match sent {
        Ok(0) => {}
        Ok(timer) => events.expiring(chat, sent_at, timer),
        Err(failure) => events.send_failed(chat, sent_at, failure),
    }
}

/// Sends files to a peer, or to the group with this master key, in one
/// message. Nothing is uploaded for a chat we cannot send to.
async fn send_files(
    mut signal: impl Signal,
    events: Rc<impl Events>,
    key: Option<Vec<u8>>,
    chat: String,
    sent_at: u64,
    (files, caption): (Vec<OutgoingFile>, Option<String>),
) {
    let sent = async {
        let body = caption.filter(|caption| !caption.is_empty());
        let uploads = files
            .into_iter()
            .map(|file| (spec(&file), file.contents))
            .collect();
        match key {
            Some(key) => {
                let stored = group_to_send_to(&mut signal, &key).await?;
                let attachments = signal.upload(uploads).await?;
                let message = DataMessage {
                    body,
                    attachments,
                    ..group_outgoing("", sent_at, &key, &stored, signal.profile_key())
                };
                signal
                    .send_to_group(&key, message, sent_at)
                    .await
                    .map(|()| stored.timer)
            }
            None => {
                let peer = outgoing::recipient(&chat)?;
                let timer = signal.chat_timer(&peer).await.map_or(0, |(timer, _)| timer);
                let attachments = signal.upload(uploads).await?;
                let message = DataMessage {
                    body,
                    attachments,
                    ..outgoing::outgoing("", sent_at, signal.profile_key())
                };
                signal.send(peer, message, sent_at).await.map(|()| timer)
            }
        }
    };
    report(&*events, &chat, sent_at, sent.await);
}

/// The ACI of a message's author as the connection names them: us by our
/// number.
fn account_of(signal: &impl Signal, author: String) -> String {
    if author == signal.own_number() {
        signal.own_ids().aci
    } else {
        author
    }
}

/// The message, as our reply to the quoted one if any, quoting it as
/// stored when it is.
async fn as_reply(
    signal: &impl Signal,
    message: DataMessage,
    quote: Option<OutgoingQuote>,
) -> DataMessage {
    match quote {
        Some(quote) => {
            let quote = OutgoingQuote {
                author: account_of(signal, quote.author.clone()),
                ..quote
            };
            let original = signal.message_by(&quote.author, quote.sent_at).await;
            replying(message, &quote, original.as_ref())
        }
        None => message,
    }
}

/// The stored group with this master key, if we can send to it: a group we
/// left, or were removed from, takes no more messages from us.
async fn group_to_send_to(
    signal: &mut impl Signal,
    key: &[u8],
) -> Result<StoredGroup, SendFailure> {
    let stored = signal.group(key).await.ok_or(SendFailure::Permanent)?;
    if membership(&stored, &signal.own_ids()) != Some(Membership::Member) {
        return Err(SendFailure::Permanent);
    }
    Ok(stored)
}

/// Sends our edit to a peer, or to the group with this master key. The
/// edited message keeps its expiry: none is reported for the edit.
async fn send_edit(
    mut signal: impl Signal,
    events: Rc<impl Events>,
    key: Option<Vec<u8>>,
    chat: String,
    sent_at: u64,
    (target_sent_at, text, quote): (u64, String, Option<OutgoingQuote>),
) {
    let sent = async {
        match key {
            Some(key) => {
                let stored = group_to_send_to(&mut signal, &key).await?;
                let message = group_outgoing(&text, sent_at, &key, &stored, signal.profile_key());
                let edit = EditMessage {
                    target_sent_timestamp: Some(target_sent_at),
                    data_message: Some(as_reply(&signal, message, quote).await),
                };
                signal.send_edit_to_group(&key, edit, sent_at).await
            }
            None => {
                let peer = outgoing::recipient(&chat)?;
                let edit = outgoing::edit(&text, sent_at, target_sent_at, signal.profile_key());
                let data_message = match edit.data_message {
                    Some(message) => Some(as_reply(&signal, message, quote).await),
                    None => None,
                };
                let edit = EditMessage {
                    data_message,
                    ..edit
                };
                signal.send_edit(peer, edit, sent_at).await
            }
        }
    };
    report(&*events, &chat, sent_at, sent.await.map(|()| 0));
}

/// Sends our reaction to a peer, or to the group with this master key. It
/// is no line of its own: no expiry is reported for it.
async fn send_reaction(
    mut signal: impl Signal,
    events: Rc<impl Events>,
    key: Option<Vec<u8>>,
    chat: String,
    sent_at: u64,
    reaction: OwnReaction,
) {
    let sent = async {
        let reaction = OwnReaction {
            target_author: account_of(&signal, reaction.target_author.clone()),
            ..reaction
        };
        let message = own_reaction(&reaction, sent_at, signal.profile_key());
        match key {
            Some(key) => {
                let stored = group_to_send_to(&mut signal, &key).await?;
                let message = DataMessage {
                    body: None,
                    reaction: message.reaction,
                    ..group_outgoing("", sent_at, &key, &stored, signal.profile_key())
                };
                signal.send_to_group(&key, message, sent_at).await
            }
            None => {
                let peer = outgoing::recipient(&chat)?;
                signal.send(peer, message, sent_at).await
            }
        }
    };
    report(&*events, &chat, sent_at, sent.await.map(|()| 0));
}

async fn send_delete(
    mut signal: impl Signal,
    events: Rc<impl Events>,
    key: Option<Vec<u8>>,
    chat: String,
    sent_at: u64,
    target_sent_at: u64,
) {
    let sent = async {
        let delete = Some(Delete {
            target_sent_timestamp: Some(target_sent_at),
        });
        match key {
            Some(key) => {
                let stored = group_to_send_to(&mut signal, &key).await?;
                let message = DataMessage {
                    body: None,
                    delete,
                    ..group_outgoing("", sent_at, &key, &stored, signal.profile_key())
                };
                signal.send_to_group(&key, message, sent_at).await
            }
            None => {
                let peer = outgoing::recipient(&chat)?;
                let message = DataMessage {
                    delete,
                    timestamp: Some(sent_at),
                    profile_key: Some(signal.profile_key().to_vec()),
                    ..Default::default()
                };
                signal.send(peer, message, sent_at).await
            }
        }
    };
    let sent = sent.await;
    // Signal tells nothing once it took the delete: the history drops our
    // message now, and keeps it when the delete failed.
    if sent.is_ok() {
        events.deleted(&chat, target_sent_at);
    }
    report(&*events, &chat, sent_at, sent.map(|()| 0));
}

async fn send_to_group(
    mut signal: impl Signal,
    events: Rc<impl Events>,
    key: Option<Vec<u8>>,
    group: String,
    sent_at: u64,
    (text, quote): (String, Option<OutgoingQuote>),
) {
    let sent = async {
        let key = key.ok_or(SendFailure::Permanent)?;
        let stored = group_to_send_to(&mut signal, &key).await?;
        let message = as_reply(
            &signal,
            group_outgoing(&text, sent_at, &key, &stored, signal.profile_key()),
            quote,
        )
        .await;
        signal
            .send_to_group(&key, message, sent_at)
            .await
            .map(|()| stored.timer)
    };
    report(&*events, &group, sent_at, sent.await);
}

async fn send(
    mut signal: impl Signal,
    events: Rc<impl Events>,
    recipient: String,
    sent_at: u64,
    (text, quote): (String, Option<OutgoingQuote>),
) {
    let sent = async {
        let peer = outgoing::recipient(&recipient)?;
        let timer = signal.chat_timer(&peer).await.map_or(0, |(timer, _)| timer);
        let message = as_reply(
            &signal,
            outgoing::outgoing(&text, sent_at, signal.profile_key()),
            quote,
        )
        .await;
        signal.send(peer, message, sent_at).await.map(|()| timer)
    };
    report(&*events, &recipient, sent_at, sent.await);
}

/// The chat typing goes to: a stored group by its public identifier, or a
/// peer by ACI; none for anything else.
fn typing_chat(groups: &HashMap<String, Vec<u8>>, chat: &str) -> Option<Chat> {
    match groups.get(chat) {
        Some(key) => Some(Chat::Group(key.clone())),
        None => Uuid::parse_str(chat).ok().map(Chat::Peer),
    }
}
