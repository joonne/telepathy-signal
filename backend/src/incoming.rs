use presage::libsignal_service::content::{Content, ContentBody, SyncMessage};
use presage::libsignal_service::proto::sync_message::{Content as SyncContent, Sent, fetch_latest};
use presage::libsignal_service::protocol::ServiceId;

use presage::libsignal_service::content::AttachmentPointer;

use crate::attachment::{kind, placeholder};
use crate::group::group_id;
use crate::quote::IncomingQuote;

/// A text message from a Signal peer, to us or to a group, as telepathy-signal
/// takes it.
#[derive(Debug, PartialEq, Eq)]
pub struct Incoming {
    /// The peer's ACI.
    pub sender: String,
    /// The group's public identifier; None for a message to us alone.
    pub group: Option<String>,
    /// Milliseconds since the epoch; identifies the message to Signal.
    pub sent_at: u64,
    pub text: String,
    /// Seconds; 0 when the chat has no disappearing messages.
    pub expire_timer: u32,
    /// The attachments saved on the phone, in the order sent.
    pub files: Vec<SavedFile>,
    /// What the message quotes, when it is a reply.
    pub quote: Option<IncomingQuote>,
}

/// An attachment saved on the phone: where, and its MIME type.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct SavedFile {
    pub path: String,
    pub content_type: String,
}

/// A peer's message: peers write from their account (ACI).
pub fn incoming(content: &Content) -> Option<Incoming> {
    let ServiceId::Aci(_) = content.metadata.sender else {
        return None;
    };
    message(content)
}

/// Our message sent on another of our devices, such as Signal Desktop, from
/// the transcript Signal gives this one: as a message whose sender is the
/// chat it went to (a peer's service ID; for a group, our own account, with
/// the group in its message). Transcripts from anyone but our own account,
/// and a group's recipient updates, which repeat a message, are none.
pub fn sent_elsewhere(content: &Content, own: &ServiceId) -> Option<Content> {
    if content.metadata.sender != *own {
        return None;
    }
    let ContentBody::SynchronizeMessage(SyncMessage {
        content: Some(SyncContent::Sent(sent)),
        ..
    }) = &content.body
    else {
        return None;
    };
    if sent.is_recipient_update() {
        return None;
    }
    // A transcript brings our message, or our edit of one
    let (group, body) = match (&sent.message, &sent.edit_message) {
        (Some(message), _) => (
            message.group_v2.is_some(),
            ContentBody::DataMessage(message.clone()),
        ),
        (None, Some(edit)) => (
            edit.data_message
                .as_ref()
                .is_some_and(|message| message.group_v2.is_some()),
            ContentBody::EditMessage(edit.clone()),
        ),
        (None, None) => return None,
    };
    let chat = if group { *own } else { recipient(sent)? };
    let mut metadata = content.metadata.clone();
    metadata.sender = chat;
    Some(Content { metadata, body })
}

/// Whether our other device says it changed the Storage Service: a main
/// phone does, for its linked devices to read it again.
pub fn storage_changed_elsewhere(content: &Content, own: &ServiceId) -> bool {
    if content.metadata.sender != *own {
        return false;
    }
    let ContentBody::SynchronizeMessage(sync) = &content.body else {
        return false;
    };
    matches!(
        &sync.content,
        Some(SyncContent::FetchLatest(latest))
            if latest.r#type == Some(fetch_latest::Type::StorageManifest as i32)
    )
}

/// Whom a transcript's message went to, given as text or, by newer clients,
/// in binary.
fn recipient(sent: &Sent) -> Option<ServiceId> {
    match (
        sent.destination_service_id.as_deref(),
        sent.destination_service_id_binary.as_deref(),
    ) {
        (Some(text), _) => ServiceId::parse_from_service_id_string(text),
        (None, Some(bytes)) => ServiceId::parse_from_service_id_binary(bytes),
        (None, None) => None,
    }
}

/// The message a content holds, from its sender.
pub fn message(content: &Content) -> Option<Incoming> {
    let sender = content.metadata.sender;
    let ContentBody::DataMessage(message) = &content.body else {
        return None;
    };
    // Story replies have no place in a chat.
    if message.story_context.is_some() {
        return None;
    }
    let group = match &message.group_v2 {
        Some(context) => Some(group_id(context.master_key.as_deref()?)?),
        None => None,
    };
    Some(Incoming {
        sender: sender.service_id_string(),
        group,
        sent_at: match message.timestamp {
            Some(timestamp) => timestamp,
            None => u64::try_from(content.metadata.client_timestamp.timestamp_millis()).ok()?,
        },
        text: message_text(message.body.as_deref(), &message.attachments)?,
        expire_timer: message.expire_timer.unwrap_or(0),
        files: Vec::new(),
        quote: None,
    })
}

/// The text, then a line for each attachment; None when there is neither.
fn message_text(body: Option<&str>, attachments: &[AttachmentPointer]) -> Option<String> {
    compose(
        body,
        attachments
            .iter()
            .map(|attachment| placeholder(kind(attachment)).to_owned())
            .collect(),
    )
}

/// The text, then the attachments' lines; None when there is neither.
pub fn compose(body: Option<&str>, lines: Vec<String>) -> Option<String> {
    let lines: Vec<String> = body
        .filter(|body| !body.is_empty())
        .map(str::to_owned)
        .into_iter()
        .chain(lines)
        .collect();
    (!lines.is_empty()).then(|| lines.join("\n"))
}
