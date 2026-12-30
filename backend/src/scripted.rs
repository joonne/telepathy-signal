//! A scripted Signal in place of Presage's connection, for telepathy-signal's
//! C++ end-to-end tests: they run the real back end through its C interface
//! with what Signal would deliver written in a script, one event per line:
//!
//! ```text
//! message <sender service ID> <sent at, ms> <text>
//! ```
//!
//! Sends succeed; everything else is empty.

use std::path::PathBuf;

use chrono::{TimeZone, Utc};
use futures_util::stream::{self, LocalBoxStream, StreamExt};
use presage::libsignal_service::Profile;
use presage::libsignal_service::content::{
    AttachmentPointer, Content, ContentBody, DataMessage, EditMessage, Metadata,
};
use presage::libsignal_service::prelude::Uuid;
use presage::libsignal_service::protocol::{Aci, DeviceId, ServiceId};
use presage::libsignal_service::sender::AttachmentSpec;
use url::Url;

use crate::contact::Name;
use crate::device::Device;
use crate::group::{Ids, StoredGroup};
use crate::outgoing::SendFailure;
use crate::session::{Arrival, Chat, Failure, Opener, Signal};

/// Our own account in the script's world.
const OUR_ACI: &str = "5e6f7a8b-9c0d-4e1f-a2b3-c4d5e6f7a8b9";
const OUR_PNI: &str = "PNI:1a2b3c4d-5e6f-4a7b-8c9d-0e1f2a3b4c5d";
// In Ofcom's range for drama.
const OUR_NUMBER: &str = "+447700900456";

#[derive(Debug, Default, Clone)]
pub struct Script {
    pub arriving: Vec<Content>,
}

impl Script {
    pub fn parse(text: &str) -> Self {
        Script {
            arriving: text.lines().filter_map(message).collect(),
        }
    }
}

/// `message <sender> <sent at> <text>`
fn message(line: &str) -> Option<Content> {
    let mut parts = line.splitn(4, ' ');
    if parts.next()? != "message" {
        return None;
    }
    let sender = ServiceId::parse_from_service_id_string(parts.next()?)?;
    let sent_at: u64 = parts.next()?.parse().ok()?;
    let text = parts.next().unwrap_or_default();
    let at = Utc
        .timestamp_millis_opt(i64::try_from(sent_at).ok()?)
        .single()?;
    Some(Content {
        metadata: Metadata {
            sender,
            destination: ServiceId::parse_from_service_id_string(OUR_ACI)?,
            sender_device: DeviceId::new(1).ok()?,
            pni_verified: None,
            client_timestamp: at,
            server_timestamp: at,
            needs_receipt: true,
            unidentified_sender: true,
            was_plaintext: false,
            server_guid: None,
        },
        body: ContentBody::DataMessage(DataMessage {
            body: Some(text.to_owned()),
            timestamp: Some(sent_at),
            ..Default::default()
        }),
    })
}

/// Opens the script at `path`; a missing one is an empty script.
pub struct ScriptedOpener {
    pub path: PathBuf,
}

impl Opener for ScriptedOpener {
    type Signal = ScriptedSignal;

    async fn open(&self) -> Result<ScriptedSignal, Failure> {
        let text = std::fs::read_to_string(&self.path).unwrap_or_default();
        Ok(ScriptedSignal {
            script: Script::parse(&text),
        })
    }
}

#[derive(Clone)]
pub struct ScriptedSignal {
    script: Script,
}

