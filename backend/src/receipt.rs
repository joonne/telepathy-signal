use presage::libsignal_service::content::{Content, ContentBody};
use presage::libsignal_service::proto::receipt_message::Type;
use presage::libsignal_service::protocol::ServiceId;

/// A peer's phone got these messages of ours.
#[derive(Debug, PartialEq, Eq)]
pub struct Delivered {
    /// The peer's ACI.
    pub peer: String,
    /// The Signal timestamps of the messages.
    pub sent_at: Vec<u64>,
}

pub fn delivered(content: &Content) -> Option<Delivered> {
    let ServiceId::Aci(peer) = content.metadata.sender else {
        return None;
    };
    let ContentBody::ReceiptMessage(receipt) = &content.body else {
        return None;
    };
    if receipt.r#type() != Type::Delivery {
        return None;
    }
    Some(Delivered {
        peer: peer.service_id_string(),
        sent_at: receipt.timestamp.clone(),
    })
}
