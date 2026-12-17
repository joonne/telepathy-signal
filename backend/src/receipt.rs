use presage::libsignal_service::content::{Content, ContentBody, SyncMessage};
use presage::libsignal_service::proto::receipt_message::Type;
use presage::libsignal_service::proto::sync_message::Read;
use presage::libsignal_service::protocol::ServiceId;

use crate::quote::aci_of;

/// What became of our messages; the values of SIGNAL_RECEIPT_* in signal_backend.h.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[repr(i32)]
pub enum Kind {
    Delivered = 0,
    Read = 1,
}

/// A peer's phone got, or the peer read, these messages of ours.
#[derive(Debug, PartialEq, Eq)]
pub struct Receipt {
    /// The peer's ACI.
    pub peer: String,
    pub kind: Kind,
    /// The Signal timestamps of the messages.
    pub sent_at: Vec<u64>,
}

pub fn receipt(content: &Content) -> Option<Receipt> {
    let ServiceId::Aci(peer) = content.metadata.sender else {
        return None;
    };
    let ContentBody::ReceiptMessage(receipt) = &content.body else {
        return None;
    };
    // A viewed receipt is about media, which telepathy-signal does not show.
    let kind = match receipt.r#type() {
        Type::Delivery => Kind::Delivered,
        Type::Read => Kind::Read,
        Type::Viewed => return None,
    };
    Some(Receipt {
        peer: peer.service_id_string(),
        kind,
        sent_at: receipt.timestamp.clone(),
    })
}

/// What tells our other devices that the user read this message from its
/// author here; none for an author known only by phone number identity, as
/// Signal names the author by account (ACI).
pub fn read_sync(author: &ServiceId, sent_at: u64) -> Option<SyncMessage> {
    let ServiceId::Aci(_) = author else {
        return None;
    };
    Some(SyncMessage {
        read: vec![Read {
            sender_aci: Some(author.service_id_string()),
            timestamp: Some(sent_at),
            ..Default::default()
        }],
        ..Default::default()
    })
}

/// The messages the user read on another of our devices, as each one's
/// author (ACI) and Signal timestamp, from a read sync; none from anyone but
/// our own account.
pub fn read_elsewhere(content: &Content, own: &ServiceId) -> Vec<(String, u64)> {
    if content.metadata.sender != *own {
        return Vec::new();
    }
    let ContentBody::SynchronizeMessage(sync) = &content.body else {
        return Vec::new();
    };
    sync.read
        .iter()
        .filter_map(|read| {
            Some((
                aci_of(
                    read.sender_aci.as_deref(),
                    read.sender_aci_binary.as_deref(),
                )?,
                read.timestamp?,
            ))
        })
        .collect()
}
