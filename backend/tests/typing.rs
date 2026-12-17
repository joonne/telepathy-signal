use chrono::{TimeZone, Utc};
use presage::libsignal_service::content::{Content, ContentBody, Metadata, TypingMessage};
use presage::libsignal_service::prelude::Uuid;
use presage::libsignal_service::proto::typing_message::Action;
use presage::libsignal_service::protocol::{Aci, DeviceId, ServiceId};
use signal_backend::group::group_id;
use signal_backend::typing::{Typing, typing, typing_message};

const PEER: &str = "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a";
const ME: &str = "5e6f7a8b-9c0d-4e1f-a2b3-c4d5e6f7a8b9";
const AT: u64 = 1_700_000_005_000;
const GROUP_KEY: [u8; 32] = [7; 32];

fn aci(uuid: &str) -> ServiceId {
    ServiceId::Aci(Aci::from(Uuid::parse_str(uuid).unwrap()))
}

fn from(sender: ServiceId, action: Option<Action>, group: Option<Vec<u8>>) -> Content {
    Content {
        metadata: Metadata {
            sender,
            destination: aci(ME),
            sender_device: DeviceId::new(1).unwrap(),
            pni_verified: None,
            client_timestamp: Utc.timestamp_millis_opt(AT as i64).unwrap(),
            server_timestamp: Utc.timestamp_millis_opt(AT as i64).unwrap(),
            needs_receipt: false,
            unidentified_sender: true,
            was_plaintext: false,
            server_guid: None,
        },
        body: ContentBody::TypingMessage(TypingMessage {
            timestamp: Some(AT),
            action: action.map(Into::into),
            group_id: group,
        }),
    }
}

/// The group's identifier as a typing message carries it: in bytes.
fn group_bytes() -> Vec<u8> {
    let hex = group_id(&GROUP_KEY).unwrap();
    (0..hex.len())
        .step_by(2)
        .map(|i| u8::from_str_radix(&hex[i..i + 2], 16).unwrap())
        .collect()
}

#[test]
fn a_peer_starts_typing_to_us() {
    assert_eq!(
        typing(&from(aci(PEER), Some(Action::Started), None)),
        Some(Typing {
            sender: PEER.into(),
            group: None,
            started: true,
        })
    );
}

#[test]
fn a_peer_stops_typing_in_a_group() {
    assert_eq!(
        typing(&from(aci(PEER), Some(Action::Stopped), Some(group_bytes()))),
        Some(Typing {
            sender: PEER.into(),
            group: group_id(&GROUP_KEY),
            started: false,
        })
    );
}

#[test]
fn a_typing_message_without_an_action_is_none() {
    assert_eq!(typing(&from(aci(PEER), None, None)), None);
}

#[test]
fn our_typing_to_a_peer_names_no_group() {
    assert_eq!(
        typing_message(true, AT, None),
        TypingMessage {
            timestamp: Some(AT),
            action: Some(Action::Started.into()),
            group_id: None,
        }
    );
}

// Signal names the group by its identifier, not by the key that admits to it.
#[test]
fn our_typing_in_a_group_names_it_by_its_identifier() {
    assert_eq!(
        typing_message(false, AT, Some(&GROUP_KEY)),
        TypingMessage {
            timestamp: Some(AT),
            action: Some(Action::Stopped.into()),
            group_id: Some(group_bytes()),
        }
    );
}
