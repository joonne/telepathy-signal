use presage::libsignal_service::content::{Content, ContentBody};
use presage::libsignal_service::protocol::ServiceId;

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
        text: message.body.clone().filter(|body| !body.is_empty())?,
        expire_timer: message.expire_timer.unwrap_or(0),
    })
}
