use chrono::{TimeZone, Utc};
use presage::libsignal_service::content::SyncMessage;
use presage::libsignal_service::content::{Content, ContentBody, Metadata, ReceiptMessage};
use presage::libsignal_service::prelude::Uuid;
use presage::libsignal_service::proto::receipt_message::Type;
use presage::libsignal_service::proto::sync_message::Read;
use presage::libsignal_service::protocol::{Aci, DeviceId, ServiceId};
use signal_backend::receipt::{Kind, Receipt, read_sync, receipt};

const PEER: &str = "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a";
const ME: &str = "5e6f7a8b-9c0d-4e1f-a2b3-c4d5e6f7a8b9";

fn aci(uuid: &str) -> ServiceId {
    ServiceId::Aci(Aci::from(Uuid::parse_str(uuid).unwrap()))
}

fn receipt_from(sender: ServiceId, kind: Option<Type>, timestamps: &[u64]) -> Content {
    Content {
        metadata: Metadata {
            sender,
            destination: aci(ME),
            sender_device: DeviceId::new(1).unwrap(),
            pni_verified: None,
            client_timestamp: Utc.timestamp_millis_opt(1_700_000_009_000).unwrap(),
            server_timestamp: Utc.timestamp_millis_opt(1_700_000_009_100).unwrap(),
            needs_receipt: false,
            unidentified_sender: true,
            was_plaintext: false,
            server_guid: None,
        },
        body: ContentBody::ReceiptMessage(ReceiptMessage {
            r#type: kind.map(i32::from),
            timestamp: timestamps.to_vec(),
        }),
    }
}

#[test]
fn delivery_receipt_names_the_peer_and_the_messages() {
    let content = receipt_from(
        aci(PEER),
        Some(Type::Delivery),
        &[1_700_000_000_123, 1_700_000_000_456],
    );

    assert_eq!(
        receipt(&content),
        Some(Receipt {
            peer: PEER.to_owned(),
            kind: Kind::Delivered,
            sent_at: vec![1_700_000_000_123, 1_700_000_000_456],
        })
    );
}

#[test]
fn read_receipt_says_the_messages_were_read() {
    let content = receipt_from(aci(PEER), Some(Type::Read), &[1_700_000_000_123]);

    assert_eq!(
        receipt(&content).map(|receipt| receipt.kind),
        Some(Kind::Read)
    );
}

#[test]
fn viewed_receipts_are_left_out() {
    let content = receipt_from(aci(PEER), Some(Type::Viewed), &[1_700_000_000_123]);

    assert_eq!(receipt(&content), None);
}

// Our other devices, Signal Desktop among them, mark the message read too.
#[test]
fn reading_a_message_tells_our_other_devices() {
    let sync = read_sync(&aci(PEER), 1_700_000_000_123).unwrap();

    assert_eq!(
        sync,
        SyncMessage {
            read: vec![Read {
                sender_aci: Some(PEER.into()),
                timestamp: Some(1_700_000_000_123),
                ..Default::default()
            }],
            ..Default::default()
        }
    );
}

// A read sync names the author by account; a phone number identity is none.
#[test]
fn a_message_from_a_number_identity_tells_no_other_device() {
    let pni = ServiceId::parse_from_service_id_string("PNI:1a2b3c4d-5e6f-4a7b-8c9d-0e1f2a3b4c5d")
        .unwrap();

    assert_eq!(read_sync(&pni, 1_700_000_000_123), None);
}
