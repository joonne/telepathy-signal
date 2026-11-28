use presage::libsignal_service::content::{Content, ContentBody};
use presage::libsignal_service::proto::receipt_message::Type;
use presage::libsignal_service::protocol::ServiceId;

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
