//! Reactions: Messages has no reaction view, so telepathy-signal tells of
//! them with a silent line in the conversation.

use presage::libsignal_service::content::{Content, ContentBody};
use presage::libsignal_service::protocol::ServiceId;

use crate::group::group_id;
use crate::quote::aci_of;

/// A peer reacted to a message.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Reaction {
    /// The reactor's ACI.
    pub sender: String,
    /// The group's public identifier; None in a chat with us alone.
    pub group: Option<String>,
    /// When the reaction was sent, in milliseconds since the epoch.
    pub sent_at: u64,
    pub emoji: String,
    /// The ACI of the reacted message's author, and when it was sent.
    pub target_author: String,
    pub target_sent_at: u64,
    /// The chat's disappearing timer in seconds; 0 when it has none.
    pub expire_timer: u32,
}

/// The reaction the content brings; None for anything else, or a removed
/// reaction, which leaves the line its reaction made.
pub fn reaction(content: &Content) -> Option<Reaction> {
    let ServiceId::Aci(sender) = content.metadata.sender else {
        return None;
    };
    let ContentBody::DataMessage(message) = &content.body else {
        return None;
    };
    let reaction = message.reaction.as_ref()?;
    if reaction.remove() {
        return None;
    }
    let group = match &message.group_v2 {
        Some(context) => Some(group_id(context.master_key.as_deref()?)?),
        None => None,
    };
    Some(Reaction {
        sender: sender.service_id_string(),
        group,
        sent_at: message.timestamp?,
        emoji: reaction.emoji.clone().filter(|emoji| !emoji.is_empty())?,
        target_author: aci_of(
            reaction.target_author_aci.as_deref(),
            reaction.target_author_aci_binary.as_deref(),
        )?,
        target_sent_at: reaction.target_sent_timestamp?,
        expire_timer: message.expire_timer.unwrap_or(0),
    })
}
