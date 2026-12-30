use std::cell::{Cell, RefCell};
use std::rc::Rc;

use chrono::{TimeZone, Utc};
use futures_util::stream::{self, LocalBoxStream, StreamExt};
use presage::libsignal_service::Profile;
use presage::libsignal_service::content::{
    AttachmentPointer, Content, ContentBody, DataMessage, EditMessage, GroupContextV2, Metadata,
    ReceiptMessage, SyncMessage, TypingMessage,
};
use presage::libsignal_service::prelude::Uuid;
use presage::libsignal_service::profile_name::ProfileName;
use presage::libsignal_service::proto::data_message::{Delete, Quote, Reaction as ReactionProto};
use presage::libsignal_service::proto::receipt_message::Type;
use presage::libsignal_service::proto::sync_message::{Content as SyncContent, Read, Sent};
use presage::libsignal_service::protocol::{Aci, DeviceId, Pni, ServiceId};
use presage::libsignal_service::sender::AttachmentSpec;
use signal_backend::attachment::{Media, OutgoingFile};
use signal_backend::avatar::avatar_token;
use signal_backend::contact::Name;
use signal_backend::device::Device;
use signal_backend::group::{GroupInfo, Ids, MemberRole, Membership, StoredGroup, group_id};
use signal_backend::incoming::{Incoming, SavedFile};
use signal_backend::outgoing::SendFailure;
use signal_backend::quote::{IncomingQuote, OutgoingQuote};
use signal_backend::reaction::{OwnReaction, Reaction};
use signal_backend::receipt::Kind;
use signal_backend::session::{
    Arrival, Chat, Command, Events, Failure, Opener, Signal, backoff, run,
};
use signal_backend::timer::TimerChange;
use signal_backend::typing::Typing;
use tokio::sync::mpsc;

const OUR_KEY: [u8; 32] = [9; 32];
const OUR_PNI: &str = "PNI:1a2b3c4d-5e6f-4a7b-8c9d-0e1f2a3b4c5d";
const PEER: &str = "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a";
const ME: &str = "5e6f7a8b-9c0d-4e1f-a2b3-c4d5e6f7a8b9";
// Our number and a peer's, in Ofcom's range for drama.
const OUR_NUMBER: &str = "+447700900456";
const PEER_NUMBER: &str = "+447700900123";

fn pni(id: &str) -> ServiceId {
    ServiceId::parse_from_service_id_string(id).unwrap()
}

fn aci(uuid: &str) -> ServiceId {
    ServiceId::Aci(Aci::from(Uuid::parse_str(uuid).unwrap()))
}

fn from_peer(sent_at: u64, body: ContentBody) -> Content {
    Content {
        metadata: Metadata {
            sender: aci(PEER),
            destination: aci(ME),
            sender_device: DeviceId::new(1).unwrap(),
            pni_verified: None,
            client_timestamp: Utc.timestamp_millis_opt(sent_at as i64).unwrap(),
            server_timestamp: Utc.timestamp_millis_opt(sent_at as i64).unwrap(),
            needs_receipt: true,
            unidentified_sender: true,
            was_plaintext: false,
            server_guid: None,
        },
        body,
    }
}

/// A text message from PEER, sent at `sent_at`.
fn text_from_peer(text: &str, sent_at: u64) -> Content {
    from_peer(
        sent_at,
        ContentBody::DataMessage(DataMessage {
            body: Some(text.into()),
            timestamp: Some(sent_at),
            ..Default::default()
        }),
    )
}

const GROUP_KEY: [u8; 32] = [7; 32];

/// A text message from PEER to the group, sent at `sent_at`.
fn text_in_group(text: &str, sent_at: u64) -> Content {
    from_peer(
        sent_at,
        ContentBody::DataMessage(DataMessage {
            body: Some(text.into()),
            timestamp: Some(sent_at),
            group_v2: Some(GroupContextV2 {
                master_key: Some(GROUP_KEY.to_vec()),
                ..Default::default()
            }),
            ..Default::default()
        }),
    )
}

/// A group update from PEER, without text, as a rename sends it.
fn update_in_group(sent_at: u64) -> Content {
    from_peer(
        sent_at,
        ContentBody::DataMessage(DataMessage {
            timestamp: Some(sent_at),
            group_v2: Some(GroupContextV2 {
                master_key: Some(GROUP_KEY.to_vec()),
                revision: Some(5),
                ..Default::default()
            }),
            ..Default::default()
        }),
    )
}

/// PEER's receipt for our messages sent at `sent_at`.
fn receipt_from_peer(kind: Type, sent_at: &[u64]) -> Content {
    from_peer(
        1_700_000_009_000,
        ContentBody::ReceiptMessage(ReceiptMessage {
            r#type: Some(kind.into()),
            timestamp: sent_at.to_vec(),
        }),
    )
}

#[derive(Debug, PartialEq, Eq)]
enum Seen {
    Connected,
    Failed(Failure),
    Message(Incoming),
    SendFailed(String, u64, SendFailure),
    Receipt(String, u64, Kind),
    Named(String, Name),
    /// Peer, picture token, picture.
    Avatar(String, String, Vec<u8>),
    GroupPicture(String, String, Vec<u8>),
    Listed(Vec<String>),
    Titled(String, String),
    Groups(Vec<GroupInfo>),
    Expiring(String, u64, u32),
    TimerChanged(TimerChange),
    Edited(String, u64, String),
    EditedElsewhere(String, Option<String>, u64, String),
    Deleted(String, u64),
    Reacted(Reaction),
    /// Numbers found on Signal, with their ACIs.
    Discovered(Vec<(String, String)>),
    /// Linked IDs, with the chats they are kept under.
    Linked(Vec<(String, String)>),
    /// What an edited reply quotes, handed over after its edit.
    EditQuoted(IncomingQuote),
    Devices(Vec<Device>),
    DeviceLinked(bool),
    /// Our message sent on another of our devices.
    SentElsewhere(Incoming),
    /// A message read on another of our devices: its author and sent at.
    ReadElsewhere(String, u64),
    /// Our reaction made on another of our devices.
    ReactedElsewhere(Reaction),
    Typing(Typing),
    /// A line for the CM's log.
    Note(String),
}

#[derive(Clone, Default)]
struct Recorder(Rc<RefCell<Vec<Seen>>>);

impl Recorder {
    fn seen(&self) -> Vec<Seen> {
        self.0.take()
    }
}

impl Events for Recorder {
    fn connected(&self) {
        self.0.borrow_mut().push(Seen::Connected);
    }
    fn failed(&self, failure: Failure) {
        self.0.borrow_mut().push(Seen::Failed(failure));
    }
    fn message_received(&self, message: &Incoming) {
        self.0.borrow_mut().push(Seen::Message(Incoming {
            sender: message.sender.clone(),
            group: message.group.clone(),
            sent_at: message.sent_at,
            text: message.text.clone(),
            expire_timer: message.expire_timer,
            files: message.files.clone(),
            quote: message.quote.clone(),
        }));
    }
    fn send_failed(&self, recipient: &str, sent_at: u64, failure: SendFailure) {
        self.0
            .borrow_mut()
            .push(Seen::SendFailed(recipient.into(), sent_at, failure));
    }
    fn receipt(&self, peer: &str, sent_at: u64, kind: Kind) {
        self.0
            .borrow_mut()
            .push(Seen::Receipt(peer.into(), sent_at, kind));
    }
    fn group_picture(&self, group: &str, token: &str, picture: &[u8]) {
        self.0.borrow_mut().push(Seen::GroupPicture(
            group.into(),
            token.into(),
            picture.to_vec(),
        ));
    }

    fn avatar(&self, peer: &str, token: &str, picture: &[u8]) {
        self.0
            .borrow_mut()
            .push(Seen::Avatar(peer.into(), token.into(), picture.to_vec()));
    }
    fn named(&self, peer: &str, name: &Name) {
        self.0
            .borrow_mut()
            .push(Seen::Named(peer.into(), name.clone()));
    }
    fn listed(&self, peers: &[String]) {
        self.0.borrow_mut().push(Seen::Listed(peers.to_vec()));
    }
    fn titled(&self, group: &str, title: &str) {
        self.0
            .borrow_mut()
            .push(Seen::Titled(group.into(), title.into()));
    }
    fn groups(&self, groups: &[GroupInfo]) {
        self.0.borrow_mut().push(Seen::Groups(groups.to_vec()));
    }
    fn timer_changed(&self, change: &TimerChange) {
        self.0.borrow_mut().push(Seen::TimerChanged(change.clone()));
    }
    fn edited(&self, message: &Incoming) {
        self.0.borrow_mut().push(Seen::Edited(
            message.sender.clone(),
            message.sent_at,
            message.text.clone(),
        ));
        if let Some(quote) = &message.quote {
            self.0.borrow_mut().push(Seen::EditQuoted(quote.clone()));
        }
    }
    fn reacted(&self, reaction: &Reaction) {
        self.0.borrow_mut().push(Seen::Reacted(Reaction {
            sender: reaction.sender.clone(),
            group: reaction.group.clone(),
            sent_at: reaction.sent_at,
            emoji: reaction.emoji.clone(),
            target_author: reaction.target_author.clone(),
            target_sent_at: reaction.target_sent_at,
            expire_timer: reaction.expire_timer,
        }));
    }
    fn deleted(&self, sender: &str, sent_at: u64) {
        self.0
            .borrow_mut()
            .push(Seen::Deleted(sender.into(), sent_at));
    }
    fn discovered(&self, found: &[(String, String)]) {
        self.0.borrow_mut().push(Seen::Discovered(found.to_vec()));
    }
    fn linked(&self, chats: &[(String, String)]) {
        self.0.borrow_mut().push(Seen::Linked(chats.to_vec()));
    }
    fn edited_elsewhere(&self, message: &Incoming) {
        self.0.borrow_mut().push(Seen::EditedElsewhere(
            message.sender.clone(),
            message.group.clone(),
            message.sent_at,
            message.text.clone(),
        ));
    }
    fn sent_elsewhere(&self, message: &Incoming) {
        self.0.borrow_mut().push(Seen::SentElsewhere(Incoming {
            sender: message.sender.clone(),
            group: message.group.clone(),
            sent_at: message.sent_at,
            text: message.text.clone(),
            expire_timer: message.expire_timer,
            files: message.files.clone(),
            quote: message.quote.clone(),
        }));
    }
    fn typing(&self, typing: &Typing) {
        self.0.borrow_mut().push(Seen::Typing(typing.clone()));
    }
    fn note(&self, line: &str) {
        self.0.borrow_mut().push(Seen::Note(line.into()));
    }
    fn reacted_elsewhere(&self, reaction: &Reaction) {
        self.0
            .borrow_mut()
            .push(Seen::ReactedElsewhere(reaction.clone()));
    }
    fn read_elsewhere(&self, author: &str, sent_at: u64) {
        self.0
            .borrow_mut()
            .push(Seen::ReadElsewhere(author.into(), sent_at));
    }
    fn devices(&self, devices: &[Device]) {
        self.0.borrow_mut().push(Seen::Devices(devices.to_vec()));
    }
    fn device_linked(&self, linked: bool) {
        self.0.borrow_mut().push(Seen::DeviceLinked(linked));
    }
    fn expiring(&self, chat: &str, sent_at: u64, timer: u32) {
        self.0
            .borrow_mut()
            .push(Seen::Expiring(chat.into(), sent_at, timer));
    }
}

/// A group's master key, and the invited identity whose invitation was
/// answered.
type Answer = (Vec<u8>, String);

/// A message sent to the group with a master key, at a time.
type GroupSend = (Vec<u8>, DataMessage, u64);
/// An edit sent: to a peer, or a group's master key; and when.
type EditSend = (Result<ServiceId, Vec<u8>>, EditMessage, u64);

/// A registered account whose messages and sends the test scripts.
#[derive(Clone, Default)]
struct FakeSignal {
    arriving: Vec<Content>,
    /// Whether the connection drops after the arriving messages, how often
    /// the message stream was opened, and how reopening it fails.
    drops: bool,
    opens: Rc<Cell<usize>>,
    reopen_fails: Option<Failure>,
    chat_timer: Option<(u32, u32)>,
    send_fails: Option<SendFailure>,
    /// Set once the session drops the message stream.
    closed: Rc<Cell<bool>>,
    sent: Rc<RefCell<Vec<(ServiceId, DataMessage, u64)>>>,
    /// Our edits sent: to a peer, or a group's master key.
    edits: Rc<RefCell<Vec<EditSend>>>,
    acknowledged: Rc<RefCell<Vec<(ServiceId, u64)>>>,
    read: Rc<RefCell<Vec<(ServiceId, u64)>>>,
    /// Our typing sent: to whom, and whether started.
    typed: Rc<RefCell<Vec<(Chat, bool)>>>,
    /// Every peer's profile.
    profile: Option<Rc<Profile>>,
    /// The peers' profile picture.
    picture: Option<Vec<u8>>,
    group_picture: Option<Vec<u8>>,
    /// The pictures the group has, fetch by fetch, before `group_picture`.
    group_pictures: Rc<RefCell<Vec<Option<Vec<u8>>>>>,
    /// The peers in the store.
    contacts: Vec<Uuid>,
    /// The name the store keeps for every peer.
    stored_name: Option<String>,
    /// What downloading any attachment gives.
    attachment: Option<Vec<u8>>,
    /// The content types uploaded, and how uploading fails.
    uploaded_types: Rc<RefCell<Vec<String>>>,
    upload_fails: Option<SendFailure>,
    /// Our own profile, and the names uploaded.
    own_profile: Option<Rc<Profile>>,
    uploaded: Rc<RefCell<Vec<Name>>>,
    /// Every group as stored, the master keys asked for, the stored groups'
    /// master keys, and what was sent to groups.
    group: Option<StoredGroup>,
    looked_up: Rc<RefCell<Vec<Vec<u8>>>>,
    group_keys: Vec<Vec<u8>>,
    group_sent: Rc<RefCell<Vec<GroupSend>>>,
    /// The group's title after a rename.
    renamed: Option<String>,
    /// Invitations accepted, and declined with the invitee.
    accepted: Rc<RefCell<Vec<Answer>>>,
    declined: Rc<RefCell<Vec<Answer>>>,
    /// Messages deleted from the store, by chat and timestamp.
    forgotten: Rc<RefCell<Vec<(Chat, u64)>>>,
    /// Messages in the store: by their author's ACI and when they were sent.
    stored: Vec<(String, u64, DataMessage)>,
    /// The numbers on Signal with their accounts, and the numbers asked for.
    on_signal: Vec<(String, ServiceId)>,
    discovering: Rc<RefCell<Vec<String>>>,
    discovery_fails: bool,
    /// A lookup with known profile keys never answers.
    relookup_hangs: bool,
    /// A number Signal gives as its account to a lookup holding the
    /// account's profile key.
    revealed: Option<(String, ServiceId, [u8; 32])>,
    /// The profile key the Storage Service holds for the revealed account,
    /// read only once some lookup was made; set once stored.
    storage_key: Option<[u8; 32]>,
    stored_key: Rc<Cell<Option<[u8; 32]>>>,
    /// How often the Storage Service's contacts were read.
    storage_reads: Rc<Cell<usize>>,
    /// Messages arriving once the first lookup is done.
    after_lookup: Vec<Content>,
    lookup_done: Rc<tokio::sync::Notify>,
    /// How long after connecting the arriving messages come.
    arrive_after: Option<std::time::Duration>,
    /// How long a peer's profile takes to come.
    profile_after: Option<std::time::Duration>,
    /// How often the Storage Service was synced.
    storage_synced: Rc<Cell<usize>>,
    /// The devices on the account, the links followed, how linking fails,
    /// and the devices unlinked.
    devices: Vec<Device>,
    linking: Rc<RefCell<Vec<String>>>,
    link_fails: bool,
    unlinked: Rc<RefCell<Vec<u32>>>,
    /// This device is linked to Signal on another phone; how often it asked
    /// that phone for its contacts, and the contacts its answer stores.
    linked_device: bool,
    contacts_requested: Rc<Cell<usize>>,
    synced_contacts: Option<Vec<Uuid>>,
    /// Set once the synced contacts are stored.
    contacts_synced: Rc<Cell<bool>>,
}

impl Signal for FakeSignal {
    fn is_linked_device(&self) -> bool {
        self.linked_device
    }

    async fn contacts_from_storage(&mut self) -> Result<usize, Failure> {
        self.storage_reads.set(self.storage_reads.get() + 1);
        let Some(key) = self.storage_key else {
            return Ok(0);
        };
        while self.discovering.borrow().is_empty() {
            tokio::task::yield_now().await;
        }
        self.stored_key.set(Some(key));
        Ok(1)
    }

    async fn request_contacts(&mut self) -> Result<(), Failure> {
        self.contacts_requested
            .set(self.contacts_requested.get() + 1);
        Ok(())
    }

