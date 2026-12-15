use presage::libsignal_service::content::{Content, ContentBody};
use presage::libsignal_service::protocol::ServiceId;

use presage::libsignal_service::content::AttachmentPointer;

use crate::attachment::{kind, placeholder};
use crate::group::group_id;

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
}

/// An attachment saved on the phone: where, and its MIME type.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct SavedFile {
    pub path: String,
    pub content_type: String,
}

pub fn incoming(content: &Content) -> Option<Incoming> {
    let ServiceId::Aci(sender) = content.metadata.sender else {
        return None;
    };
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
