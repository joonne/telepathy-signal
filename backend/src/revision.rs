//! Edits and deletes for everyone: a peer changing a message they sent.
//! Presage keeps its own store up to date; these tell the history.

use presage::libsignal_service::content::{Content, ContentBody, DataMessage, EditMessage};
use presage::libsignal_service::proto::data_message::Delete;
use presage::libsignal_service::protocol::ServiceId;

use crate::attachment::{kind, placeholder};
use crate::group::group_id;
use crate::incoming::{Incoming, compose};
use crate::quote::{Quoted, quote_in};

/// An edited message: its new text, under the original's timestamp, and the
/// message it quotes.
#[derive(Debug, PartialEq, Eq)]
pub struct Edit {
    pub message: Incoming,
    pub quote: Option<Quoted>,
}

#[derive(Debug, PartialEq, Eq)]
pub enum Revision {
    Edited(Edit),
    /// The sender deleted their message sent at `sent_at` for everyone.
    Deleted {
        sender: String,
        sent_at: u64,
    },
}

/// The edit or delete the content makes; None for anything else.
pub fn revision(content: &Content) -> Option<Revision> {
    let ServiceId::Aci(sender) = content.metadata.sender else {
        return None;
    };
    let sender = sender.service_id_string();
    match &content.body {
        ContentBody::EditMessage(EditMessage {
            target_sent_timestamp: Some(sent_at),
            data_message: Some(message),
        }) => edited(sender, *sent_at, message).map(Revision::Edited),
        ContentBody::DataMessage(DataMessage {
            delete:
                Some(Delete {
                    target_sent_timestamp: Some(sent_at),
                }),
            ..
        }) => Some(Revision::Deleted {
            sender,
            sent_at: *sent_at,
        }),
        _ => None,
    }
}

/// Our edit made on another device, from its transcript as `sent_elsewhere`
/// gives it: named by the chat it was made in (a peer's ACI or PNI, or our
/// own account for a group).
pub fn edited_elsewhere(sent: &Content) -> Option<Edit> {
    match &sent.body {
        ContentBody::EditMessage(EditMessage {
            target_sent_timestamp: Some(sent_at),
            data_message: Some(message),
        }) => edited(sent.metadata.sender.service_id_string(), *sent_at, message),
        _ => None,
    }
}

/// Our delete for everyone made on another device, from its transcript as
/// `sent_elsewhere` gives it: the chat our message is named by (the peer, or
/// the group) and when it was sent.
pub fn deleted_elsewhere(sent: &Content) -> Option<(String, u64)> {
    let ContentBody::DataMessage(DataMessage {
        delete: Some(Delete {
            target_sent_timestamp: Some(sent_at),
        }),
        group_v2,
        ..
    }) = &sent.body
    else {
        return None;
    };
    let chat = match group_v2 {
        Some(context) => group_id(context.master_key.as_deref()?)?,
        None => sent.metadata.sender.service_id_string(),
    };
    Some((chat, *sent_at))
}

/// The original's attachments were saved when it came: an edit only names
/// them again.
fn edited(sender: String, sent_at: u64, message: &DataMessage) -> Option<Edit> {
    let group = match &message.group_v2 {
        Some(context) => Some(group_id(context.master_key.as_deref()?)?),
        None => None,
    };
    let lines = message
        .attachments
        .iter()
        .map(|attachment| placeholder(kind(attachment)).to_owned())
        .collect();
    Some(Edit {
        message: Incoming {
            sender,
            group,
            sent_at,
            text: compose(message.body.as_deref(), lines)?,
            expire_timer: message.expire_timer.unwrap_or(0),
            files: Vec::new(),
            quote: None,
        },
        quote: quote_in(message),
    })
}