    async fn messages(&mut self) -> Result<LocalBoxStream<'static, Arrival>, Failure> {
        self.opens.set(self.opens.get() + 1);
        // Reopening after a drop: it fails, or stays open with nothing new.
        if self.opens.get() > 1 {
            if let Some(failure) = self.reopen_fails {
                return Err(failure);
            }
            return Ok(stream::pending().boxed_local());
        }
        // An open connection: nothing arrives until the test says so.
        let synced = self.contacts_synced.clone();
        let sends_contacts = self.synced_contacts.is_some();
        let arriving = stream::iter(self.arriving.clone());
        let arriving = match self.arrive_after {
            Some(wait) => stream::once(tokio::time::sleep(wait))
                .flat_map(move |()| arriving.clone())
                .boxed_local(),
            None => arriving.boxed_local(),
        }
        .map(|content| Arrival::Content(Box::new(content)))
        .chain(stream::iter(sends_contacts.then_some(())).map(move |()| {
            synced.set(true);
            Arrival::Contacts {
                saved: Some(1),
                complete: true,
            }
        }));
        let lookup_done = self.lookup_done.clone();
        let after_lookup = self.after_lookup.clone();
        let later = stream::once(async move { lookup_done.notified().await })
            .flat_map(move |()| stream::iter(after_lookup.clone()))
            .map(|content| Arrival::Content(Box::new(content)));
        let messages = if self.drops {
            arriving.boxed_local()
        } else {
            arriving.chain(later).chain(stream::pending()).boxed_local()
        };
        let closed = Closed(self.closed.clone());
        Ok(messages
            .map(move |content| {
                let _ = &closed;
                content
            })
            .boxed_local())
    }

    async fn chat_timer(&self, _peer: &ServiceId) -> Option<(u32, u32)> {
        self.chat_timer
    }

    async fn send(
        &mut self,
        peer: ServiceId,
        message: DataMessage,
        sent_at: u64,
    ) -> Result<(), SendFailure> {
        if let Some(failure) = self.send_fails {
            return Err(failure);
        }
        self.sent.borrow_mut().push((peer, message, sent_at));
        Ok(())
    }

    async fn send_edit(
        &mut self,
        peer: ServiceId,
        edit: EditMessage,
        sent_at: u64,
    ) -> Result<(), SendFailure> {
        if let Some(failure) = self.send_fails {
            return Err(failure);
        }
        self.edits.borrow_mut().push((Ok(peer), edit, sent_at));
        Ok(())
    }

    async fn send_edit_to_group(
        &mut self,
        master_key: &[u8],
        edit: EditMessage,
        sent_at: u64,
    ) -> Result<(), SendFailure> {
        if let Some(failure) = self.send_fails {
            return Err(failure);
        }
        self.edits
            .borrow_mut()
            .push((Err(master_key.to_vec()), edit, sent_at));
        Ok(())
    }

    async fn mark_read(&mut self, peer: ServiceId, sent_at: u64) -> Result<(), SendFailure> {
        self.read.borrow_mut().push((peer, sent_at));
        Ok(())
    }

    async fn send_typing(&mut self, to: Chat, started: bool) -> String {
        self.typed.borrow_mut().push((to, started));
        "typing sent".into()
    }

    async fn acknowledge(&mut self, peer: ServiceId, sent_at: u64) -> Result<(), SendFailure> {
        self.acknowledged.borrow_mut().push((peer, sent_at));
        Ok(())
    }

    async fn profile(&mut self, _peer: &ServiceId) -> Option<Profile> {
        if let Some(wait) = self.profile_after {
            tokio::time::sleep(wait).await;
        }
        self.profile.as_deref().cloned()
    }

    async fn stored_name(&self, _peer: &ServiceId) -> Option<String> {
        self.stored_name.clone()
    }

    async fn avatar(&mut self, _peer: &ServiceId) -> Option<Vec<u8>> {
        self.picture.clone()
    }

    async fn group_picture(&mut self, _master_key: &[u8]) -> Option<Vec<u8>> {
        let mut pictures = self.group_pictures.borrow_mut();
        if pictures.is_empty() {
            self.group_picture.clone()
        } else {
            pictures.remove(0)
        }
    }

    fn profile_key(&self) -> [u8; 32] {
        OUR_KEY
    }

    async fn download(&mut self, _attachment: &AttachmentPointer) -> Option<Vec<u8>> {
        self.attachment.clone()
    }

    async fn upload(
        &mut self,
        files: Vec<(AttachmentSpec, Vec<u8>)>,
    ) -> Result<Vec<AttachmentPointer>, SendFailure> {
        if let Some(failure) = self.upload_fails {
            return Err(failure);
        }
        Ok(files
            .into_iter()
            .map(|(spec, _)| {
                self.uploaded_types
                    .borrow_mut()
                    .push(spec.content_type.clone());
                AttachmentPointer {
                    content_type: Some(spec.content_type),
                    ..Default::default()
                }
            })
            .collect())
    }

    async fn own_profile(&mut self) -> Option<Profile> {
        self.own_profile.as_deref().cloned()
    }

    async fn upload_profile(&mut self, name: &Name) -> Result<(), Failure> {
        self.uploaded.borrow_mut().push(name.clone());
        Ok(())
    }

    async fn sync_storage(&mut self) -> Result<(), Failure> {
        self.storage_synced.set(self.storage_synced.get() + 1);
        Ok(())
    }

    async fn contacts(&self) -> Vec<Uuid> {
        match &self.synced_contacts {
            Some(synced) if self.contacts_synced.get() => synced.clone(),
            _ => self.contacts.clone(),
        }
    }

    async fn group(&self, master_key: &[u8]) -> Option<StoredGroup> {
        self.looked_up.borrow_mut().push(master_key.to_vec());
        // A rename takes effect from the second lookup.
        match (&self.renamed, self.looked_up.borrow().len()) {
            (Some(title), 2..) => self.group.clone().map(|group| StoredGroup {
                title: title.clone(),
                ..group
            }),
            _ => self.group.clone(),
        }
    }

    async fn group_keys(&self) -> Vec<Vec<u8>> {
        self.group_keys.clone()
    }

    fn own_ids(&self) -> Ids {
        Ids {
            aci: ME.into(),
            pni: OUR_PNI.into(),
        }
    }

    fn own_number(&self) -> String {
        OUR_NUMBER.into()
    }

    async fn discover(
        &mut self,
        numbers: Vec<String>,
        known: Vec<(Aci, [u8; 32])>,
    ) -> Option<Vec<(String, ServiceId)>> {
        self.discovering
            .borrow_mut()
            .extend(numbers.iter().cloned());
        self.lookup_done.notify_one();
        if self.relookup_hangs && !known.is_empty() {
            std::future::pending::<()>().await;
        }
        if self.discovery_fails {
            return None;
        }
        let revealed = |number: &String| {
            let (at, account, key) = self.revealed.as_ref()?;
            let ServiceId::Aci(aci) = account else {
                return None;
            };
            let held = known.contains(&(*aci, *key)) || self.stored_key.get() == Some(*key);
            (at == number && held).then_some(*account)
        };
        Some(
            self.on_signal
                .iter()
                .filter(|(number, _)| numbers.contains(number))
                .map(|(number, id)| (number.clone(), revealed(number).unwrap_or(*id)))
                .collect(),
        )
    }

    async fn forget(&mut self, chat: Chat, sent_at: u64) {
        self.forgotten.borrow_mut().push((chat, sent_at));
    }

    async fn message_by(&self, author: &str, sent_at: u64) -> Option<DataMessage> {
        self.stored
            .iter()
            .find(|(by, at, _)| by == author && *at == sent_at)
            .map(|(_, _, message)| message.clone())
    }

    async fn accept_invitation(&mut self, master_key: &[u8], invitee: &str) -> Result<(), Failure> {
        self.accepted
            .borrow_mut()
            .push((master_key.to_vec(), invitee.into()));
        Ok(())
    }

    async fn decline_invitation(
        &mut self,
        master_key: &[u8],
        invitee: &str,
    ) -> Result<(), Failure> {
        self.declined
            .borrow_mut()
            .push((master_key.to_vec(), invitee.into()));
        Ok(())
    }

    async fn devices(&self) -> Result<Vec<Device>, Failure> {
        Ok(self.devices.clone())
    }

    async fn link_device(&mut self, url: url::Url) -> Result<(), Failure> {
        self.linking.borrow_mut().push(url.to_string());
        if self.link_fails {
            return Err(Failure::Unreachable);
        }
        Ok(())
    }

    async fn unlink_device(&mut self, id: u32) -> Result<(), Failure> {
        self.unlinked.borrow_mut().push(id);
        Ok(())
    }

    async fn send_to_group(
        &mut self,
        master_key: &[u8],
        message: DataMessage,
        sent_at: u64,
    ) -> Result<(), SendFailure> {
        if let Some(failure) = self.send_fails {
            return Err(failure);
        }
        self.group_sent
            .borrow_mut()
            .push((master_key.to_vec(), message, sent_at));
        Ok(())
    }
}

struct Closed(Rc<Cell<bool>>);

impl Drop for Closed {
    fn drop(&mut self) {
        self.0.set(true);
    }
}

// A test fake, built a few times per test: its size does not matter.
#[allow(clippy::large_enum_variant)]
enum FakeOpener {
    Fails(Failure),
    Opens(FakeSignal),
}

impl Opener for FakeOpener {
    type Signal = FakeSignal;

    async fn open(&self) -> Result<FakeSignal, Failure> {
        match self {
            FakeOpener::Fails(failure) => Err(*failure),
            FakeOpener::Opens(signal) => Ok(signal.clone()),
        }
    }
}

async fn settle() {
    for _ in 0..20 {
        tokio::task::yield_now().await;
    }
}

/// Runs the session for `commands`, letting it settle after each, then ends it.
fn session(opener: FakeOpener, commands: Vec<Command>) -> Vec<Seen> {
    session_saving_to(opener, commands, None)
}

/// As session(), saving attachments under `home`.
fn session_saving_to(
    opener: FakeOpener,
    commands: Vec<Command>,
    home: Option<std::path::PathBuf>,
) -> Vec<Seen> {
    session_with(opener, commands, home.map(Media::Gallery), None)
}

/// As session(), keeping attachments in `dir` only to go with their message.
fn session_keeping_privately(
    opener: FakeOpener,
    commands: Vec<Command>,
    dir: &std::path::Path,
) -> Vec<Seen> {
    session_with(
        opener,
        commands,
        Some(Media::Private(dir.to_path_buf())),
        None,
    )
}

/// As session(), keeping the chats linked to accounts in `links`.
fn session_linking(
    opener: FakeOpener,
    commands: Vec<Command>,
    links: &std::path::Path,
) -> Vec<Seen> {
    session_with(opener, commands, None, Some(links.to_path_buf()))
}

fn session_with(
    opener: FakeOpener,
    commands: Vec<Command>,
    media: Option<Media>,
    links: Option<std::path::PathBuf>,
) -> Vec<Seen> {
    session_on(false, opener, commands, media, links)
}

/// A runtime whose clock, when `paused`, jumps ahead whenever all is waiting.
fn runtime(paused: bool) -> tokio::runtime::Runtime {
    tokio::runtime::Builder::new_current_thread()
        .enable_all()
        .start_paused(paused)
        .build()
        .unwrap()
}

/// With a `paused` clock, a minute passes before the session ends.
fn session_on(
    paused: bool,
    opener: FakeOpener,
    commands: Vec<Command>,
    media: Option<Media>,
    links: Option<std::path::PathBuf>,
) -> Vec<Seen> {
    let events = Recorder::default();
    let local = tokio::task::LocalSet::new();
    let (sender, receiver) = mpsc::unbounded_channel();
    let session = local.spawn_local(run(opener, events.clone(), receiver, media, links));
    let runtime = runtime(paused);
    local.block_on(&runtime, async {
        for command in commands {
            sender.send(command).unwrap();
            settle().await;
        }
        if paused {
            tokio::time::sleep(std::time::Duration::from_secs(60)).await;
        }
        drop(sender);
        session.await.unwrap();
    });
    events.seen()
}

#[test]
fn start_reports_an_account_that_cannot_be_opened() {
    assert_eq!(
        session(
            FakeOpener::Fails(Failure::NotRegistered),
            vec![Command::Start]
        ),
        vec![Seen::Failed(Failure::NotRegistered)]
    );
}

#[test]
fn start_reports_connected_once_messages_flow() {
    assert_eq!(
        session(
            FakeOpener::Opens(FakeSignal::default()),
            vec![Command::Start]
        ),
        vec![Seen::Connected, Seen::Listed(vec![])]
    );
}

#[test]
fn arriving_messages_reach_telepathy_signal() {
    let signal = FakeSignal {
        arriving: vec![text_from_peer("hello", 1_700_000_000_001)],
        ..Default::default()
    };

    assert_eq!(
        session(FakeOpener::Opens(signal), vec![Command::Start]),
        vec![
            Seen::Connected,
            Seen::Listed(vec![]),
            Seen::Message(Incoming {
                sender: PEER.into(),
                group: None,
                sent_at: 1_700_000_000_001,
                text: "hello".into(),
                expire_timer: 0,
                files: Vec::new(),
                quote: None,
            }),
        ]
    );
}

fn ada() -> Profile {
    Profile {
        name: Some(ProfileName {
            given_name: "Ada".into(),
            family_name: Some("Lovelace".into()),
        }),
        ..Default::default()
    }
}

fn ada_name() -> Name {
    Name {
        given: "Ada".into(),
        family: Some("Lovelace".into()),
    }
}

#[test]
fn peers_who_write_are_named_once() {
    let signal = FakeSignal {
        arriving: vec![
            text_from_peer("hello", 1_700_000_000_001),
            text_from_peer("again", 1_700_000_000_002),
        ],
        profile: Some(Rc::new(ada())),
        ..Default::default()
    };

    let seen = session(FakeOpener::Opens(signal), vec![Command::Start]);

    let named: Vec<_> = seen
        .iter()
        .filter(|seen| matches!(seen, Seen::Named(..)))
        .collect();
    assert_eq!(named, vec![&Seen::Named(PEER.into(), ada_name())]);
}

// A group's page names its members, also those who never wrote.
#[test]
fn members_of_a_listed_group_are_named() {
    let signal = FakeSignal {
        group: Some(StoredGroup {
            members: vec![ME.into(), PEER.into()],
            ..book_club()
        }),
        group_keys: vec![GROUP_KEY.to_vec()],
        profile: Some(Rc::new(ada())),
        ..Default::default()
    };

    let seen = session(
        FakeOpener::Opens(signal),
        vec![Command::Start, Command::ListGroups],
    );

    assert!(seen.contains(&Seen::Named(PEER.into(), ada_name())));
}

// Each connection names a peer once, however often their group is listed.
#[test]
fn members_are_named_once() {
    let signal = FakeSignal {
        group: Some(StoredGroup {
            members: vec![ME.into(), PEER.into()],
            ..book_club()
        }),
        group_keys: vec![GROUP_KEY.to_vec()],
        profile: Some(Rc::new(ada())),
        ..Default::default()
    };

    let seen = session(
        FakeOpener::Opens(signal),
        vec![Command::Start, Command::ListGroups, Command::ListGroups],
    );

    let named: Vec<_> = seen
        .iter()
        .filter(|seen| matches!(seen, Seen::Named(..)))
        .collect();
    assert_eq!(named, vec![&Seen::Named(PEER.into(), ada_name())]);
}

// Messages shows a group sender's name under their line: the first line
// waits for the name.
#[test]
fn a_peers_first_message_comes_after_their_name() {
    let signal = FakeSignal {
        arriving: vec![text_from_peer("hello", 1_700_000_000_001)],
        profile: Some(Rc::new(ada())),
        ..Default::default()
    };

    let seen = session(FakeOpener::Opens(signal), vec![Command::Start]);

    let order: Vec<_> = seen
        .iter()
        .filter(|seen| matches!(seen, Seen::Named(..) | Seen::Message(..)))
        .map(|seen| matches!(seen, Seen::Named(..)))
        .collect();
    assert_eq!(order, vec![true, false]);
}

// A slow profile names its peer later, without holding their line.
#[test]
fn a_slow_name_does_not_hold_the_first_message() {
    let signal = FakeSignal {
        arriving: vec![text_from_peer("hello", 1_700_000_000_001)],
        profile: Some(Rc::new(ada())),
        profile_after: Some(std::time::Duration::from_secs(30)),
        ..Default::default()
    };

    let seen = session_on(
        true,
        FakeOpener::Opens(signal),
        vec![Command::Start],
        None,
        None,
    );

    let order: Vec<_> = seen
        .iter()
        .filter(|seen| matches!(seen, Seen::Named(..) | Seen::Message(..)))
        .map(|seen| matches!(seen, Seen::Named(..)))
        .collect();
    assert_eq!(order, vec![false, true]);
}

