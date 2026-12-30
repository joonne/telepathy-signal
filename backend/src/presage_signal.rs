//! The session's Signal account, through Presage and the store signal-register made.

use std::ffi::OsString;
use std::fs::Permissions;
use std::os::unix::fs::PermissionsExt;
use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

use futures_util::StreamExt;
use futures_util::stream::LocalBoxStream;
use presage::Manager;
use presage::libsignal_service::Profile;
use presage::libsignal_service::content::{
    AttachmentPointer, DataMessage, EditMessage, GroupContextV2, ReceiptMessage,
};
use presage::libsignal_service::prelude::phonenumber::Mode;
use presage::libsignal_service::prelude::{ProfileKey, Uuid};
use presage::libsignal_service::profile_name::ProfileName;

use presage::libsignal_service::groups_v2::Role;
use presage::libsignal_service::proto::receipt_message::Type;
use presage::libsignal_service::protocol::{Aci, ServiceId};
use presage::libsignal_service::push_service::ServiceError;
use presage::libsignal_service::sender::AttachmentSpec;
use presage::manager::{Registered, RegistrationType};
use presage::model::ServiceIdType;
use presage::model::identity::OnNewIdentity;
use presage::model::messages::Received;
use presage::store::{ContentsStore, Thread};
use presage_store_sqlite::SqliteStore;
use url::Url;

use crate::contact::Name;
use crate::device::Device;
use crate::group::{Ids, MemberRole, StoredGroup, member_title};
use crate::outgoing::{SendFailure, send_failure, typing_outcome};
use crate::quote::message_in;
use crate::receipt::read_sync;
use crate::session::{Arrival, Chat, Failure, Opener, Signal};
use crate::typing::typing_message;

/// The account's store: `<data home>/telepathy-signal/<account>/store.db3`, as
/// signal-register's `paths::store_root` and `prepare_store` lay it out.
/// An empty `XDG_DATA_HOME` counts as unset, as the XDG spec says.
pub fn store_path(
    xdg_data_home: Option<OsString>,
    home: Option<OsString>,
    account: &str,
) -> Option<PathBuf> {
    let data_home = match xdg_data_home.filter(|value| !value.is_empty()) {
        Some(data_home) => PathBuf::from(data_home),
        None => PathBuf::from(home?).join(".local/share"),
    };
    Some(
        data_home
            .join("telepathy-signal")
            .join(account)
            .join("store.db3"),
    )
}

/// An invitee's service ID as Signal writes it: an ACI, or "PNI:" and the uuid.
fn invitee_id(uuid: Uuid, kind: &ServiceIdType) -> String {
    match kind {
        ServiceIdType::AccountIdentity => ServiceId::Aci(uuid.into()).service_id_string(),
        ServiceIdType::PhoneNumberIdentity => ServiceId::Pni(uuid.into()).service_id_string(),
    }
}

/// Why the connection to Signal failed.
pub fn connection_failure<S: std::error::Error>(error: &presage::Error<S>) -> Failure {
    match error {
        presage::Error::NotYetRegisteredError
        | presage::Error::ServiceError(ServiceError::Unauthorized) => Failure::NotRegistered,
        _ => Failure::Unreachable,
    }
}

/// Opens the account registered in the store at a path.
pub struct PresageOpener {
    store: PathBuf,
}

impl PresageOpener {
    pub fn new(store: PathBuf) -> Self {
        PresageOpener { store }
    }
}

/// SQLite gives its journals the database's mode, so this keeps them private too.
fn make_private(store: &Path) {
    let mut journal = store.as_os_str().to_owned();
    journal.push("-wal");
    let mut shared = store.as_os_str().to_owned();
    shared.push("-shm");
    for file in [store.into(), PathBuf::from(journal), PathBuf::from(shared)] {
        // A journal that does not exist yet gets the store's mode.
        let _ = std::fs::set_permissions(file, Permissions::from_mode(0o600));
    }
}

impl Opener for PresageOpener {
    type Signal = Manager<SqliteStore, Registered>;

    async fn open(&self) -> Result<Self::Signal, Failure> {
        // Opening a store creates it: only signal-register may do that.
        if !self.store.is_file() {
            return Err(Failure::NotRegistered);
        }
        make_private(&self.store);
        let path = self.store.to_str().ok_or(Failure::NotRegistered)?;
        let store = SqliteStore::open_with_passphrase(path, None, OnNewIdentity::Trust)
            .await
            .map_err(|_| Failure::NotRegistered)?;
        Manager::load_registered(store)
            .await
            .map_err(|_| Failure::NotRegistered)
    }
}

