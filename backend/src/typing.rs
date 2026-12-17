//! Typing: a peer tells when they start and stop writing to a chat.

use presage::libsignal_service::content::{Content, ContentBody, TypingMessage};
use presage::libsignal_service::proto::typing_message::Action;
use presage::libsignal_service::protocol::ServiceId;

use crate::group::group_identifier;

/// A peer started or stopped typing.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Typing {
    /// The peer's ACI.
    pub sender: String,
    /// The group's public identifier; None in a chat with us alone.
    pub group: Option<String>,
    pub started: bool,
}

/// The typing the content tells of; None for anything else.
pub fn typing(content: &Content) -> Option<Typing> {
    let ServiceId::Aci(_) = content.metadata.sender else {
        return None;
    };
    let ContentBody::TypingMessage(message) = &content.body else {
        return None;
    };
    let action = Action::try_from(message.action?).ok()?;
    Some(Typing {
        sender: content.metadata.sender.service_id_string(),
        group: message.group_id.as_deref().map(hex),
        started: action == Action::Started,
    })
}

/// A typing message names its group by its identifier's bytes; Telepathy
/// knows it in hex.
fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|byte| format!("{byte:02x}")).collect()
}

/// Our typing, started or stopped at `at`, to a peer or, given its master
/// key, in a group.
pub fn typing_message(started: bool, at: u64, master_key: Option<&[u8]>) -> TypingMessage {
    TypingMessage {
        timestamp: Some(at),
        action: Some(
            if started {
                Action::Started
            } else {
                Action::Stopped
            }
            .into(),
        ),
        group_id: master_key.and_then(group_identifier),
    }
}