// People shows the peer's profile picture, named by its token.
#[test]
fn a_named_peer_with_a_picture_gets_it() {
    let signal = FakeSignal {
        contacts: vec![Uuid::parse_str(PEER).unwrap()],
        profile: Some(Rc::new(ada())),
        picture: Some(b"jpeg".to_vec()),
        ..Default::default()
    };

    assert_eq!(
        session(FakeOpener::Opens(signal), vec![Command::Start]),
        vec![
            Seen::Connected,
            Seen::Listed(vec![PEER.into()]),
            Seen::Named(PEER.into(), ada_name()),
            Seen::Avatar(PEER.into(), avatar_token(b"jpeg"), b"jpeg".to_vec()),
        ]
    );
}

// Without a profile to read (no profile key), a stored peer goes by the
// name the store keeps for them, as Signal's apps name them.
#[test]
fn a_stored_peer_without_a_profile_is_named_by_their_stored_name() {
    let signal = FakeSignal {
        contacts: vec![Uuid::parse_str(PEER).unwrap()],
        stored_name: Some("Ada Lovelace".into()),
        ..Default::default()
    };

    assert!(
        session(FakeOpener::Opens(signal), vec![Command::Start]).contains(&Seen::Named(
            PEER.into(),
            Name {
                given: "Ada Lovelace".into(),
                family: None,
            }
        ))
    );
}

#[test]
fn connecting_lists_and_names_the_stored_peers() {
    let signal = FakeSignal {
        contacts: vec![Uuid::parse_str(PEER).unwrap()],
        profile: Some(Rc::new(ada())),
        ..Default::default()
    };

    assert_eq!(
        session(FakeOpener::Opens(signal), vec![Command::Start]),
        vec![
            Seen::Connected,
            Seen::Listed(vec![PEER.into()]),
            Seen::Named(PEER.into(), ada_name()),
        ]
    );
}

#[test]
fn a_renamed_group_is_titled_again() {
    let signal = FakeSignal {
        arriving: vec![
            text_in_group("hello", 1_700_000_000_001),
            update_in_group(1_700_000_000_002),
        ],
        group: Some(book_club()),
        renamed: Some("Readers".into()),
        ..Default::default()
    };

    let seen = session(FakeOpener::Opens(signal), vec![Command::Start]);

    let group = group_id(&GROUP_KEY).unwrap();
    let titled: Vec<_> = seen
        .iter()
        .filter(|seen| matches!(seen, Seen::Titled(..)))
        .collect();
    assert_eq!(
        titled,
        vec![
            &Seen::Titled(group.clone(), "Book club".into()),
            &Seen::Titled(group, "Readers".into()),
        ]
    );
}

// The account page follows the groups as they change.
#[test]
fn a_group_update_reports_the_groups() {
    let signal = FakeSignal {
        arriving: vec![update_in_group(1_700_000_000_002)],
        group: Some(book_club()),
        group_keys: vec![GROUP_KEY.to_vec()],
        ..Default::default()
    };

    let seen = session(FakeOpener::Opens(signal), vec![Command::Start]);

    assert!(seen.contains(&Seen::Groups(vec![book_club_info(Membership::Member)])));
}

#[test]
fn groups_are_titled_once_from_the_store() {
    let signal = FakeSignal {
        arriving: vec![
            text_in_group("hello", 1_700_000_000_001),
            text_in_group("again", 1_700_000_000_002),
        ],
        group: Some(StoredGroup {
            title: " Book club ".into(),
            description: String::new(),
            revision: 0,
            timer: 0,
            members: vec![],
            invited: vec![],
            roles: vec![],
        }),
        ..Default::default()
    };

    let seen = session(FakeOpener::Opens(signal.clone()), vec![Command::Start]);

    let group = group_id(&GROUP_KEY).unwrap();
    let titled: Vec<_> = seen
        .iter()
        .filter(|seen| matches!(seen, Seen::Titled(..)))
        .collect();
    assert_eq!(titled, vec![&Seen::Titled(group, "Book club".into())]);
    // Every group message checks the stored title for a rename.
    assert_eq!(*signal.looked_up.borrow(), vec![GROUP_KEY.to_vec(); 2]);
}

fn set_profile_name(display_name: &str) -> Command {
    Command::SetProfileName {
        display_name: display_name.into(),
        account: "+358401234567".into(),
    }
}

fn named_ada() -> Name {
    Name {
        given: "Ada Lovelace".into(),
        family: None,
    }
}

#[test]
fn our_profile_name_is_uploaded_once_connected() {
    let signal = FakeSignal::default();

    session(
        FakeOpener::Opens(signal.clone()),
        vec![set_profile_name("Ada Lovelace"), Command::Start],
    );

    assert_eq!(*signal.uploaded.borrow(), vec![named_ada()]);
}

#[test]
fn a_profile_name_set_while_connected_is_uploaded() {
    let signal = FakeSignal::default();

    session(
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start, set_profile_name("Ada Lovelace")],
    );

    assert_eq!(*signal.uploaded.borrow(), vec![named_ada()]);
}

#[test]
fn an_unchanged_profile_name_is_not_uploaded_again() {
    let signal = FakeSignal {
        own_profile: Some(Rc::new(Profile {
            name: Some(ProfileName {
                given_name: "Ada Lovelace".into(),
                family_name: None,
            }),
            ..Default::default()
        })),
        ..Default::default()
    };

    session(
        FakeOpener::Opens(signal.clone()),
        vec![set_profile_name("Ada Lovelace"), Command::Start],
    );

    assert!(signal.uploaded.borrow().is_empty());
}

#[test]
fn a_display_name_that_is_the_number_is_not_uploaded() {
    let signal = FakeSignal::default();

    session(
        FakeOpener::Opens(signal.clone()),
        vec![set_profile_name("+358401234567"), Command::Start],
    );

    assert!(signal.uploaded.borrow().is_empty());
}

fn book_club() -> StoredGroup {
    StoredGroup {
        title: "Book club".into(),
        description: String::new(),
        revision: 4,
        timer: 0,
        members: vec![ME.into()],
        invited: vec![],
        roles: vec![],
    }
}

fn send_to_group(text: &str, sent_at: u64) -> Command {
    Command::SendToGroup {
        group: group_id(&GROUP_KEY).unwrap(),
        sent_at,
        text: text.into(),
        quote: None,
    }
}

#[test]
fn sends_go_to_a_stored_group() {
    let signal = FakeSignal {
        group: Some(book_club()),
        group_keys: vec![GROUP_KEY.to_vec()],
        ..Default::default()
    };

    let seen = session(
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start, send_to_group("hi all", 1_700_000_000_002)],
    );

    assert_eq!(seen, vec![Seen::Connected, Seen::Listed(vec![])]);
    let sent = signal.group_sent.borrow();
    assert_eq!(sent.len(), 1);
    assert_eq!(sent[0].0, GROUP_KEY.to_vec());
    assert_eq!(sent[0].1.body.as_deref(), Some("hi all"));
    assert_eq!(
        sent[0].1.group_v2.as_ref().and_then(|group| group.revision),
        Some(4)
    );
    assert_eq!(sent[0].2, 1_700_000_000_002);
}

#[test]
fn sends_to_a_group_we_left_fail_for_good() {
    let signal = FakeSignal {
        group: Some(StoredGroup {
            members: vec![PEER.into()],
            ..book_club()
        }),
        group_keys: vec![GROUP_KEY.to_vec()],
        ..Default::default()
    };

    let seen = session(
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start, send_to_group("hi all", 1_700_000_000_002)],
    );

    assert_eq!(
        seen.last(),
        Some(&Seen::SendFailed(
            group_id(&GROUP_KEY).unwrap(),
            1_700_000_000_002,
            SendFailure::Permanent
        ))
    );
    assert!(signal.group_sent.borrow().is_empty());
}

#[test]
fn a_group_heard_from_can_be_sent_to() {
    let signal = FakeSignal {
        arriving: vec![text_in_group("hello", 1_700_000_000_001)],
        group: Some(book_club()),
        ..Default::default()
    };

    session(
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start, send_to_group("hi all", 1_700_000_000_002)],
    );

    assert_eq!(signal.group_sent.borrow().len(), 1);
}

#[test]
fn sends_to_an_unknown_group_fail_for_good() {
    let signal = FakeSignal::default();

    let seen = session(
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start, send_to_group("hi all", 1_700_000_000_002)],
    );

    assert_eq!(
        seen.last(),
        Some(&Seen::SendFailed(
            group_id(&GROUP_KEY).unwrap(),
            1_700_000_000_002,
            SendFailure::Permanent
        ))
    );
    assert!(signal.group_sent.borrow().is_empty());
}

#[test]
fn group_sends_before_start_fail_for_now() {
    let seen = session(
        FakeOpener::Opens(FakeSignal::default()),
        vec![send_to_group("hi all", 1_700_000_000_002)],
    );

    assert_eq!(
        seen,
        vec![Seen::SendFailed(
            group_id(&GROUP_KEY).unwrap(),
            1_700_000_000_002,
            SendFailure::Temporary
        )]
    );
}

fn invited(by: &str) -> StoredGroup {
    StoredGroup {
        members: vec![PEER.into()],
        invited: vec![by.into()],
        ..book_club()
    }
}

fn book_club_info(membership: Membership) -> GroupInfo {
    GroupInfo {
        id: group_id(&GROUP_KEY).unwrap(),
        title: "Book club".into(),
        description: String::new(),
        membership,
        members: vec![],
        roles: vec![],
    }
}

// A group's page shows who is in it: the other members, by their ACIs.
#[test]
fn a_joined_group_is_listed_with_its_other_members() {
    let signal = FakeSignal {
        group: Some(StoredGroup {
            members: vec![ME.into(), PEER.into()],
            ..book_club()
        }),
        group_keys: vec![GROUP_KEY.to_vec()],
        ..Default::default()
    };

    let seen = session(
        FakeOpener::Opens(signal),
        vec![Command::Start, Command::ListGroups],
    );

    assert_eq!(
        seen.last(),
        Some(&Seen::Groups(vec![GroupInfo {
            members: vec![PEER.into()],
            ..book_club_info(Membership::Member)
        }]))
    );
}

// A member linked to a PNI is listed at the chat their messages go to,
// so that they are the same person as in that chat.
#[test]
fn a_linked_member_is_listed_at_their_chat() {
    let dir = tempfile::tempdir().unwrap();
    let links = dir.path().join("links");
    std::fs::write(&links, format!("{PEER_PNI} {PEER}\n")).unwrap();
    let signal = FakeSignal {
        group: Some(StoredGroup {
            members: vec![ME.into(), PEER.into()],
            ..book_club()
        }),
        group_keys: vec![GROUP_KEY.to_vec()],
        ..Default::default()
    };

    let seen = session_linking(
        FakeOpener::Opens(signal),
        vec![Command::Start, Command::ListGroups],
        &links,
    );

    assert_eq!(
        seen.last(),
        Some(&Seen::Groups(vec![GroupInfo {
            members: vec![PEER_PNI.into()],
            ..book_club_info(Membership::Member)
        }]))
    );
}

// A linked member's role is theirs at the chat they are listed at.
#[test]
fn a_linked_members_role_is_at_their_chat() {
    let dir = tempfile::tempdir().unwrap();
    let links = dir.path().join("links");
    std::fs::write(&links, format!("{PEER_PNI} {PEER}\n")).unwrap();
    let role = |member: &str| MemberRole {
        member: member.into(),
        admin: true,
        title: String::new(),
    };
    let signal = FakeSignal {
        group: Some(StoredGroup {
            members: vec![ME.into(), PEER.into()],
            roles: vec![role(PEER)],
            ..book_club()
        }),
        group_keys: vec![GROUP_KEY.to_vec()],
        ..Default::default()
    };

    let seen = session_linking(
        FakeOpener::Opens(signal),
        vec![Command::Start, Command::ListGroups],
        &links,
    );

    assert_eq!(
        seen.last(),
        Some(&Seen::Groups(vec![GroupInfo {
            members: vec![PEER_PNI.into()],
            roles: vec![role(PEER_PNI)],
            ..book_club_info(Membership::Member)
        }]))
    );
}

// The group's page shows what the group is about.
#[test]
fn a_listed_group_has_its_description() {
    let signal = FakeSignal {
        group: Some(StoredGroup {
            description: "Weekly reads".into(),
            ..book_club()
        }),
        group_keys: vec![GROUP_KEY.to_vec()],
        ..Default::default()
    };

    let seen = session(
        FakeOpener::Opens(signal),
        vec![Command::Start, Command::ListGroups],
    );

    assert_eq!(
        seen.last(),
        Some(&Seen::Groups(vec![GroupInfo {
            description: "Weekly reads".into(),
            ..book_club_info(Membership::Member)
        }]))
    );
}

// The group's page marks its admins, and shows the members' labels.
#[test]
fn a_listed_group_has_its_members_roles() {
    let roles = vec![MemberRole {
        member: PEER.into(),
        admin: true,
        title: "🦊 Fox".into(),
    }];
    let signal = FakeSignal {
        group: Some(StoredGroup {
            members: vec![ME.into(), PEER.into()],
            roles: roles.clone(),
            ..book_club()
        }),
        group_keys: vec![GROUP_KEY.to_vec()],
        ..Default::default()
    };

    let seen = session(
        FakeOpener::Opens(signal),
        vec![Command::Start, Command::ListGroups],
    );

    assert_eq!(
        seen.last(),
        Some(&Seen::Groups(vec![GroupInfo {
            members: vec![PEER.into()],
            roles,
            ..book_club_info(Membership::Member)
        }]))
    );
}

// Like its members, who leads a group we were only invited to is not ours
// to see.
#[test]
fn an_invited_group_has_no_roles() {
    let signal = FakeSignal {
        group: Some(StoredGroup {
            roles: vec![MemberRole {
                member: PEER.into(),
                admin: true,
                title: String::new(),
            }],
            ..invited(ME)
        }),
        group_keys: vec![GROUP_KEY.to_vec()],
        ..Default::default()
    };

    let seen = session(
        FakeOpener::Opens(signal),
        vec![Command::Start, Command::ListGroups],
    );

    assert_eq!(
        seen.last(),
        Some(&Seen::Groups(vec![book_club_info(Membership::Invited)]))
    );
}

// The group's page shows the group's picture.
#[test]
fn a_listed_group_with_a_picture_gets_it() {
    let signal = FakeSignal {
        group: Some(book_club()),
        group_keys: vec![GROUP_KEY.to_vec()],
        group_picture: Some(b"png".to_vec()),
        ..Default::default()
    };

    let seen = session(
        FakeOpener::Opens(signal),
        vec![Command::Start, Command::ListGroups],
    );

    assert!(seen.contains(&Seen::GroupPicture(
        group_id(&GROUP_KEY).unwrap(),
        avatar_token(b"png"),
        b"png".to_vec()
    )));
}

// A picture the group removed leaves its page.
#[test]
fn a_removed_group_picture_is_none() {
    let signal = FakeSignal {
        group: Some(book_club()),
        group_keys: vec![GROUP_KEY.to_vec()],
        group_pictures: Rc::new(RefCell::new(vec![Some(b"png".to_vec()), None])),
        ..Default::default()
    };

    let seen = session(
        FakeOpener::Opens(signal),
        vec![Command::Start, Command::ListGroups, Command::ListGroups],
    );

    assert_eq!(
        seen.last(),
        Some(&Seen::GroupPicture(
            group_id(&GROUP_KEY).unwrap(),
            String::new(),
            Vec::new()
        ))
    );
}

fn group_command(command: fn(String) -> Command) -> Command {
    command(group_id(&GROUP_KEY).unwrap())
}

#[test]
fn stored_groups_are_listed_with_our_membership() {
    let signal = FakeSignal {
        group: Some(invited(ME)),
        group_keys: vec![GROUP_KEY.to_vec()],
        ..Default::default()
    };

    let seen = session(
        FakeOpener::Opens(signal),
        vec![Command::Start, Command::ListGroups],
    );

    assert_eq!(
        seen.last(),
        Some(&Seen::Groups(vec![book_club_info(Membership::Invited)]))
    );
}

#[test]
fn accepting_an_invitation_lists_the_groups_again() {
    let signal = FakeSignal {
        group: Some(invited(ME)),
        group_keys: vec![GROUP_KEY.to_vec()],
        ..Default::default()
    };

    let seen = session(
        FakeOpener::Opens(signal.clone()),
        vec![
            Command::Start,
            group_command(|group| Command::AcceptInvitation { group }),
        ],
    );

    assert_eq!(
        *signal.accepted.borrow(),
        vec![(GROUP_KEY.to_vec(), ME.to_string())]
    );
    assert!(matches!(seen.last(), Some(Seen::Groups(_))));
}

// The invitation names our account or our number's identity, and only that
// one can be answered.
#[test]
fn declining_names_the_invited_identity() {
    let signal = FakeSignal {
        group: Some(invited(OUR_PNI)),
        group_keys: vec![GROUP_KEY.to_vec()],
        ..Default::default()
    };

    session(
        FakeOpener::Opens(signal.clone()),
        vec![
            Command::Start,
            group_command(|group| Command::DeclineInvitation { group }),
        ],
    );

    assert_eq!(
        *signal.declined.borrow(),
        vec![(GROUP_KEY.to_vec(), OUR_PNI.to_string())]
    );
}

