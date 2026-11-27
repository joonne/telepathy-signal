use presage::libsignal_service::content::{Content, ContentBody};
use presage::libsignal_service::protocol::ServiceId;

/// A 1:1 text message from a Signal peer, as telepathy-signal takes it.
#[derive(Debug, PartialEq, Eq)]
pub struct Incoming {
    /// The peer's ACI.
    pub sender: String,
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
    // Groups come later; story replies have no place in a chat.
    if message.group_v2.is_some() || message.story_context.is_some() {
        return None;
    }
    Some(Incoming {
        sender: sender.service_id_string(),
        sent_at: match message.timestamp {
            Some(timestamp) => timestamp,
            None => u64::try_from(content.metadata.client_timestamp.timestamp_millis()).ok()?,
        },
        text: message.body.clone().filter(|body| !body.is_empty())?,
        expire_timer: message.expire_timer.unwrap_or(0),
    })
}
