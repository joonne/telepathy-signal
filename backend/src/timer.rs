use presage::libsignal_service::content::{Content, ContentBody};
use presage::libsignal_service::proto::data_message::Flags;
use presage::libsignal_service::protocol::ServiceId;

use crate::group::group_id;

/// A peer set a chat's disappearing timer.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct TimerChange {
    /// The peer's ACI.
    pub sender: String,
    /// The group's public identifier; None for a chat with the peer.
    pub group: Option<String>,
    pub sent_at: u64,
    /// Seconds; 0 turns disappearing messages off.
    pub timer: u32,
}

pub fn timer_change(content: &Content) -> Option<TimerChange> {
    let ServiceId::Aci(sender) = content.metadata.sender else {
        return None;
    };
    let ContentBody::DataMessage(message) = &content.body else {
        return None;
    };
    if message.flags() & Flags::ExpirationTimerUpdate as u32 == 0 {
        return None;
    }
    let group = match &message.group_v2 {
        Some(context) => Some(group_id(context.master_key.as_deref()?)?),
        None => None,
    };
    Some(TimerChange {
        sender: sender.service_id_string(),
        group,
        sent_at: message.timestamp?,
        timer: message.expire_timer.unwrap_or(0),
    })
}