#[test]
fn accepting_names_the_invited_identity() {
    let signal = FakeSignal {
        group: Some(invited(OUR_PNI)),
        group_keys: vec![GROUP_KEY.to_vec()],
        ..Default::default()
    };

    session(
        FakeOpener::Opens(signal.clone()),
        vec![
            Command::Start,
            group_command(|group| Command::AcceptInvitation { group }),
        ],
    );

    assert_eq!(
        *signal.accepted.borrow(),
        vec![(GROUP_KEY.to_vec(), OUR_PNI.to_string())]
    );
}

fn forget(chat: &str, sent_at: u64) -> Command {
    Command::Forget {
        chat: chat.into(),
        sent_at,
    }
}

// An expired message must not outlive its copy in Presage's store.
#[test]
fn expired_messages_are_forgotten_in_their_chat() {
    let signal = FakeSignal {
        group: Some(book_club()),
        group_keys: vec![GROUP_KEY.to_vec()],
        ..Default::default()
    };
    let group = group_id(&GROUP_KEY).unwrap();

    session(
        FakeOpener::Opens(signal.clone()),
        vec![
            Command::Start,
            forget(PEER, 1_700_000_000_001),
            forget(&group, 1_700_000_000_002),
            forget(&group_id(&[8; 32]).unwrap(), 1_700_000_000_003),
        ],
    );

    assert_eq!(
        *signal.forgotten.borrow(),
        vec![
            (
                Chat::Peer(Uuid::parse_str(PEER).unwrap()),
                1_700_000_000_001
            ),
            (Chat::Group(GROUP_KEY.to_vec()), 1_700_000_000_002),
        ]
    );
}

#[test]
fn timer_changes_reach_telepathy_signal() {
    let signal = FakeSignal {
        arriving: vec![from_peer(
            1_700_000_000_004,
            ContentBody::DataMessage(DataMessage {
                flags: Some(2),
                expire_timer: Some(3600),
                timestamp: Some(1_700_000_000_004),
                ..Default::default()
            }),
        )],
        ..Default::default()
    };

    let seen = session(FakeOpener::Opens(signal), vec![Command::Start]);

    assert!(seen.contains(&Seen::TimerChanged(TimerChange {
        sender: PEER.into(),
        group: None,
        sent_at: 1_700_000_000_004,
        timer: 3600,
    })));
}

/// An image from PEER, with this text, sent at `sent_at`.
fn image_from_peer(text: Option<&str>, size: u32, expire_timer: Option<u32>) -> Content {
    from_peer(
        1_700_000_000_007,
        ContentBody::DataMessage(DataMessage {
            body: text.map(Into::into),
            timestamp: Some(1_700_000_000_007),
            expire_timer,
            attachments: vec![AttachmentPointer {
                content_type: Some("image/jpeg".into()),
                size: Some(size),
                ..Default::default()
            }],
            ..Default::default()
        }),
    )
}

fn texts(seen: &[Seen]) -> Vec<String> {
    seen.iter()
        .filter_map(|seen| match seen {
            Seen::Message(message) => Some(message.text.clone()),
            _ => None,
        })
        .collect()
}

#[test]
fn attachments_are_saved_where_the_phones_apps_look() {
    let home = tempfile::tempdir().unwrap();
    let signal = FakeSignal {
        arriving: vec![image_from_peer(Some("Katso"), 3, None)],
        attachment: Some(b"jpg".to_vec()),
        ..Default::default()
    };

    let seen = session_saving_to(
        FakeOpener::Opens(signal),
        vec![Command::Start],
        Some(home.path().into()),
    );

    assert_eq!(
        texts(&seen),
        vec!["Katso\n[image] saved in Pictures/Signal"]
    );
    let saved = home
        .path()
        .join("Pictures/Signal/signal-1700000000007-0.jpg");
    assert_eq!(std::fs::read(saved).unwrap(), b"jpg");
}

// commhistoryd keeps a saved file with its message, for views to show.
#[test]
fn a_saved_attachment_goes_with_its_message() {
    let home = tempfile::tempdir().unwrap();
    let signal = FakeSignal {
        arriving: vec![image_from_peer(Some("Katso"), 3, None)],
        attachment: Some(b"jpg".to_vec()),
        ..Default::default()
    };

    let seen = session_saving_to(
        FakeOpener::Opens(signal),
        vec![Command::Start],
        Some(home.path().into()),
    );

    let files: Vec<_> = seen
        .iter()
        .filter_map(|seen| match seen {
            Seen::Message(message) => Some(message.files.clone()),
            _ => None,
        })
        .collect();
    let saved = home
        .path()
        .join("Pictures/Signal/signal-1700000000007-0.jpg");
    assert_eq!(
        files,
        vec![vec![SavedFile {
            path: saved.to_string_lossy().into_owned(),
            content_type: "image/jpeg".into(),
        }]]
    );
}

// Not saved to the gallery: the file only goes with its message, which
// commhistoryd keeps, and the line names its kind alone.
#[test]
fn an_attachment_kept_privately_only_goes_with_its_message() {
    let dir = tempfile::tempdir().unwrap();
    let signal = FakeSignal {
        arriving: vec![image_from_peer(Some("Katso"), 3, None)],
        attachment: Some(b"jpg".to_vec()),
        ..Default::default()
    };

    let seen =
        session_keeping_privately(FakeOpener::Opens(signal), vec![Command::Start], dir.path());

    assert_eq!(texts(&seen), vec!["Katso\n[image]"]);
    let kept = dir.path().join("signal-1700000000007-0.jpg");
    let files: Vec<_> = seen
        .iter()
        .filter_map(|seen| match seen {
            Seen::Message(message) => Some(message.files.clone()),
            _ => None,
        })
        .collect();
    assert_eq!(
        files,
        vec![vec![SavedFile {
            path: kept.to_string_lossy().into_owned(),
            content_type: "image/jpeg".into(),
        }]]
    );
    assert_eq!(std::fs::read(kept).unwrap(), b"jpg");
}

#[test]
fn a_failed_download_is_told() {
    let home = tempfile::tempdir().unwrap();
    let signal = FakeSignal {
        arriving: vec![image_from_peer(None, 3, None)],
        attachment: None,
        ..Default::default()
    };

    let seen = session_saving_to(
        FakeOpener::Opens(signal),
        vec![Command::Start],
        Some(home.path().into()),
    );

    assert_eq!(texts(&seen), vec!["[image] could not be downloaded"]);
}

#[test]
fn large_attachments_are_not_downloaded() {
    let home = tempfile::tempdir().unwrap();
    let signal = FakeSignal {
        arriving: vec![image_from_peer(None, 200_000_000, None)],
        attachment: Some(b"jpg".to_vec()),
        ..Default::default()
    };

    let seen = session_saving_to(
        FakeOpener::Opens(signal),
        vec![Command::Start],
        Some(home.path().into()),
    );

    assert_eq!(texts(&seen), vec!["[image] too large to download"]);
}

// A saved copy would outlive the disappearing message.
#[test]
fn disappearing_attachments_are_not_saved() {
    let home = tempfile::tempdir().unwrap();
    let signal = FakeSignal {
        arriving: vec![image_from_peer(None, 3, Some(3600))],
        attachment: Some(b"jpg".to_vec()),
        ..Default::default()
    };

    let seen = session_saving_to(
        FakeOpener::Opens(signal),
        vec![Command::Start],
        Some(home.path().into()),
    );

    assert_eq!(
        texts(&seen),
        vec!["[image] not saved: disappearing message"]
    );
    assert!(!home.path().join("Pictures").exists());
}

fn send_files(chat: &str, caption: Option<&str>) -> Command {
    Command::SendFiles {
        chat: chat.into(),
        sent_at: 1_700_000_000_008,
        files: vec![OutgoingFile {
            contents: b"jpeg".to_vec(),
            content_type: "image/jpeg".into(),
            file_name: Some("view.jpg".into()),
        }],
        caption: caption.map(Into::into),
    }
}

#[test]
fn shared_files_go_to_the_peer_as_one_message() {
    let signal = FakeSignal::default();

    session(
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start, send_files(PEER, Some("Katso"))],
    );

    assert_eq!(*signal.uploaded_types.borrow(), vec!["image/jpeg"]);
    let sent = signal.sent.borrow();
    assert_eq!(sent.len(), 1);
    assert_eq!(sent[0].0, aci(PEER));
    assert_eq!(sent[0].1.body.as_deref(), Some("Katso"));
    assert_eq!(sent[0].1.attachments.len(), 1);
    assert_eq!(sent[0].1.profile_key, Some(OUR_KEY.to_vec()));
    assert_eq!(sent[0].2, 1_700_000_000_008);
}

#[test]
fn shared_files_go_to_a_group() {
    let signal = FakeSignal {
        group: Some(book_club()),
        group_keys: vec![GROUP_KEY.to_vec()],
        ..Default::default()
    };

    session(
        FakeOpener::Opens(signal.clone()),
        vec![
            Command::Start,
            send_files(&group_id(&GROUP_KEY).unwrap(), None),
        ],
    );

    let sent = signal.group_sent.borrow();
    assert_eq!(sent.len(), 1);
    assert_eq!(sent[0].1.body, None);
    assert_eq!(sent[0].1.attachments.len(), 1);
    assert!(sent[0].1.group_v2.is_some());
}

#[test]
fn a_failed_upload_is_a_failed_send() {
    let signal = FakeSignal {
        upload_fails: Some(SendFailure::Temporary),
        ..Default::default()
    };

    let seen = session(
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start, send_files(PEER, None)],
    );

    assert_eq!(
        seen.last(),
        Some(&Seen::SendFailed(
            PEER.into(),
            1_700_000_000_008,
            SendFailure::Temporary
        ))
    );
    assert!(signal.sent.borrow().is_empty());
}

#[test]
fn receipts_reach_telepathy_signal() {
    let signal = FakeSignal {
        arriving: vec![
            receipt_from_peer(Type::Delivery, &[1_700_000_000_002, 1_700_000_000_003]),
            receipt_from_peer(Type::Read, &[1_700_000_000_002]),
        ],
        ..Default::default()
    };

    assert_eq!(
        session(FakeOpener::Opens(signal), vec![Command::Start]),
        vec![
            Seen::Connected,
            Seen::Listed(vec![]),
            Seen::Receipt(PEER.into(), 1_700_000_000_002, Kind::Delivered),
            Seen::Receipt(PEER.into(), 1_700_000_000_003, Kind::Delivered),
            Seen::Receipt(PEER.into(), 1_700_000_000_002, Kind::Read),
        ]
    );
}

#[test]
fn a_dropped_connection_is_reopened() {
    let signal = FakeSignal {
        drops: true,
        ..Default::default()
    };

    let seen = session(FakeOpener::Opens(signal.clone()), vec![Command::Start]);

    // Signal's websocket closes now and then; its apps just open it again.
    assert_eq!(seen, vec![Seen::Connected, Seen::Listed(vec![])]);
    assert_eq!(signal.opens.get(), 2);
}

#[test]
fn an_account_lost_while_reopening_is_reported() {
    let signal = FakeSignal {
        drops: true,
        reopen_fails: Some(Failure::NotRegistered),
        ..Default::default()
    };

    assert_eq!(
        session(FakeOpener::Opens(signal), vec![Command::Start]),
        vec![
            Seen::Connected,
            Seen::Listed(vec![]),
            Seen::Failed(Failure::NotRegistered)
        ]
    );
}

fn send(text: &str, sent_at: u64) -> Command {
    Command::Send {
        recipient: PEER.into(),
        sent_at,
        text: text.into(),
        quote: None,
    }
}

#[test]
fn sends_go_to_the_peer() {
    let signal = FakeSignal::default();

    let seen = session(
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start, send("hi", 1_700_000_000_002)],
    );

    assert_eq!(seen, vec![Seen::Connected, Seen::Listed(vec![])]);
    assert_eq!(
        *signal.sent.borrow(),
        vec![(
            aci(PEER),
            DataMessage {
                body: Some("hi".into()),
                timestamp: Some(1_700_000_000_002),
                profile_key: Some(OUR_KEY.to_vec()),
                ..Default::default()
            },
            1_700_000_000_002
        )]
    );
}

// Our own message disappears from the send, as in Signal.
#[test]
fn sends_in_disappearing_chats_report_their_expiry() {
    let signal = FakeSignal {
        chat_timer: Some((3600, 2)),
        ..Default::default()
    };

    let seen = session(
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start, send("hi", 1_700_000_000_002)],
    );

    assert_eq!(signal.sent.borrow().len(), 1);
    assert_eq!(
        seen.last(),
        Some(&Seen::Expiring(PEER.into(), 1_700_000_000_002, 3600))
    );
}

#[test]
fn sends_in_disappearing_groups_report_their_expiry() {
    let signal = FakeSignal {
        group: Some(StoredGroup {
            timer: 600,
            ..book_club()
        }),
        group_keys: vec![GROUP_KEY.to_vec()],
        ..Default::default()
    };

    let seen = session(
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start, send_to_group("hi all", 1_700_000_000_003)],
    );

    assert_eq!(signal.group_sent.borrow().len(), 1);
    assert_eq!(
        seen.last(),
        Some(&Seen::Expiring(
            group_id(&GROUP_KEY).unwrap(),
            1_700_000_000_003,
            600
        ))
    );
}

#[test]
fn failed_sends_are_reported() {
    let signal = FakeSignal {
        send_fails: Some(SendFailure::Temporary),
        ..Default::default()
    };

    assert_eq!(
        session(
            FakeOpener::Opens(signal),
            vec![Command::Start, send("hi", 1_700_000_000_002)]
        ),
        vec![
            Seen::Connected,
            Seen::Listed(vec![]),
            Seen::SendFailed(PEER.into(), 1_700_000_000_002, SendFailure::Temporary)
        ]
    );
}

#[test]
fn sends_to_a_malformed_aci_are_refused() {
    let command = Command::Send {
        recipient: "not-an-aci".into(),
        sent_at: 1_700_000_000_002,
        text: "hi".into(),
        quote: None,
    };

    assert_eq!(
        session(
            FakeOpener::Opens(FakeSignal::default()),
            vec![Command::Start, command]
        ),
        vec![
            Seen::Connected,
            Seen::Listed(vec![]),
            Seen::SendFailed(
                "not-an-aci".into(),
                1_700_000_000_002,
                SendFailure::Permanent
            )
        ]
    );
}

#[test]
fn sends_before_start_fail_for_now() {
    assert_eq!(
        session(
            FakeOpener::Opens(FakeSignal::default()),
            vec![send("hi", 1_700_000_000_002)]
        ),
        vec![Seen::SendFailed(
            PEER.into(),
            1_700_000_000_002,
            SendFailure::Temporary
        )]
    );
}

fn edit_in(chat: &str) -> Command {
    Command::SendEdit {
        chat: chat.into(),
        sent_at: 1_700_000_000_010,
        target_sent_at: 1_700_000_000_002,
        text: "hi again".into(),
        quote: None,
    }
}

fn edit_of_reply_in(chat: &str) -> Command {
    Command::SendEdit {
        chat: chat.into(),
        sent_at: 1_700_000_000_010,
        target_sent_at: 1_700_000_000_002,
        text: "hi again".into(),
        quote: our_quote_of(PEER),
    }
}

#[test]
fn edits_of_replies_go_with_their_quote() {
    let signal = FakeSignal::default();

    session(
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start, edit_of_reply_in(PEER)],
    );

    let edits = signal.edits.borrow();
    let quote = edits[0]
        .1
        .data_message
        .as_ref()
        .unwrap()
        .quote
        .as_ref()
        .unwrap();
    assert_eq!(quote.id, Some(1_700_000_000_001));
    assert_eq!(quote.author_aci.as_deref(), Some(PEER));
}

#[test]
fn edits_of_replies_in_a_group_go_with_their_quote() {
    let signal = FakeSignal {
        group: Some(book_club()),
        group_keys: vec![GROUP_KEY.to_vec()],
        ..Default::default()
    };

    session(
        FakeOpener::Opens(signal.clone()),
        vec![
            Command::Start,
            edit_of_reply_in(&group_id(&GROUP_KEY).unwrap()),
        ],
    );

    let edits = signal.edits.borrow();
    let quote = edits[0]
        .1
        .data_message
        .as_ref()
        .unwrap()
        .quote
        .as_ref()
        .unwrap();
    assert_eq!(quote.author_aci.as_deref(), Some(PEER));
}