/// Sends the peer a receipt of this kind for its message sent at `sent_at`.
async fn send_receipt(
    manager: &mut Manager<SqliteStore, Registered>,
    kind: Type,
    peer: ServiceId,
    sent_at: u64,
) -> Result<(), SendFailure> {
    let receipt = ReceiptMessage {
        r#type: Some(kind.into()),
        timestamp: vec![sent_at],
    };
    let now = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map_or(0, |since| since.as_millis() as u64);
    manager
        .send_message(peer, receipt, now)
        .await
        .map(drop)
        .map_err(|error| send_failure(&error))
}

impl Signal for Manager<SqliteStore, Registered> {
    async fn messages(&mut self) -> Result<LocalBoxStream<'static, Arrival>, Failure> {
        let received = self
            .receive_messages()
            .await
            .map_err(|error| connection_failure(&error))?;
        Ok(received
            .filter_map(|received| async move {
                match received {
                    Received::Content(content) => Some(Arrival::Content(content)),
                    Received::Contacts { complete, saved } => Some(Arrival::Contacts {
                        saved: saved.map(|saved| saved.len()),
                        complete,
                    }),
                    _ => None,
                }
            })
            .boxed_local())
    }

    fn is_linked_device(&self) -> bool {
        self.registration_type() == RegistrationType::Secondary
    }

    async fn request_contacts(&mut self) -> Result<(), Failure> {
        Manager::request_contacts(self)
            .await
            .map_err(|error| connection_failure(&error))
    }

    async fn chat_timer(&self, peer: &ServiceId) -> Option<(u32, u32)> {
        let ServiceId::Aci(aci) = peer else {
            return None;
        };
        let thread = Thread::Contact((*aci).into());
        self.store().expire_timer(&thread).await.ok().flatten()
    }

    async fn send(
        &mut self,
        peer: ServiceId,
        message: DataMessage,
        sent_at: u64,
    ) -> Result<(), SendFailure> {
        self.send_message(peer, message, sent_at)
            .await
            .map(drop)
            .map_err(|error| send_failure(&error))
    }

    async fn send_edit(
        &mut self,
        peer: ServiceId,
        edit: EditMessage,
        sent_at: u64,
    ) -> Result<(), SendFailure> {
        self.send_message(peer, edit, sent_at)
            .await
            .map(drop)
            .map_err(|error| send_failure(&error))
    }

    async fn send_edit_to_group(
        &mut self,
        master_key: &[u8],
        edit: EditMessage,
        sent_at: u64,
    ) -> Result<(), SendFailure> {
        self.send_message_to_group(master_key, edit, sent_at)
            .await
            .map(drop)
            .map_err(|error| send_failure(&error))
    }

    async fn acknowledge(&mut self, peer: ServiceId, sent_at: u64) -> Result<(), SendFailure> {
        send_receipt(self, Type::Delivery, peer, sent_at).await
    }

    async fn send_typing(&mut self, to: Chat, started: bool) -> String {
        let now = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .map_or(0, |since| since.as_millis() as u64);
        let sent = match to {
            Chat::Peer(peer) => self
                .send_message(
                    ServiceId::Aci(peer.into()),
                    typing_message(started, now, None),
                    now,
                )
                .await
                .map(drop),
            Chat::Group(key) => self
                .send_message_to_group(&key, typing_message(started, now, Some(&key)), now)
                .await
                .map(drop),
        };
        // Typing is not retried: a lost one only goes unseen, but say why.
        typing_outcome(&sent)
    }

    // The peer gets a read receipt; our other devices mark the message read.
    async fn mark_read(&mut self, peer: ServiceId, sent_at: u64) -> Result<(), SendFailure> {
        let receipt = send_receipt(self, Type::Read, peer, sent_at).await;
        if let Some(sync) = read_sync(&peer, sent_at) {
            let _ = self.send_sync_message(sync).await;
        }
        receipt
    }

    async fn profile(&mut self, peer: &ServiceId) -> Option<Profile> {
        let ServiceId::Aci(aci) = peer else {
            return None;
        };
        let key = self.store().profile_key(peer).await.ok().flatten()?;
        // Presage keeps the profile it fetches: later calls stay offline.
        self.retrieve_profile_by_uuid(*aci, key).await.ok()
    }

    async fn stored_name(&self, peer: &ServiceId) -> Option<String> {
        self.store()
            .contact_by_id(peer)
            .await
            .ok()
            .flatten()
            .map(|contact| contact.name)
            .filter(|name| !name.trim().is_empty())
    }

    async fn avatar(&mut self, peer: &ServiceId) -> Option<Vec<u8>> {
        let ServiceId::Aci(aci) = peer else {
            return None;
        };
        let key = self.store().profile_key(peer).await.ok().flatten()?;
        // Presage keeps the picture it fetches, as it keeps the profile.
        self.retrieve_profile_avatar_by_uuid((*aci).into(), key)
            .await
            .ok()
            .flatten()
    }

    async fn group_picture(&mut self, master_key: &[u8]) -> Option<Vec<u8>> {
        let revision = Signal::group(self, master_key).await?.revision;
        let context = GroupContextV2 {
            master_key: Some(master_key.to_vec()),
            revision: Some(revision),
            ..Default::default()
        };
        // Presage keeps the picture it fetches until the group changes.
        self.retrieve_group_avatar(context).await.ok().flatten()
    }

    fn profile_key(&self) -> [u8; 32] {
        self.registration_data().profile_key().bytes
    }

    async fn own_profile(&mut self) -> Option<Profile> {
        // Presage keeps the profile it fetches or uploads.
        self.retrieve_profile().await.ok()
    }

    async fn upload_profile(&mut self, name: &Name) -> Result<(), Failure> {
        let name = ProfileName {
            given_name: name.given.clone(),
            family_name: name.family.clone(),
        };
        self.update_profile(name, None, None)
            .await
            .map_err(|error| connection_failure(&error))
    }

    async fn contacts_from_storage(&mut self) -> Result<usize, Failure> {
        Manager::<SqliteStore, Registered>::contacts_from_storage(self)
            .await
            .map_err(|error| connection_failure(&error))
    }

    async fn sync_storage(&mut self) -> Result<(), Failure> {
        Manager::sync_storage(self)
            .await
            .map(|_| ())
            .map_err(|error| connection_failure(&error))
    }

    async fn download(&mut self, attachment: &AttachmentPointer) -> Option<Vec<u8>> {
        self.get_attachment(attachment).await.ok()
    }

    async fn upload(
        &mut self,
        files: Vec<(AttachmentSpec, Vec<u8>)>,
    ) -> Result<Vec<AttachmentPointer>, SendFailure> {
        let uploads = self
            .upload_attachments(files)
            .await
            .map_err(|error| send_failure(&error))?;
        // A file that did not go up is worth trying again.
        uploads
            .into_iter()
            .map(|upload| upload.map_err(|_| SendFailure::Temporary))
            .collect()
    }

    async fn contacts(&self) -> Vec<Uuid> {
        // A contact the store cannot read is left out, not the whole list.
        match self.store().contacts().await {
            Ok(contacts) => contacts.flatten().map(|contact| contact.uuid).collect(),
            Err(_) => Vec::new(),
        }
    }

    async fn group(&self, master_key: &[u8]) -> Option<StoredGroup> {
        let master_key = master_key.try_into().ok()?;
        let group = self.store().group(master_key).await.ok()??;
        Some(StoredGroup {
            title: group.title,
            description: group.description.unwrap_or_default(),
            revision: group.revision,
            timer: group
                .disappearing_messages_timer
                .map_or(0, |timer| timer.duration),
            members: group
                .members
                .iter()
                .map(|member| member.aci.service_id_string())
                .collect(),
            invited: group
                .pending_members
                .iter()
                .map(|invitee| invitee_id(invitee.uuid, &invitee.service_id_type))
                .collect(),
            roles: group
                .members
                .iter()
                .map(|member| MemberRole {
                    member: member.aci.service_id_string(),
                    admin: member.role == Role::Administrator,
                    title: member_title(member.label.as_deref(), member.label_emoji.as_deref()),
                })
                .filter(|role| role.admin || !role.title.is_empty())
                .collect(),
        })
    }

    async fn group_keys(&self) -> Vec<Vec<u8>> {
        // A group the store cannot read is left out, not the whole list.
        match self.store().groups().await {
            Ok(groups) => groups.flatten().map(|(key, _)| key.to_vec()).collect(),
            Err(_) => Vec::new(),
        }
    }

    async fn send_to_group(
        &mut self,
        master_key: &[u8],
        message: DataMessage,
        sent_at: u64,
    ) -> Result<(), SendFailure> {
        self.send_message_to_group(master_key, message, sent_at)
            .await
            .map(drop)
            .map_err(|error| send_failure(&error))
    }

    async fn forget(&mut self, chat: Chat, sent_at: u64) {
        let thread = match chat {
            Chat::Peer(peer) => Thread::Contact(ServiceId::Aci(peer.into())),
            Chat::Group(key) => match key.as_slice().try_into() {
                Ok(key) => Thread::Group(key),
                Err(_) => return,
            },
        };
        // The store is a handle on its database. Gone already is as good as deleted.
        let mut store = self.store().clone();
        let _ = store.delete_message(&thread, sent_at).await;
    }

    async fn message_by(&self, author: &str, sent_at: u64) -> Option<DataMessage> {
        let author = ServiceId::parse_from_service_id_string(author)?;
        let store = self.store();
        let thread = store
            .thread_for_sender_and_timestamp(&author, sent_at)
            .await
            .ok()??;
        let content = store.message(&thread, sent_at).await.ok()??;
        message_in(&content)
    }

    fn own_number(&self) -> String {
        self.registration_data()
            .phone_number
            .format()
            .mode(Mode::E164)
            .to_string()
    }

    async fn discover(
        &mut self,
        numbers: Vec<String>,
        also: Vec<(Aci, [u8; 32])>,
    ) -> Option<Vec<(String, ServiceId)>> {
        // Peers whose profile keys we hold come back as their accounts, so
        // their numbers join the chats we already have with them. A key given
        // may be newer than the store's.
        let mut known: Vec<(Aci, ProfileKey)> = also
            .into_iter()
            .map(|(aci, key)| (aci, ProfileKey::create(key)))
            .collect();
        for uuid in Signal::contacts(self).await {
            let aci = Aci::from(uuid);
            if known.iter().any(|(given, _)| *given == aci) {
                continue;
            }
            if let Ok(Some(key)) = self.store().profile_key(&aci.into()).await {
                known.push((aci, key));
            }
        }
        let found = self
            .discover_contacts(numbers.iter().map(String::as_str), known)
            .await
            .ok()?;
        Some(
            found
                .into_iter()
                .filter_map(|(number, account)| {
                    Some((number.format().mode(Mode::E164).to_string(), account?))
                })
                .collect(),
        )
    }

    fn own_ids(&self) -> Ids {
        let ids = &self.registration_data().service_ids;
        Ids {
            aci: ServiceId::Aci(ids.aci.into()).service_id_string(),
            pni: ServiceId::Pni(ids.pni.into()).service_id_string(),
        }
    }

    async fn accept_invitation(&mut self, master_key: &[u8], invitee: &str) -> Result<(), Failure> {
        let invitee =
            ServiceId::parse_from_service_id_string(invitee).ok_or(Failure::Unreachable)?;
        self.accept_group_invitation(master_key, invitee)
            .await
            .map_err(|error| connection_failure(&error))
    }

    async fn decline_invitation(
        &mut self,
        master_key: &[u8],
        invitee: &str,
    ) -> Result<(), Failure> {
        let invitee =
            ServiceId::parse_from_service_id_string(invitee).ok_or(Failure::Unreachable)?;
        self.decline_group_invitation(master_key, invitee)
            .await
            .map_err(|error| connection_failure(&error))
    }

    async fn devices(&self) -> Result<Vec<Device>, Failure> {
        let devices = Manager::devices(self)
            .await
            .map_err(|error| connection_failure(&error))?;
        Ok(devices
            .into_iter()
            .map(|device| Device {
                id: device.id.into(),
                name: device.name.unwrap_or_default(),
                // None are from before the epoch
                created: u64::try_from(device.created_at.timestamp_millis()).unwrap_or(0),
                last_seen: u64::try_from(device.last_seen.timestamp_millis()).unwrap_or(0),
            })
            .collect())
    }

    async fn link_device(&mut self, url: Url) -> Result<(), Failure> {
        self.link_secondary(url)
            .await
            .map_err(|error| connection_failure(&error))
    }

    async fn unlink_device(&mut self, id: u32) -> Result<(), Failure> {
        self.unlink_secondary(id)
            .await
            .map_err(|error| connection_failure(&error))
    }
}