impl Signal for ScriptedSignal {
    async fn messages(&mut self) -> Result<LocalBoxStream<'static, Arrival>, Failure> {
        // The script's messages, then an open connection with nothing new.
        Ok(stream::iter(self.script.arriving.clone())
            .map(|content| Arrival::Content(Box::new(content)))
            .chain(stream::pending())
            .boxed_local())
    }

    fn is_linked_device(&self) -> bool {
        false
    }

    async fn request_contacts(&mut self) -> Result<(), Failure> {
        Ok(())
    }

    async fn contacts_from_storage(&mut self) -> Result<usize, Failure> {
        Ok(0)
    }

    async fn chat_timer(&self, _peer: &ServiceId) -> Option<(u32, u32)> {
        None
    }

    async fn send(
        &mut self,
        _peer: ServiceId,
        _message: DataMessage,
        _sent_at: u64,
    ) -> Result<(), SendFailure> {
        Ok(())
    }

    async fn acknowledge(&mut self, _peer: ServiceId, _sent_at: u64) -> Result<(), SendFailure> {
        Ok(())
    }

    async fn mark_read(&mut self, _peer: ServiceId, _sent_at: u64) -> Result<(), SendFailure> {
        Ok(())
    }

    async fn send_typing(&mut self, _to: Chat, _started: bool) -> String {
        "typing sent".into()
    }

    async fn profile(&mut self, _peer: &ServiceId) -> Option<Profile> {
        None
    }

    async fn stored_name(&self, _peer: &ServiceId) -> Option<String> {
        None
    }

    async fn avatar(&mut self, _peer: &ServiceId) -> Option<Vec<u8>> {
        None
    }

    async fn group_picture(&mut self, _master_key: &[u8]) -> Option<Vec<u8>> {
        None
    }

    fn profile_key(&self) -> [u8; 32] {
        [0; 32]
    }

    async fn download(&mut self, _attachment: &AttachmentPointer) -> Option<Vec<u8>> {
        None
    }

    async fn upload(
        &mut self,
        _files: Vec<(AttachmentSpec, Vec<u8>)>,
    ) -> Result<Vec<AttachmentPointer>, SendFailure> {
        Err(SendFailure::Permanent)
    }

    async fn own_profile(&mut self) -> Option<Profile> {
        None
    }

    async fn upload_profile(&mut self, _name: &Name) -> Result<(), Failure> {
        Ok(())
    }

    async fn sync_storage(&mut self) -> Result<(), Failure> {
        Ok(())
    }

    async fn contacts(&self) -> Vec<Uuid> {
        Vec::new()
    }

    async fn group(&self, _master_key: &[u8]) -> Option<StoredGroup> {
        None
    }

    async fn group_keys(&self) -> Vec<Vec<u8>> {
        Vec::new()
    }

    async fn send_to_group(
        &mut self,
        _master_key: &[u8],
        _message: DataMessage,
        _sent_at: u64,
    ) -> Result<(), SendFailure> {
        Err(SendFailure::Permanent)
    }

    async fn send_edit(
        &mut self,
        _peer: ServiceId,
        _edit: EditMessage,
        _sent_at: u64,
    ) -> Result<(), SendFailure> {
        Ok(())
    }

    async fn send_edit_to_group(
        &mut self,
        _master_key: &[u8],
        _edit: EditMessage,
        _sent_at: u64,
    ) -> Result<(), SendFailure> {
        Err(SendFailure::Permanent)
    }

    async fn forget(&mut self, _chat: Chat, _sent_at: u64) {}

    async fn message_by(&self, _author: &str, _sent_at: u64) -> Option<DataMessage> {
        None
    }

    fn own_ids(&self) -> Ids {
        Ids {
            aci: OUR_ACI.into(),
            pni: OUR_PNI.into(),
        }
    }

    fn own_number(&self) -> String {
        OUR_NUMBER.into()
    }

    async fn discover(
        &mut self,
        _numbers: Vec<String>,
        _known: Vec<(Aci, [u8; 32])>,
    ) -> Option<Vec<(String, ServiceId)>> {
        Some(Vec::new())
    }

    async fn accept_invitation(
        &mut self,
        _master_key: &[u8],
        _invitee: &str,
    ) -> Result<(), Failure> {
        Ok(())
    }

    async fn decline_invitation(
        &mut self,
        _master_key: &[u8],
        _invitee: &str,
    ) -> Result<(), Failure> {
        Ok(())
    }

    async fn devices(&self) -> Result<Vec<Device>, Failure> {
        Ok(Vec::new())
    }

    async fn link_device(&mut self, _url: Url) -> Result<(), Failure> {
        Ok(())
    }

    async fn unlink_device(&mut self, _id: u32) -> Result<(), Failure> {
        Ok(())
    }
}