#[test]
fn edits_go_to_the_peer() {
    let signal = FakeSignal::default();

    let seen = session(
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start, edit_in(PEER)],
    );

    assert_eq!(seen, vec![Seen::Connected, Seen::Listed(vec![])]);
    let edits = signal.edits.borrow();
    assert_eq!(edits.len(), 1);
    assert_eq!(edits[0].0, Ok(aci(PEER)));
    assert_eq!(edits[0].1.target_sent_timestamp, Some(1_700_000_000_002));
    let message = edits[0].1.data_message.as_ref().unwrap();
    assert_eq!(message.body.as_deref(), Some("hi again"));
    assert_eq!(message.timestamp, Some(1_700_000_000_010));
    assert_eq!(edits[0].2, 1_700_000_000_010);
}

#[test]
fn edits_go_to_a_group() {
    let signal = FakeSignal {
        group: Some(book_club()),
        group_keys: vec![GROUP_KEY.to_vec()],
        ..Default::default()
    };

    session(
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start, edit_in(&group_id(&GROUP_KEY).unwrap())],
    );

    let edits = signal.edits.borrow();
    assert_eq!(edits.len(), 1);
    assert_eq!(edits[0].0, Err(GROUP_KEY.to_vec()));
    let message = edits[0].1.data_message.as_ref().unwrap();
    assert_eq!(message.body.as_deref(), Some("hi again"));
    assert_eq!(
        message.group_v2.as_ref().and_then(|group| group.revision),
        Some(4)
    );
}

#[test]
fn failed_edits_are_reported() {
    let signal = FakeSignal {
        send_fails: Some(SendFailure::Temporary),
        ..Default::default()
    };

    let seen = session(
        FakeOpener::Opens(signal),
        vec![Command::Start, edit_in(PEER)],
    );

    assert_eq!(
        seen.last(),
        Some(&Seen::SendFailed(
            PEER.into(),
            1_700_000_000_010,
            SendFailure::Temporary
        ))
    );
}

#[test]
fn edits_before_start_fail_for_now() {
    assert_eq!(
        session(
            FakeOpener::Opens(FakeSignal::default()),
            vec![edit_in(PEER)]
        ),
        vec![Seen::SendFailed(
            PEER.into(),
            1_700_000_000_010,
            SendFailure::Temporary
        )]
    );
}

fn our_quote_of(author: &str) -> Option<OutgoingQuote> {
    Some(OutgoingQuote {
        author: author.into(),
        sent_at: 1_700_000_000_001,
        text: "Lunch?".into(),
    })
}

#[test]
fn replies_go_to_the_peer_with_their_quote() {
    let signal = FakeSignal::default();
    let command = Command::Send {
        recipient: PEER.into(),
        sent_at: 1_700_000_000_002,
        text: "Yes".into(),
        quote: our_quote_of(PEER),
    };

    session(
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start, command],
    );

    let sent = signal.sent.borrow();
    assert_eq!(sent[0].1.body.as_deref(), Some("Yes"));
    let quote = sent[0].1.quote.as_ref().unwrap();
    assert_eq!(quote.id, Some(1_700_000_000_001));
    assert_eq!(quote.author_aci.as_deref(), Some(PEER));
}

// Signal's apps quote a message as it is: its body, and its media by type
// and name, from which Desktop shows the quoted picture.
#[test]
fn replies_to_media_quote_the_media() {
    let photo = DataMessage {
        attachments: vec![AttachmentPointer {
            content_type: Some("image/jpeg".into()),
            file_name: Some("photo.jpg".into()),
            ..Default::default()
        }],
        timestamp: Some(1_700_000_000_001),
        ..Default::default()
    };
    let signal = FakeSignal {
        stored: vec![(PEER.into(), 1_700_000_000_001, photo)],
        ..FakeSignal::default()
    };
    let command = Command::Send {
        recipient: PEER.into(),
        sent_at: 1_700_000_000_002,
        text: "Nice".into(),
        quote: Some(OutgoingQuote {
            author: PEER.into(),
            sent_at: 1_700_000_000_001,
            text: "[Image]".into(),
        }),
    };

    session(
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start, command],
    );

    let sent = signal.sent.borrow();
    let quote = sent[0].1.quote.as_ref().unwrap();
    assert_eq!(quote.text, None);
    assert_eq!(quote.attachments.len(), 1);
    assert_eq!(
        quote.attachments[0].content_type.as_deref(),
        Some("image/jpeg")
    );
    assert_eq!(quote.attachments[0].file_name.as_deref(), Some("photo.jpg"));
}

#[test]
fn replies_go_to_a_group_with_their_quote() {
    let signal = FakeSignal {
        group: Some(book_club()),
        group_keys: vec![GROUP_KEY.to_vec()],
        ..Default::default()
    };
    let command = Command::SendToGroup {
        group: group_id(&GROUP_KEY).unwrap(),
        sent_at: 1_700_000_000_002,
        text: "Yes".into(),
        quote: our_quote_of(PEER),
    };

    session(
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start, command],
    );

    let sent = signal.group_sent.borrow();
    assert_eq!(sent[0].1.body.as_deref(), Some("Yes"));
    assert!(sent[0].1.group_v2.is_some());
    assert_eq!(
        sent[0].1.quote.as_ref().unwrap().id,
        Some(1_700_000_000_001)
    );
}

// The connection names us by our number: the message is from our account.
#[test]
fn replies_to_our_own_messages_name_our_account() {
    let signal = FakeSignal::default();
    let command = Command::Send {
        recipient: PEER.into(),
        sent_at: 1_700_000_000_002,
        text: "Also".into(),
        quote: our_quote_of(OUR_NUMBER),
    };

    session(
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start, command],
    );

    let sent = signal.sent.borrow();
    assert_eq!(
        sent[0].1.quote.as_ref().unwrap().author_aci.as_deref(),
        Some(ME)
    );
}

fn react(chat: &str, remove: bool) -> Command {
    Command::SendReaction {
        chat: chat.into(),
        sent_at: 1_700_000_000_009,
        reaction: OwnReaction {
            emoji: "👍".into(),
            remove,
            target_author: PEER.into(),
            target_sent_at: 1_700_000_000_001,
        },
    }
}

#[test]
fn reactions_go_to_the_peer() {
    let signal = FakeSignal {
        chat_timer: Some((3600, 2)),
        ..Default::default()
    };

    let seen = session(
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start, react(PEER, false)],
    );

    // A reaction is no line of its own, to disappear.
    assert_eq!(seen, vec![Seen::Connected, Seen::Listed(vec![])]);
    let sent = signal.sent.borrow();
    assert_eq!(sent.len(), 1);
    assert_eq!(sent[0].0, aci(PEER));
    let reaction = sent[0].1.reaction.as_ref().unwrap();
    assert_eq!(reaction.emoji.as_deref(), Some("👍"));
    assert_eq!(reaction.target_sent_timestamp, Some(1_700_000_000_001));
    assert_eq!(sent[0].1.profile_key, Some(OUR_KEY.to_vec()));
    assert_eq!(sent[0].2, 1_700_000_000_009);
}

#[test]
fn reactions_go_to_a_group() {
    let signal = FakeSignal {
        group: Some(StoredGroup {
            timer: 600,
            ..book_club()
        }),
        group_keys: vec![GROUP_KEY.to_vec()],
        ..Default::default()
    };

    let seen = session(
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start, react(&group_id(&GROUP_KEY).unwrap(), true)],
    );

    assert_eq!(seen, vec![Seen::Connected, Seen::Listed(vec![])]);
    let sent = signal.group_sent.borrow();
    assert_eq!(sent.len(), 1);
    assert_eq!(sent[0].0, GROUP_KEY.to_vec());
    assert_eq!(sent[0].1.body, None);
    assert_eq!(sent[0].1.reaction.as_ref().unwrap().remove, Some(true));
    assert_eq!(
        sent[0].1.group_v2.as_ref().and_then(|group| group.revision),
        Some(4)
    );
}

fn delete(chat: &str, target_sent_at: u64) -> Command {
    Command::SendDelete {
        chat: chat.into(),
        sent_at: 1_700_000_000_009,
        target_sent_at,
    }
}

// Our message deleted for everyone: the delete names it by when we sent it.
#[test]
fn deletes_go_to_the_peer() {
    let signal = FakeSignal::default();

    let seen = session(
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start, delete(PEER, 1_700_000_000_001)],
    );

    // Once Signal took it, the history drops our message.
    assert_eq!(
        seen,
        vec![
            Seen::Connected,
            Seen::Listed(vec![]),
            Seen::Deleted(PEER.into(), 1_700_000_000_001)
        ]
    );
    let sent = signal.sent.borrow();
    assert_eq!(sent.len(), 1);
    assert_eq!(sent[0].0, aci(PEER));
    assert_eq!(sent[0].1.body, None);
    assert_eq!(
        sent[0]
            .1
            .delete
            .as_ref()
            .and_then(|delete| delete.target_sent_timestamp),
        Some(1_700_000_000_001)
    );
    assert_eq!(sent[0].2, 1_700_000_000_009);
}

#[test]
fn deletes_go_to_a_group() {
    let signal = FakeSignal {
        group: Some(book_club()),
        group_keys: vec![GROUP_KEY.to_vec()],
        ..Default::default()
    };

    let seen = session(
        FakeOpener::Opens(signal.clone()),
        vec![
            Command::Start,
            delete(&group_id(&GROUP_KEY).unwrap(), 1_700_000_000_001),
        ],
    );

    assert_eq!(
        seen,
        vec![
            Seen::Connected,
            Seen::Listed(vec![]),
            Seen::Deleted(group_id(&GROUP_KEY).unwrap(), 1_700_000_000_001)
        ]
    );
    let sent = signal.group_sent.borrow();
    assert_eq!(sent.len(), 1);
    assert_eq!(sent[0].0, GROUP_KEY.to_vec());
    assert_eq!(sent[0].1.body, None);
    assert_eq!(
        sent[0]
            .1
            .delete
            .as_ref()
            .and_then(|delete| delete.target_sent_timestamp),
        Some(1_700_000_000_001)
    );
    assert!(sent[0].1.group_v2.is_some());
}

// A delete Signal did not take leaves our message in the history.
#[test]
fn a_failed_delete_keeps_our_message() {
    let signal = FakeSignal {
        send_fails: Some(SendFailure::Temporary),
        ..Default::default()
    };

    let seen = session(
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start, delete(PEER, 1_700_000_000_001)],
    );

    assert!(!seen.iter().any(|seen| matches!(seen, Seen::Deleted(..))));
    assert!(seen.contains(&Seen::SendFailed(
        PEER.into(),
        1_700_000_000_009,
        SendFailure::Temporary
    )));
}

// The connection names us by our number: the message is from our account.
#[test]
fn reactions_to_our_own_messages_name_our_account() {
    let signal = FakeSignal::default();
    let mut command = react(PEER, false);
    if let Command::SendReaction { reaction, .. } = &mut command {
        reaction.target_author = OUR_NUMBER.into();
    }

    session(
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start, command],
    );

    let sent = signal.sent.borrow();
    assert_eq!(
        sent[0]
            .1
            .reaction
            .as_ref()
            .unwrap()
            .target_author_aci
            .as_deref(),
        Some(ME)
    );
}

#[test]
fn failed_reactions_are_reported() {
    let signal = FakeSignal {
        send_fails: Some(SendFailure::Temporary),
        ..Default::default()
    };

    let seen = session(
        FakeOpener::Opens(signal),
        vec![Command::Start, react(PEER, false)],
    );

    assert_eq!(
        seen.last(),
        Some(&Seen::SendFailed(
            PEER.into(),
            1_700_000_000_009,
            SendFailure::Temporary
        ))
    );
}

#[test]
fn reactions_before_start_fail_for_now() {
    assert_eq!(
        session(
            FakeOpener::Opens(FakeSignal::default()),
            vec![react(PEER, false)]
        ),
        vec![Seen::SendFailed(
            PEER.into(),
            1_700_000_000_009,
            SendFailure::Temporary
        )]
    );
}

#[test]
fn stop_closes_the_connection() {
    let signal = FakeSignal::default();

    let seen = session(
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start, Command::Stop, send("hi", 1_700_000_000_002)],
    );

    assert!(signal.closed.get());
    assert_eq!(
        seen,
        vec![
            Seen::Connected,
            Seen::Listed(vec![]),
            Seen::SendFailed(PEER.into(), 1_700_000_000_002, SendFailure::Temporary)
        ]
    );
}

#[test]
fn start_while_connected_keeps_the_connection() {
    assert_eq!(
        session(
            FakeOpener::Opens(FakeSignal::default()),
            vec![Command::Start, Command::Start]
        ),
        vec![Seen::Connected, Seen::Listed(vec![])]
    );
}

fn acknowledge(sent_at: u64) -> Command {
    Command::Acknowledge {
        sender: PEER.into(),
        sent_at,
    }
}

#[test]
fn acknowledged_messages_get_a_delivery_receipt() {
    let signal = FakeSignal::default();

    let seen = session(
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start, acknowledge(1_700_000_000_001)],
    );

    assert_eq!(seen, vec![Seen::Connected, Seen::Listed(vec![])]);
    assert_eq!(
        *signal.acknowledged.borrow(),
        vec![(aci(PEER), 1_700_000_000_001)]
    );
}

// Read in Messages: the sender sees it read.
#[test]
fn messages_read_get_a_read_receipt() {
    let signal = FakeSignal::default();

    session(
        FakeOpener::Opens(signal.clone()),
        vec![
            Command::Start,
            Command::MarkRead {
                sender: PEER.into(),
                sent_at: 1_700_000_000_001,
            },
        ],
    );

    assert_eq!(*signal.read.borrow(), vec![(aci(PEER), 1_700_000_000_001)]);
    assert!(signal.acknowledged.borrow().is_empty());
}

#[test]
fn acknowledgements_while_offline_are_dropped() {
    let signal = FakeSignal::default();

    let seen = session(
        FakeOpener::Opens(signal.clone()),
        vec![acknowledge(1_700_000_000_001)],
    );

    assert_eq!(seen, vec![]);
    assert!(signal.acknowledged.borrow().is_empty());
}

#[test]
fn reopening_backs_off_up_to_a_minute() {
    use std::time::Duration;

    assert_eq!(backoff(0), Duration::ZERO);
    assert_eq!(backoff(1), Duration::from_secs(1));
    assert_eq!(backoff(3), Duration::from_secs(4));
    assert_eq!(backoff(7), Duration::from_secs(60));
    assert_eq!(backoff(100), Duration::from_secs(60));
}

fn quoting(author: &str, text: &str) -> Quote {
    Quote {
        id: Some(1_699_999_999_000),
        author_aci: Some(author.into()),
        text: Some(text.into()),
        ..Default::default()
    }
}

/// PEER's reply, quoting `quote`.
fn reply_from_peer(text: &str, quote: Quote) -> Content {
    from_peer(
        1_700_000_000_008,
        ContentBody::DataMessage(DataMessage {
            body: Some(text.into()),
            timestamp: Some(1_700_000_000_008),
            quote: Some(quote),
            ..Default::default()
        }),
    )
}

// The UI draws the quote from what the reply hands over: its text is the
// reply's own.
#[test]
fn a_reply_is_its_own_text() {
    let signal = FakeSignal {
        arriving: vec![reply_from_peer("Sure", quoting(PEER, "See you\nat six"))],
        profile: Some(Rc::new(ada())),
        ..Default::default()
    };

    let seen = session(FakeOpener::Opens(signal), vec![Command::Start]);

    assert_eq!(texts(&seen), vec!["Sure"]);
}

#[test]
fn a_reply_to_our_message_is_its_own_text() {
    let signal = FakeSignal {
        arriving: vec![reply_from_peer("Sure", quoting(ME, "Coffee?"))],
        profile: Some(Rc::new(ada())),
        ..Default::default()
    };

    let seen = session(FakeOpener::Opens(signal), vec![Command::Start]);

    assert_eq!(texts(&seen), vec!["Sure"]);
}

fn quotes(seen: &[Seen]) -> Vec<Option<IncomingQuote>> {
    seen.iter()
        .filter_map(|seen| match seen {
            Seen::Message(message) => Some(message.quote.clone()),
            _ => None,
        })
        .collect()
}

// For the UI to draw the quote, a reply hands over what it quotes: by whom
// (none for us), when it was sent, and its text on one line.
#[test]
fn a_reply_hands_over_what_it_quotes() {
    let signal = FakeSignal {
        arriving: vec![reply_from_peer("Sure", quoting(PEER, "See you\nat six"))],
        profile: Some(Rc::new(ada())),
        ..Default::default()
    };

    let seen = session(FakeOpener::Opens(signal), vec![Command::Start]);

    assert_eq!(
        quotes(&seen),
        vec![Some(IncomingQuote {
            author: Some(PEER.into()),
            sent_at: 1_699_999_999_000,
            text: "See you at six".into(),
        })]
    );
}

#[test]
fn a_reply_to_our_message_hands_over_a_quote_of_ours() {
    let signal = FakeSignal {
        arriving: vec![reply_from_peer("Sure", quoting(ME, "Coffee?"))],
        ..Default::default()
    };

    let seen = session(FakeOpener::Opens(signal), vec![Command::Start]);

    assert_eq!(quotes(&seen)[0].as_ref().unwrap().author, None);
}

#[test]
fn a_reply_with_media_tells_of_its_media_only() {
    let home = tempfile::tempdir().unwrap();
    let mut reply = image_from_peer(Some("Katso"), 3, None);
    if let ContentBody::DataMessage(message) = &mut reply.body {
        message.quote = Some(quoting(ME, "Coffee?"));
    }
    let signal = FakeSignal {
        arriving: vec![reply],
        attachment: Some(b"jpg".to_vec()),
        ..Default::default()
    };

    let seen = session_saving_to(
        FakeOpener::Opens(signal),
        vec![Command::Start],
        Some(home.path().into()),
    );

    assert_eq!(
        texts(&seen),
        vec!["Katso\n[image] saved in Pictures/Signal"]
    );
}

fn edit_from_peer(target: u64, message: DataMessage) -> Content {
    from_peer(
        1_700_000_000_009,
        ContentBody::EditMessage(EditMessage {
            target_sent_timestamp: Some(target),
            data_message: Some(message),
        }),
    )
}

// The history keeps the original's place: the edit names it by its
// timestamp, and carries only the new text.
#[test]
fn an_edit_reaches_telepathy_signal_as_the_originals_new_text() {
    let signal = FakeSignal {
        arriving: vec![edit_from_peer(
            1_700_000_000_001,
            DataMessage {
                body: Some("See you at seven".into()),
                timestamp: Some(1_700_000_000_009),
                ..Default::default()
            },
        )],
        ..Default::default()
    };

    let seen = session(FakeOpener::Opens(signal), vec![Command::Start]);

    assert!(seen.contains(&Seen::Edited(
        PEER.into(),
        1_700_000_000_001,
        "See you at seven".into()
    )));
    assert!(texts(&seen).is_empty());
}

#[test]
fn an_edited_reply_is_its_own_new_text() {
    let signal = FakeSignal {
        arriving: vec![edit_from_peer(
            1_700_000_000_001,
            DataMessage {
                body: Some("Sure, at six".into()),
                timestamp: Some(1_700_000_000_009),
                quote: Some(quoting(ME, "Coffee?")),
                ..Default::default()
            },
        )],
        ..Default::default()
    };

    let seen = session(FakeOpener::Opens(signal), vec![Command::Start]);

    assert!(seen.contains(&Seen::Edited(
        PEER.into(),
        1_700_000_000_001,
        "Sure, at six".into()
    )));
}

#[test]
fn an_edited_reply_hands_over_what_it_quotes() {
    let signal = FakeSignal {
        arriving: vec![edit_from_peer(
            1_700_000_000_001,
            DataMessage {
                body: Some("Sure, at six".into()),
                timestamp: Some(1_700_000_000_009),
                quote: Some(quoting(PEER, "Coffee?")),
                ..Default::default()
            },
        )],
        ..Default::default()
    };

    let seen = session(FakeOpener::Opens(signal), vec![Command::Start]);

    assert!(seen.contains(&Seen::EditQuoted(IncomingQuote {
        author: Some(PEER.into()),
        sent_at: 1_699_999_999_000,
        text: "Coffee?".into(),
    })));
}

#[test]
fn a_delete_for_everyone_reaches_telepathy_signal() {
    let signal = FakeSignal {
        arriving: vec![from_peer(
            1_700_000_000_009,
            ContentBody::DataMessage(DataMessage {
                delete: Some(Delete {
                    target_sent_timestamp: Some(1_700_000_000_001),
                }),
                timestamp: Some(1_700_000_000_009),
                ..Default::default()
            }),
        )],
        ..Default::default()
    };

    let seen = session(FakeOpener::Opens(signal), vec![Command::Start]);

    assert!(seen.contains(&Seen::Deleted(PEER.into(), 1_700_000_000_001)));
    assert!(texts(&seen).is_empty());
}

// Messages has no reaction view: telepathy-signal tells of it in a line.
#[test]
fn a_reaction_reaches_telepathy_signal() {
    let signal = FakeSignal {
        arriving: vec![from_peer(
            1_700_000_000_010,
            ContentBody::DataMessage(DataMessage {
                reaction: Some(ReactionProto {
                    emoji: Some("👍".into()),
                    target_author_aci: Some(ME.into()),
                    target_sent_timestamp: Some(1_700_000_000_001),
                    ..Default::default()
                }),
                timestamp: Some(1_700_000_000_010),
                ..Default::default()
            }),
        )],
        ..Default::default()
    };

    let seen = session(FakeOpener::Opens(signal), vec![Command::Start]);

    assert!(seen.contains(&Seen::Reacted(Reaction {
        sender: PEER.into(),
        group: None,
        sent_at: 1_700_000_000_010,
        emoji: "👍".into(),
        target_author: ME.into(),
        target_sent_at: 1_700_000_000_001,
        expire_timer: 0,
    })));
    assert!(texts(&seen).is_empty());
}

#[test]
fn address_book_numbers_found_on_signal_are_reported_as_written_with_their_accounts() {
    let signal = FakeSignal {
        on_signal: vec![(
            PEER_NUMBER.into(),
            Aci::from(Uuid::parse_str(PEER).unwrap()).into(),
        )],
        ..Default::default()
    };

    let seen = session(
        FakeOpener::Opens(signal.clone()),
        vec![
            Command::Start,
            Command::Discover {
                numbers: vec!["07700 900123".into(), "call me".into()],
                found_before: vec![],
            },
        ],
    );

    assert_eq!(*signal.discovering.borrow(), vec![PEER_NUMBER.to_string()]);
    // As the address book writes it, for telepathy-signal to find the entry.
    assert!(seen.contains(&Seen::Discovered(vec![(
        "07700 900123".into(),
        PEER.into()
    )])));
}

// A number looked up alone gives its phone number identity: the account
// stays hidden until its owner writes back.
#[test]
fn a_number_found_without_its_account_is_reported_with_its_phone_number_identity() {
    let pni = Uuid::parse_str(&OUR_PNI[4..]).unwrap();
    let signal = FakeSignal {
        on_signal: vec![(PEER_NUMBER.into(), Pni::from(pni).into())],
        ..Default::default()
    };

    let seen = session(
        FakeOpener::Opens(signal),
        vec![
            Command::Start,
            Command::Discover {
                numbers: vec!["07700 900123".into()],
                found_before: vec![],
            },
        ],
    );

    assert!(seen.contains(&Seen::Discovered(vec![(
        "07700 900123".into(),
        format!("PNI:{pni}")
    )])));
}

// telepathy-signal keeps what it found before, rather than finding no one.
#[test]
fn a_failed_lookup_reports_nothing() {
    let signal = FakeSignal {
        discovery_fails: true,
        ..Default::default()
    };

    let seen = session(
        FakeOpener::Opens(signal),
        vec![
            Command::Start,
            Command::Discover {
                numbers: vec!["07700 900123".into()],
                found_before: vec![],
            },
        ],
    );

    assert!(!seen.iter().any(|seen| matches!(seen, Seen::Discovered(_))));
}

/// A reply from PEER answering our message to their phone number identity.
fn reply_to_our_pni_message(text: &str, sent_at: u64) -> Content {
    let mut content = text_from_peer(text, sent_at);
    content.metadata.pni_verified = Some(Pni::from(Uuid::parse_str(&PEER_PNI[4..]).unwrap()));
    content
}

const PEER_PNI: &str = "PNI:7c8d9e0f-1a2b-4c3d-8e4f-5a6b7c8d9e0f";

fn messages(seen: &[Seen]) -> Vec<&Incoming> {
    seen.iter()
        .filter_map(|seen| match seen {
            Seen::Message(message) => Some(message),
            _ => None,
        })
        .collect()
}

// The reply joins the chat we began at their phone number identity, and we
// write to their account from then on.
#[test]
fn a_reply_signed_by_the_phone_number_identity_joins_the_chat_begun_there() {
    let dir = tempfile::tempdir().unwrap();
    let signal = FakeSignal {
        arriving: vec![reply_to_our_pni_message("hi", 1_700_000_000_001)],
        ..Default::default()
    };

    let seen = session_linking(
        FakeOpener::Opens(signal.clone()),
        vec![
            Command::Start,
            Command::Send {
                recipient: PEER_PNI.into(),
                sent_at: 1_700_000_000_002,
                text: "hello again".into(),
                quote: None,
            },
        ],
        &dir.path().join("links"),
    );

    assert_eq!(messages(&seen)[0].sender, PEER_PNI);
    assert_eq!(signal.sent.borrow()[0].0, aci(PEER));
}

#[test]
fn linked_chats_are_remembered_across_sessions() {
    let dir = tempfile::tempdir().unwrap();
    let links = dir.path().join("links");
    session_linking(
        FakeOpener::Opens(FakeSignal {
            arriving: vec![reply_to_our_pni_message("hi", 1_700_000_000_001)],
            ..Default::default()
        }),
        vec![Command::Start],
        &links,
    );
    let later = FakeSignal {
        arriving: vec![text_from_peer("still there?", 1_700_000_000_003)],
        contacts: vec![Uuid::parse_str(PEER).unwrap()],
        ..Default::default()
    };

    let seen = session_linking(FakeOpener::Opens(later), vec![Command::Start], &links);

    assert!(seen.contains(&Seen::Listed(vec![PEER_PNI.into()])));
    assert_eq!(messages(&seen)[0].sender, PEER_PNI);
}

// A quote names its author by the chat they write from, as messages do,
// so that it names the message the UI keeps.
#[test]
fn a_quote_names_its_author_as_their_linked_chat() {
    let dir = tempfile::tempdir().unwrap();
    let links = dir.path().join("links");
    std::fs::write(&links, format!("{PEER_PNI} {PEER}\n")).unwrap();
    let signal = FakeSignal {
        arriving: vec![reply_from_peer("Sure", quoting(PEER, "Lunch?"))],
        contacts: vec![Uuid::parse_str(PEER).unwrap()],
        ..Default::default()
    };

    let seen = session_linking(FakeOpener::Opens(signal), vec![Command::Start], &links);

    assert_eq!(
        quotes(&seen)[0].as_ref().unwrap().author.as_deref(),
        Some(PEER_PNI)
    );
}

// Our reply to a message in a linked chat quotes its author by their
// account: the chat's PNI is no author the peer's app knows.
#[test]
fn our_quote_names_a_linked_chats_author_by_their_account() {
    let dir = tempfile::tempdir().unwrap();
    let links = dir.path().join("links");
    std::fs::write(&links, format!("{PEER_PNI} {PEER}\n")).unwrap();
    let signal = FakeSignal {
        contacts: vec![Uuid::parse_str(PEER).unwrap()],
        ..Default::default()
    };
    let command = Command::Send {
        recipient: PEER_PNI.into(),
        sent_at: 1_700_000_000_002,
        text: "Sure".into(),
        quote: Some(OutgoingQuote {
            author: PEER_PNI.into(),
            sent_at: 1_700_000_000_001,
            text: "Lunch?".into(),
        }),
    };

    session_linking(
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start, command],
        &links,
    );

    let sent = signal.sent.borrow();
    assert_eq!(
        sent[0].1.quote.as_ref().unwrap().author_aci.as_deref(),
        Some(PEER)
    );
}

// A number found first by its phone number identity and later as an account
// (once we hold the profile key) is one person: Signal says so.
#[test]
fn a_number_found_again_as_an_account_joins_the_chat_begun_at_its_pni() {
    let dir = tempfile::tempdir().unwrap();
    let signal = FakeSignal {
        on_signal: vec![(PEER_NUMBER.into(), aci(PEER))],
        arriving: vec![],
        ..Default::default()
    };

    let seen = session_linking(
        FakeOpener::Opens(signal.clone()),
        vec![
            Command::Start,
            Command::Discover {
                numbers: vec!["07700 900123".into()],
                found_before: vec![("07700 900123".into(), PEER_PNI.into())],
            },
            Command::Send {
                recipient: PEER_PNI.into(),
                sent_at: 1_700_000_000_002,
                text: "hello again".into(),
                quote: None,
            },
        ],
        &dir.path().join("links"),
    );

    assert!(seen.contains(&Seen::Discovered(vec![(
        "07700 900123".into(),
        PEER_PNI.into()
    )])));
    assert_eq!(signal.sent.borrow()[0].0, aci(PEER));
}

// Telepathy is told which chat each linked ID belongs to before anyone can
// ask for a chat, so a request for either ID opens the same one.
#[test]
fn the_links_are_told_before_connecting() {
    let dir = tempfile::tempdir().unwrap();
    let links = dir.path().join("links");
    std::fs::write(&links, format!("{PEER_PNI} {PEER}\n")).unwrap();

    let seen = session_linking(
        FakeOpener::Opens(FakeSignal::default()),
        vec![Command::Start],
        &links,
    );

    let linked = seen
        .iter()
        .position(|seen| *seen == Seen::Linked(vec![(PEER.into(), PEER_PNI.into())]));
    let connected = seen.iter().position(|seen| *seen == Seen::Connected);
    assert!(linked.is_some() && linked < connected);
}

#[test]
fn a_new_link_is_told() {
    let dir = tempfile::tempdir().unwrap();

    let seen = session_linking(
        FakeOpener::Opens(FakeSignal {
            on_signal: vec![(PEER_NUMBER.into(), aci(PEER))],
            ..Default::default()
        }),
        vec![
            Command::Start,
            Command::Discover {
                numbers: vec!["07700 900123".into()],
                found_before: vec![("07700 900123".into(), PEER_PNI.into())],
            },
        ],
        &dir.path().join("links"),
    );

    assert!(seen.contains(&Seen::Linked(vec![(PEER.into(), PEER_PNI.into())])));
}

// On a fresh install the address book's people are found by their phone
// number identities. Someone who writes first opens a chat at their account;
// once a later lookup finds their number as that account, their chat is the
// one at their number, which People knows them by (the history's two
// conversations are joined by telepathy-signal).
#[test]
fn someone_who_wrote_first_joins_the_chat_at_their_number_once_found() {
    let dir = tempfile::tempdir().unwrap();
    let links = dir.path().join("links");
    let first_day = session_linking(
        FakeOpener::Opens(FakeSignal {
            arriving: vec![text_from_peer("hi, it's me", 1_700_000_000_001)],
            on_signal: vec![(PEER_NUMBER.into(), pni(PEER_PNI))],
            ..Default::default()
        }),
        vec![
            Command::Start,
            Command::Discover {
                numbers: vec!["07700 900123".into()],
                found_before: vec![],
            },
        ],
        &links,
    );
    assert_eq!(messages(&first_day)[0].sender, PEER);
    let next_day = FakeSignal {
        on_signal: vec![(PEER_NUMBER.into(), aci(PEER))],
        ..Default::default()
    };

    let seen = session_linking(
        FakeOpener::Opens(next_day.clone()),
        vec![
            Command::Start,
            Command::Discover {
                numbers: vec!["07700 900123".into()],
                found_before: vec![("07700 900123".into(), PEER_PNI.into())],
            },
            Command::Send {
                recipient: PEER_PNI.into(),
                sent_at: 1_700_000_000_002,
                text: "from the address book".into(),
                quote: None,
            },
        ],
        &links,
    );

    assert!(seen.contains(&Seen::Discovered(vec![(
        "07700 900123".into(),
        PEER_PNI.into()
    )])));
    assert_eq!(next_day.sent.borrow()[0].0, aci(PEER));
    let later = session_linking(
        FakeOpener::Opens(FakeSignal {
            arriving: vec![text_from_peer("still me", 1_700_000_000_003)],
            ..Default::default()
        }),
        vec![Command::Start],
        &links,
    );
    assert_eq!(messages(&later)[0].sender, PEER_PNI);
}

const PEER_KEY: [u8; 32] = [5; 32];

/// A text message from PEER carrying their profile key.
fn hello_with_key(text: &str, sent_at: u64) -> Content {
    from_peer(
        sent_at,
        ContentBody::DataMessage(DataMessage {
            body: Some(text.into()),
            timestamp: Some(sent_at),
            profile_key: Some(PEER_KEY.to_vec()),
            ..Default::default()
        }),
    )
}

/// On a fresh install, as someone in the address book, found by their
/// phone number identity, writes first.
fn written_to_first(after_lookup: Vec<Content>) -> FakeSignal {
    FakeSignal {
        on_signal: vec![(PEER_NUMBER.into(), pni(PEER_PNI))],
        revealed: Some((PEER_NUMBER.into(), aci(PEER), PEER_KEY)),
        after_lookup,
        ..Default::default()
    }
}

fn discover_the_address_book() -> Command {
    Command::Discover {
        numbers: vec!["07700 900123".into()],
        found_before: vec![],
    }
}

// Their message brings their profile key: looking the numbers up again with
// it finds their number as their account, so it joins the chat at their
// number at once, not a day later.
#[test]
fn someone_who_writes_first_joins_their_address_book_entry_at_once() {
    let dir = tempfile::tempdir().unwrap();
    let signal = written_to_first(vec![hello_with_key("hi, it's me", 1_700_000_000_001)]);

    let seen = session_linking(
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start, discover_the_address_book()],
        &dir.path().join("links"),
    );

    assert_eq!(messages(&seen)[0].sender, PEER_PNI);
    assert_eq!(
        seen.iter()
            .rfind(|seen| matches!(seen, Seen::Discovered(_))),
        Some(&Seen::Discovered(vec![(
            "07700 900123".into(),
            PEER_PNI.into()
        )]))
    );
}

// We wrote first, to their phone number identity, before their account was
// linked (as after registering again, which starts without links). Their
// reply brings their profile key: it waits for the lookup that links them,
// and lands in the chat we began.
#[test]
fn a_reply_to_our_first_message_lands_in_the_chat_we_began() {
    let dir = tempfile::tempdir().unwrap();
    let signal = FakeSignal {
        ..written_to_first(vec![hello_with_key("hi, got it", 1_700_000_000_002)])
    };

    let seen = session_linking(
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start, discover_the_address_book()],
        &dir.path().join("links"),
    );

    assert_eq!(messages(&seen)[0].sender, PEER_PNI);
}

// A lookup that never answers holds the message only so long: it arrives,
// at their account, as it would have unlinked.
#[test]
fn a_reply_waits_for_its_lookup_only_so_long() {
    let dir = tempfile::tempdir().unwrap();
    let signal = FakeSignal {
        relookup_hangs: true,
        ..written_to_first(vec![hello_with_key("hi, got it", 1_700_000_000_002)])
    };

    let seen = session_on(
        true,
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start, discover_the_address_book()],
        None,
        Some(dir.path().join("links")),
    );

    assert_eq!(messages(&seen)[0].sender, PEER);
}

// A reply already waiting when we connect arrives before the address book
// is looked up: it waits for that lookup, and lands in the chat we began.
#[test]
fn a_reply_waiting_on_connecting_lands_in_the_chat_we_began() {
    let dir = tempfile::tempdir().unwrap();
    let signal = FakeSignal {
        arriving: vec![hello_with_key("hi, got it", 1_700_000_000_002)],
        ..written_to_first(vec![])
    };

    let seen = session_on(
        true,
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start, discover_the_address_book()],
        None,
        Some(dir.path().join("links")),
    );

    assert_eq!(messages(&seen)[0].sender, PEER_PNI);
}

// Without a lookup of the address book, a waiting reply is held only so
// long: it arrives, at their account.
#[test]
fn a_reply_waits_for_the_first_lookup_only_so_long() {
    let dir = tempfile::tempdir().unwrap();
    let signal = FakeSignal {
        arriving: vec![hello_with_key("hi, got it", 1_700_000_000_002)],
        ..written_to_first(vec![])
    };

    let seen = session_on(
        true,
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start],
        None,
        Some(dir.path().join("links")),
    );

    assert_eq!(messages(&seen)[0].sender, PEER);
}

#[test]
fn someone_writing_again_is_not_looked_up_for_again() {
    let dir = tempfile::tempdir().unwrap();
    let signal = written_to_first(vec![
        hello_with_key("hi, it's me", 1_700_000_000_001),
        hello_with_key("me again", 1_700_000_000_002),
    ]);

    session_linking(
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start, discover_the_address_book()],
        &dir.path().join("links"),
    );

    assert_eq!(signal.discovering.borrow().len(), 2);
}

// A reconnection within the day looks nothing up: what was found that day
// is handed over before connecting, so the lookup can still be repeated for
// a message waiting there.
#[test]
fn what_was_found_that_day_can_be_looked_up_again() {
    let dir = tempfile::tempdir().unwrap();
    let mut signal = written_to_first(vec![]);
    signal.arriving = vec![hello_with_key("hi, it's me", 1_700_000_000_001)];

    let seen = session_linking(
        FakeOpener::Opens(signal.clone()),
        vec![
            Command::Found {
                found: vec![("07700 900123".into(), PEER_PNI.into())],
            },
            Command::Start,
        ],
        &dir.path().join("links"),
    );

    assert_eq!(
        seen.iter()
            .rfind(|seen| matches!(seen, Seen::Discovered(_))),
        Some(&Seen::Discovered(vec![(
            "07700 900123".into(),
            PEER_PNI.into()
        )]))
    );
}

/// How often a session of a minute for `signal` synced the Storage Service.
fn storage_syncs(signal: FakeSignal, commands: Vec<Command>) -> usize {
    let synced = signal.storage_synced.clone();
    session_on(true, FakeOpener::Opens(signal), commands, None, None);
    synced.get()
}

/// After the first sync of the connection has been made.
const LATER: Option<std::time::Duration> = Some(std::time::Duration::from_secs(25));

#[test]
fn connecting_keeps_the_storage_once_settled() {
    assert_eq!(
        storage_syncs(FakeSignal::default(), vec![Command::Start]),
        1
    );
}

#[test]
fn a_connection_stopped_before_settling_keeps_nothing() {
    assert_eq!(
        storage_syncs(FakeSignal::default(), vec![Command::Start, Command::Stop]),
        0
    );
}

#[test]
fn a_group_new_to_the_connection_is_kept() {
    let signal = FakeSignal {
        arriving: vec![text_in_group("hello", 1_700_000_000_001)],
        arrive_after: LATER,
        contacts: vec![Uuid::parse_str(PEER).unwrap()],
        ..Default::default()
    };

    assert_eq!(storage_syncs(signal, vec![Command::Start]), 2);
}

#[test]
fn a_group_known_to_the_connection_is_not_kept_again() {
    let signal = FakeSignal {
        arriving: vec![text_in_group("hello", 1_700_000_000_001)],
        arrive_after: LATER,
        contacts: vec![Uuid::parse_str(PEER).unwrap()],
        group_keys: vec![GROUP_KEY.to_vec()],
        ..Default::default()
    };

    assert_eq!(storage_syncs(signal, vec![Command::Start]), 1);
}

#[test]
fn a_peer_new_to_the_connection_is_kept() {
    let signal = FakeSignal {
        arriving: vec![text_from_peer("hello", 1_700_000_000_001)],
        arrive_after: LATER,
        ..Default::default()
    };

    assert_eq!(storage_syncs(signal, vec![Command::Start]), 2);
}

#[test]
fn a_peer_known_to_the_connection_is_not_kept_again() {
    let signal = FakeSignal {
        arriving: vec![text_from_peer("hello", 1_700_000_000_001)],
        arrive_after: LATER,
        contacts: vec![Uuid::parse_str(PEER).unwrap()],
        ..Default::default()
    };

    assert_eq!(storage_syncs(signal, vec![Command::Start]), 1);
}

// Signal Desktop's QR code.
const DEVICE_LINK: &str = "sgnl://linkdevice?uuid=YWJjZGVmZ2hpamtsbW5vcA&pub_key=BQ%2Bkey";

fn our_devices() -> Vec<Device> {
    vec![
        Device {
            id: 1,
            name: String::new(),
            created: 1_700_000_000_000,
            last_seen: 1_700_000_100_000,
        },
        Device {
            id: 2,
            name: "Signal Desktop".into(),
            created: 1_700_000_050_000,
            last_seen: 1_700_000_090_000,
        },
    ]
}

fn link(url: &str) -> Command {
    Command::LinkDevice { url: url.into() }
}

#[test]
fn the_devices_are_listed() {
    let signal = FakeSignal {
        devices: our_devices(),
        ..Default::default()
    };

    let seen = session(
        FakeOpener::Opens(signal),
        vec![Command::Start, Command::ListDevices],
    );

    assert_eq!(seen.last(), Some(&Seen::Devices(our_devices())));
}

#[test]
fn linking_a_device_lists_the_devices_with_it() {
    let signal = FakeSignal {
        devices: our_devices(),
        ..Default::default()
    };

    let seen = session(
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start, link(DEVICE_LINK)],
    );

    assert_eq!(*signal.linking.borrow(), vec![DEVICE_LINK.to_string()]);
    assert_eq!(
        seen[seen.len() - 2..],
        [Seen::DeviceLinked(true), Seen::Devices(our_devices())]
    );
}

#[test]
fn a_link_signal_refuses_fails() {
    let signal = FakeSignal {
        link_fails: true,
        ..Default::default()
    };

    let seen = session(
        FakeOpener::Opens(signal),
        vec![Command::Start, link(DEVICE_LINK)],
    );

    assert_eq!(seen.last(), Some(&Seen::DeviceLinked(false)));
}

// Signal is not asked: any other code the camera reads is no device.
#[test]
fn a_code_that_is_no_device_link_fails() {
    let signal = FakeSignal::default();

    let seen = session(
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start, link("https://signal.org")],
    );

    assert!(signal.linking.borrow().is_empty());
    assert_eq!(seen.last(), Some(&Seen::DeviceLinked(false)));
}

#[test]
fn offline_no_device_is_linked() {
    let seen = session(
        FakeOpener::Fails(Failure::Unreachable),
        vec![Command::Start, link(DEVICE_LINK)],
    );

    assert_eq!(seen.last(), Some(&Seen::DeviceLinked(false)));
}

#[test]
fn unlinking_a_device_lists_the_devices_again() {
    let signal = FakeSignal {
        devices: our_devices(),
        ..Default::default()
    };

    let seen = session(
        FakeOpener::Opens(signal.clone()),
        vec![Command::Start, Command::UnlinkDevice { id: 2 }],
    );

    assert_eq!(*signal.unlinked.borrow(), vec![2]);
    assert_eq!(seen.last(), Some(&Seen::Devices(our_devices())));
}

/// What Signal gives this phone when we send a message on another of our
/// devices (Signal Desktop): a sync message from our own account with a
/// transcript of what was sent, and to whom.
fn sent_on_desktop(from: &str, destination: Option<&str>, sent: Sent) -> Content {
    let mut content = from_peer(
        sent.timestamp.unwrap_or_default(),
        ContentBody::SynchronizeMessage(SyncMessage {
            content: Some(SyncContent::Sent(Sent {
                destination_service_id: destination.map(str::to_owned),
                ..sent
            })),
            ..Default::default()
        }),
    );
    content.metadata.sender = aci(from);
    content.metadata.destination = aci(ME);
    content
}

fn transcript(sent_at: u64, message: DataMessage) -> Sent {
    Sent {
        timestamp: Some(sent_at),
        message: Some(DataMessage {
            timestamp: Some(sent_at),
            ..message
        }),
        ..Default::default()
    }
}

fn ours(chat: &str, group: Option<String>, sent_at: u64, text: &str, timer: u32) -> Seen {
    Seen::SentElsewhere(Incoming {
        sender: chat.into(),
        group,
        sent_at,
        text: text.into(),
        expire_timer: timer,
        files: Vec::new(),
        quote: None,
    })
}

fn text(body: &str) -> DataMessage {
    DataMessage {
        body: Some(body.into()),
        ..Default::default()
    }
}

// Our edit made on another device, as Signal gives this one its transcript.
fn edit_transcript(target: u64, message: DataMessage) -> Sent {
    Sent {
        timestamp: Some(1_700_000_300_000),
        edit_message: Some(EditMessage {
            target_sent_timestamp: Some(target),
            data_message: Some(DataMessage {
                timestamp: Some(1_700_000_300_000),
                ..message
            }),
        }),
        ..Default::default()
    }
}

// The history keeps our message where we sent it: an edit made on another
// device changes it there, named by its chat and when it was sent.
#[test]
fn our_edit_on_another_device_changes_our_message() {
    let signal = FakeSignal {
        arriving: vec![sent_on_desktop(
            ME,
            Some(PEER),
            edit_transcript(1_700_000_200_000, text("On my way, late")),
        )],
        ..Default::default()
    };

    let seen = session(FakeOpener::Opens(signal), vec![Command::Start]);

    assert!(seen.contains(&Seen::EditedElsewhere(
        PEER.into(),
        None,
        1_700_000_200_000,
        "On my way, late".into()
    )));
    assert!(!seen.iter().any(|seen| matches!(
        seen,
        Seen::Edited(..) | Seen::SentElsewhere(_) | Seen::Message(_)
    )));
}

fn delete_transcript(target: u64, group_v2: Option<GroupContextV2>) -> Sent {
    Sent {
        timestamp: Some(1_700_000_300_000),
        message: Some(DataMessage {
            delete: Some(Delete {
                target_sent_timestamp: Some(target),
            }),
            group_v2,
            timestamp: Some(1_700_000_300_000),
            ..Default::default()
        }),
        ..Default::default()
    }
}

// A delete for everyone made on another device takes our message out of the
// history, named by its chat and when it was sent.
#[test]
fn our_delete_on_another_device_removes_our_message() {
    let signal = FakeSignal {
        arriving: vec![sent_on_desktop(
            ME,
            Some(PEER),
            delete_transcript(1_700_000_200_000, None),
        )],
        ..Default::default()
    };

    let seen = session(FakeOpener::Opens(signal), vec![Command::Start]);

    assert!(seen.contains(&Seen::Deleted(PEER.into(), 1_700_000_200_000)));
    assert!(
        !seen
            .iter()
            .any(|seen| matches!(seen, Seen::SentElsewhere(_) | Seen::Message(_)))
    );
}

#[test]
fn our_delete_in_a_group_on_another_device_removes_it_from_the_group() {
    let signal = FakeSignal {
        arriving: vec![sent_on_desktop(
            ME,
            None,
            delete_transcript(
                1_700_000_200_000,
                Some(GroupContextV2 {
                    master_key: Some(GROUP_KEY.to_vec()),
                    revision: Some(5),
                    ..Default::default()
                }),
            ),
        )],
        ..Default::default()
    };

    let seen = session(FakeOpener::Opens(signal), vec![Command::Start]);

    assert!(seen.contains(&Seen::Deleted(
        group_id(&GROUP_KEY).unwrap(),
        1_700_000_200_000
    )));
}

#[test]
fn our_edit_in_a_group_on_another_device_changes_it_in_the_group() {
    let signal = FakeSignal {
        arriving: vec![sent_on_desktop(
            ME,
            None,
            edit_transcript(
                1_700_000_200_000,
                DataMessage {
                    group_v2: Some(GroupContextV2 {
                        master_key: Some(GROUP_KEY.to_vec()),
                        revision: Some(5),
                        ..Default::default()
                    }),
                    ..text("Tomorrow instead")
                },
            ),
        )],
        ..Default::default()
    };

    let seen = session(FakeOpener::Opens(signal), vec![Command::Start]);

    assert!(seen.contains(&Seen::EditedElsewhere(
        ME.into(),
        group_id(&GROUP_KEY),
        1_700_000_200_000,
        "Tomorrow instead".into()
    )));
}

#[test]
fn a_message_sent_on_desktop_shows_as_ours_in_its_chat() {
    let signal = FakeSignal {
        arriving: vec![sent_on_desktop(
            ME,
            Some(PEER),
            transcript(1_700_000_200_000, text("On my way")),
        )],
        ..Default::default()
    };

    let seen = session(FakeOpener::Opens(signal), vec![Command::Start]);

    assert!(seen.contains(&ours(PEER, None, 1_700_000_200_000, "On my way", 0)));
    assert!(!seen.iter().any(|seen| matches!(seen, Seen::Message(_))));
}

#[test]
fn a_message_sent_to_a_group_on_desktop_shows_in_the_group() {
    let signal = FakeSignal {
        arriving: vec![sent_on_desktop(
            ME,
            None,
            transcript(
                1_700_000_200_000,
                DataMessage {
                    group_v2: Some(GroupContextV2 {
                        master_key: Some(GROUP_KEY.to_vec()),
                        revision: Some(5),
                        ..Default::default()
                    }),
                    ..text("See you all")
                },
            ),
        )],
        ..Default::default()
    };

    let seen = session(FakeOpener::Opens(signal), vec![Command::Start]);

    assert!(seen.contains(&ours(
        ME,
        Some(group_id(&GROUP_KEY).unwrap()),
        1_700_000_200_000,
        "See you all",
        0
    )));
}

// A chat begun at a phone number identity keeps our messages under it.
#[test]
fn a_message_sent_on_desktop_to_a_number_identity_stays_in_its_chat() {
    let signal = FakeSignal {
        arriving: vec![sent_on_desktop(
            ME,
            Some(OUR_PNI),
            transcript(1_700_000_200_000, text("Hello")),
        )],
        ..Default::default()
    };

    let seen = session(FakeOpener::Opens(signal), vec![Command::Start]);

    assert!(seen.contains(&ours(OUR_PNI, None, 1_700_000_200_000, "Hello", 0)));
}

// Our copy of a disappearing message disappears on the phone too.
#[test]
fn a_disappearing_message_sent_on_desktop_expires_here_too() {
    let signal = FakeSignal {
        arriving: vec![sent_on_desktop(
            ME,
            Some(PEER),
            transcript(
                1_700_000_200_000,
                DataMessage {
                    expire_timer: Some(3600),
                    ..text("Secret")
                },
            ),
        )],
        ..Default::default()
    };

    let seen = session(FakeOpener::Opens(signal), vec![Command::Start]);

    assert!(seen.contains(&ours(PEER, None, 1_700_000_200_000, "Secret", 3600)));
    assert!(seen.contains(&Seen::Expiring(PEER.into(), 1_700_000_200_000, 3600)));
}

// Only our own devices tell us what we sent; a group's recipient update
// repeats a message already told.
#[test]
fn other_transcripts_are_not_ours_to_show() {
    let signal = FakeSignal {
        arriving: vec![
            sent_on_desktop(
                PEER,
                Some(PEER),
                transcript(1_700_000_200_000, text("Not mine")),
            ),
            sent_on_desktop(
                ME,
                Some(PEER),
                Sent {
                    is_recipient_update: Some(true),
                    ..transcript(1_700_000_300_000, text("Again"))
                },
            ),
        ],
        ..Default::default()
    };

    let seen = session(FakeOpener::Opens(signal), vec![Command::Start]);

    assert!(
        !seen
            .iter()
            .any(|seen| matches!(seen, Seen::SentElsewhere(_)))
    );
}

// Newer clients, Signal Desktop among them, name the recipient in binary only.
#[test]
fn a_message_sent_on_desktop_to_a_binary_recipient_shows_in_its_chat() {
    let signal = FakeSignal {
        arriving: vec![sent_on_desktop(
            ME,
            None,
            Sent {
                destination_service_id_binary: Some(aci(PEER).service_id_binary()),
                ..transcript(1_700_000_200_000, text("On my way"))
            },
        )],
        ..Default::default()
    };

    let seen = session(FakeOpener::Opens(signal), vec![Command::Start]);

    assert!(seen.contains(&ours(PEER, None, 1_700_000_200_000, "On my way", 0)));
}

/// What Signal gives this phone when we read messages on another of our
/// devices: a sync message from our own account naming each message read.
fn read_on_desktop(from: &str, read: Vec<Read>) -> Content {
    let mut content = from_peer(
        1_700_000_900_000,
        ContentBody::SynchronizeMessage(SyncMessage {
            read,
            ..Default::default()
        }),
    );
    content.metadata.sender = aci(from);
    content.metadata.destination = aci(ME);
    content
}

#[test]
fn messages_read_on_desktop_are_read_here() {
    let signal = FakeSignal {
        arriving: vec![read_on_desktop(
            ME,
            vec![
                Read {
                    sender_aci: Some(PEER.into()),
                    timestamp: Some(1_700_000_100_000),
                    ..Default::default()
                },
                // Newer clients name the author in binary only.
                Read {
                    sender_aci_binary: Some(aci(PEER).service_id_binary()),
                    timestamp: Some(1_700_000_200_000),
                    ..Default::default()
                },
            ],
        )],
        ..Default::default()
    };

    let seen = session(FakeOpener::Opens(signal), vec![Command::Start]);

    assert!(seen.contains(&Seen::ReadElsewhere(PEER.into(), 1_700_000_100_000)));
    assert!(seen.contains(&Seen::ReadElsewhere(PEER.into(), 1_700_000_200_000)));
}

#[test]
fn only_our_own_devices_tell_what_was_read() {
    let signal = FakeSignal {
        arriving: vec![read_on_desktop(
            PEER,
            vec![Read {
                sender_aci: Some(PEER.into()),
                timestamp: Some(1_700_000_100_000),
                ..Default::default()
            }],
        )],
        ..Default::default()
    };

    let seen = session(FakeOpener::Opens(signal), vec![Command::Start]);

    assert!(
        !seen
            .iter()
            .any(|seen| matches!(seen, Seen::ReadElsewhere(..)))
    );
}

fn reacting(emoji: &str, author: &str, target_sent_at: u64, remove: bool) -> DataMessage {
    DataMessage {
        reaction: Some(ReactionProto {
            emoji: Some(emoji.into()),
            remove: Some(remove),
            target_author_aci: Some(author.into()),
            target_sent_timestamp: Some(target_sent_at),
            ..Default::default()
        }),
        ..Default::default()
    }
}

// Our reaction made on Signal Desktop, in the peer's chat: its sender is the
// chat, as for a message sent there.
#[test]
fn a_reaction_made_on_desktop_is_ours_in_its_chat() {
    let signal = FakeSignal {
        arriving: vec![sent_on_desktop(
            ME,
            Some(PEER),
            transcript(
                1_700_000_300_000,
                reacting("👍", PEER, 1_700_000_100_000, false),
            ),
        )],
        ..Default::default()
    };

    let seen = session(FakeOpener::Opens(signal), vec![Command::Start]);

    assert!(seen.contains(&Seen::ReactedElsewhere(Reaction {
        sender: PEER.into(),
        group: None,
        sent_at: 1_700_000_300_000,
        emoji: "👍".into(),
        target_author: PEER.into(),
        target_sent_at: 1_700_000_100_000,
        expire_timer: 0,
    })));
    assert!(
        !seen
            .iter()
            .any(|seen| matches!(seen, Seen::Reacted(_) | Seen::SentElsewhere(_)))
    );
}

#[test]
fn a_reaction_made_on_desktop_in_a_group_is_ours_in_the_group() {
    let signal = FakeSignal {
        arriving: vec![sent_on_desktop(
            ME,
            None,
            transcript(
                1_700_000_300_000,
                DataMessage {
                    group_v2: Some(GroupContextV2 {
                        master_key: Some(GROUP_KEY.to_vec()),
                        revision: Some(5),
                        ..Default::default()
                    }),
                    ..reacting("❤️", ME, 1_700_000_100_000, false)
                },
            ),
        )],
        ..Default::default()
    };

    let seen = session(FakeOpener::Opens(signal), vec![Command::Start]);

    assert!(seen.contains(&Seen::ReactedElsewhere(Reaction {
        sender: ME.into(),
        group: Some(group_id(&GROUP_KEY).unwrap()),
        sent_at: 1_700_000_300_000,
        emoji: "❤️".into(),
        target_author: ME.into(),
        target_sent_at: 1_700_000_100_000,
        expire_timer: 0,
    })));
}

#[test]
fn a_reaction_taken_away_on_desktop_has_no_emoji() {
    let signal = FakeSignal {
        arriving: vec![sent_on_desktop(
            ME,
            Some(PEER),
            transcript(
                1_700_000_300_000,
                reacting("👍", PEER, 1_700_000_100_000, true),
            ),
        )],
        ..Default::default()
    };

    let seen = session(FakeOpener::Opens(signal), vec![Command::Start]);

    assert!(seen.iter().any(|seen| matches!(
        seen,
        Seen::ReactedElsewhere(reaction) if reaction.emoji.is_empty()
    )));
}

#[test]
fn a_peer_typing_reaches_telepathy_signal() {
    let signal = FakeSignal {
        arriving: vec![from_peer(
            1_700_000_400_000,
            ContentBody::TypingMessage(TypingMessage {
                timestamp: Some(1_700_000_400_000),
                action: Some(0),
                group_id: None,
            }),
        )],
        ..Default::default()
    };

    let seen = session(FakeOpener::Opens(signal), vec![Command::Start]);

    assert!(seen.contains(&Seen::Typing(Typing {
        sender: PEER.into(),
        group: None,
        started: true,
    })));
}

#[test]
fn our_typing_goes_to_the_peer() {
    let signal = FakeSignal::default();

    session(
        FakeOpener::Opens(signal.clone()),
        vec![
            Command::Start,
            Command::Typing {
                chat: PEER.into(),
                started: true,
            },
        ],
    );

    assert_eq!(
        *signal.typed.borrow(),
        vec![(Chat::Peer(Uuid::parse_str(PEER).unwrap()), true)]
    );
}

#[test]
fn our_typing_goes_to_a_stored_group() {
    let signal = FakeSignal {
        group: Some(book_club()),
        group_keys: vec![GROUP_KEY.to_vec()],
        ..Default::default()
    };

    session(
        FakeOpener::Opens(signal.clone()),
        vec![
            Command::Start,
            Command::Typing {
                chat: group_id(&GROUP_KEY).unwrap(),
                started: false,
            },
        ],
    );

    assert_eq!(
        *signal.typed.borrow(),
        vec![(Chat::Group(GROUP_KEY.to_vec()), false)]
    );
}

// Typing is no message to keep: offline, or to a chat not known, it is dropped.
#[test]
fn our_typing_to_an_unknown_chat_goes_nowhere() {
    let signal = FakeSignal::default();

    session(
        FakeOpener::Opens(signal.clone()),
        vec![
            Command::Typing {
                chat: PEER.into(),
                started: true,
            },
            Command::Start,
            Command::Typing {
                chat: group_id(&GROUP_KEY).unwrap(),
                started: true,
            },
        ],
    );

    assert!(signal.typed.borrow().is_empty());
}

// Typing is never told back, so what became of it goes to the log.
#[test]
fn what_became_of_our_typing_is_noted() {
    let seen = session(
        FakeOpener::Opens(FakeSignal::default()),
        vec![
            Command::Start,
            Command::Typing {
                chat: PEER.into(),
                started: true,
            },
            Command::Typing {
                chat: "no such chat".into(),
                started: true,
            },
        ],
    );

    assert!(seen.contains(&Seen::Note("typing sent".into())));
    assert!(seen.contains(&Seen::Note("typing: no chat".into())));
}

// Typing in the chat begun at a phone number identity goes to the account
// that answered it, as the chat's messages do.
#[test]
fn our_typing_in_a_linked_chat_goes_to_its_account() {
    let dir = tempfile::tempdir().unwrap();
    let signal = FakeSignal {
        arriving: vec![reply_to_our_pni_message("hi", 1_700_000_000_001)],
        ..Default::default()
    };

    session_linking(
        FakeOpener::Opens(signal.clone()),
        vec![
            Command::Start,
            Command::Typing {
                chat: PEER_PNI.into(),
                started: true,
            },
        ],
        &dir.path().join("links"),
    );

    assert_eq!(
        *signal.typed.borrow(),
        vec![(Chat::Peer(Uuid::parse_str(PEER).unwrap()), true)]
    );
}

// Reacting, replying and editing in the chat begun at a phone number
// identity go to the account that answered it, naming its messages by it.
#[test]
fn reactions_replies_and_edits_in_a_linked_chat_go_to_its_account() {
    let dir = tempfile::tempdir().unwrap();
    let signal = FakeSignal {
        arriving: vec![reply_to_our_pni_message("hi", 1_700_000_000_001)],
        ..Default::default()
    };
    let mut reaction = react(PEER_PNI, false);
    if let Command::SendReaction { reaction, .. } = &mut reaction {
        reaction.target_author = PEER_PNI.into();
    }

    session_linking(
        FakeOpener::Opens(signal.clone()),
        vec![
            Command::Start,
            reaction,
            Command::Send {
                recipient: PEER_PNI.into(),
                sent_at: 1_700_000_000_003,
                text: "Yes".into(),
                quote: our_quote_of(PEER_PNI),
            },
            edit_in(PEER_PNI),
        ],
        &dir.path().join("links"),
    );

    let sent = signal.sent.borrow();
    assert_eq!(sent.len(), 2);
    assert!(sent.iter().all(|(to, _, _)| *to == aci(PEER)));
    let reaction = sent[0].1.reaction.as_ref().unwrap();
    assert_eq!(reaction.target_author_aci.as_deref(), Some(PEER));
    let quote = sent[1].1.quote.as_ref().unwrap();
    assert_eq!(quote.author_aci.as_deref(), Some(PEER));
    assert_eq!(signal.edits.borrow()[0].0, Ok(aci(PEER)));
}

// A linked device starts with no contacts: Signal on the main phone sends
// them when asked.
#[test]
fn a_linked_device_without_contacts_asks_the_main_phone_for_them() {
    let signal = FakeSignal {
        linked_device: true,
        ..Default::default()
    };
    let requested = signal.contacts_requested.clone();

    session(FakeOpener::Opens(signal), vec![Command::Start]);

    assert_eq!(requested.get(), 1);
}

// The main phone keeps its contacts' profile keys in the Storage Service,
// not in the contacts it sends: once a linked device reads them there, the
// numbers found only by their phone number identities are looked up again
// and found as the accounts their chats join.
#[test]
fn a_linked_device_finds_peoples_accounts_with_the_keys_in_storage() {
    let dir = tempfile::tempdir().unwrap();
    let signal = FakeSignal {
        linked_device: true,
        contacts: vec![Uuid::parse_str(PEER).unwrap()],
        on_signal: vec![(PEER_NUMBER.into(), pni(PEER_PNI))],
        revealed: Some((PEER_NUMBER.into(), aci(PEER), PEER_KEY)),
        storage_key: Some(PEER_KEY),
        ..Default::default()
    };
    let discovering = signal.discovering.clone();

    let seen = session_linking(
        FakeOpener::Opens(signal),
        vec![
            Command::Start,
            Command::Discover {
                numbers: vec!["07700 900123".into()],
                found_before: vec![],
            },
        ],
        &dir.path().join("links"),
    );

    assert_eq!(discovering.borrow().len(), 2);
    assert!(seen.contains(&Seen::Linked(vec![(PEER.into(), PEER_PNI.into())])));
    assert!(seen.contains(&Seen::Note("profile keys from storage: 1 new".into())));
}

#[test]
fn a_linked_device_reads_the_storage_again_when_the_main_phone_changed_it() {
    use presage::libsignal_service::proto::SyncMessage;
    use presage::libsignal_service::proto::sync_message::{
        Content as Sync, FetchLatest, fetch_latest,
    };
    let changed = Content {
        body: ContentBody::SynchronizeMessage(SyncMessage {
            content: Some(Sync::FetchLatest(FetchLatest {
                r#type: Some(fetch_latest::Type::StorageManifest as i32),
            })),
            ..Default::default()
        }),
        ..from_peer(
            1_700_000_000_000,
            ContentBody::DataMessage(Default::default()),
        )
    };
    let changed = Content {
        metadata: Metadata {
            sender: aci(ME),
            ..changed.metadata
        },
        ..changed
    };
    let signal = FakeSignal {
        linked_device: true,
        contacts: vec![Uuid::parse_str(PEER).unwrap()],
        arriving: vec![changed],
        ..Default::default()
    };
    let reads = signal.storage_reads.clone();

    session(FakeOpener::Opens(signal), vec![Command::Start]);

    assert_eq!(reads.get(), 2);
}

#[test]
fn a_primary_device_does_not_read_its_contacts_from_storage() {
    let signal = FakeSignal::default();
    let reads = signal.storage_reads.clone();

    session(FakeOpener::Opens(signal), vec![Command::Start]);

    assert_eq!(reads.get(), 0);
}

#[test]
fn a_linked_device_with_contacts_does_not_ask_for_them() {
    let signal = FakeSignal {
        linked_device: true,
        contacts: vec![Uuid::parse_str(PEER).unwrap()],
        ..Default::default()
    };
    let requested = signal.contacts_requested.clone();

    session(FakeOpener::Opens(signal), vec![Command::Start]);

    assert_eq!(requested.get(), 0);
}

#[test]
fn a_primary_device_never_asks_for_contacts() {
    let signal = FakeSignal::default();
    let requested = signal.contacts_requested.clone();

    session(FakeOpener::Opens(signal), vec![Command::Start]);

    assert_eq!(requested.get(), 0);
}

#[test]
fn contacts_the_main_phone_sends_are_listed_and_named() {
    let signal = FakeSignal {
        linked_device: true,
        synced_contacts: Some(vec![Uuid::parse_str(PEER).unwrap()]),
        profile: Some(Rc::new(ada())),
        ..Default::default()
    };

    assert_eq!(
        session(FakeOpener::Opens(signal), vec![Command::Start])
            .into_iter()
            .filter(|seen| !matches!(seen, Seen::Note(..)))
            .collect::<Vec<_>>(),
        vec![
            Seen::Connected,
            Seen::Listed(vec![]),
            Seen::Listed(vec![PEER.into()]),
            Seen::Named(PEER.into(), ada_name()),
        ]
    );
}

// What became of the request shows in the log as counts, never who.
#[test]
fn asking_for_contacts_and_their_arrival_are_noted() {
    let signal = FakeSignal {
        linked_device: true,
        synced_contacts: Some(vec![Uuid::parse_str(PEER).unwrap()]),
        ..Default::default()
    };

    // The fake answers at once; which line comes first does not matter.
    let mut notes: Vec<String> = session(FakeOpener::Opens(signal), vec![Command::Start])
        .into_iter()
        .filter_map(|seen| match seen {
            Seen::Note(line) => Some(line),
            _ => None,
        })
        .collect();
    notes.sort();

    assert_eq!(
        notes,
        vec![
            "contacts from the main phone: 1 saved, complete".to_string(),
            "contacts requested".to_string(),
            "profile keys from storage: 0 new".to_string(),
        ]
    );
}
