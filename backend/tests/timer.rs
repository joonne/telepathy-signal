use chrono::{TimeZone, Utc};
use presage::libsignal_service::content::{
    Content, ContentBody, DataMessage, GroupContextV2, Metadata,
};
use presage::libsignal_service::prelude::Uuid;
use presage::libsignal_service::proto::data_message::Flags;
use presage::libsignal_service::protocol::{Aci, DeviceId, ServiceId};
use signal_backend::group::group_id;
use signal_backend::timer::{TimerChange, timer_change};

const PEER: &str = "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a";
const ME: &str = "5e6f7a8b-9c0d-4e1f-a2b3-c4d5e6f7a8b9";

fn aci(uuid: &str) -> ServiceId {
    ServiceId::Aci(Aci::from(Uuid::parse_str(uuid).unwrap()))
}

fn from_peer(message: DataMessage) -> Content {
    Content {
        metadata: Metadata {
            sender: aci(PEER),
            destination: aci(ME),
            sender_device: DeviceId::new(1).unwrap(),
            pni_verified: None,
            client_timestamp: Utc.timestamp_millis_opt(1_700_000_000_123).unwrap(),
            server_timestamp: Utc.timestamp_millis_opt(1_700_000_000_456).unwrap(),
            needs_receipt: false,
            unidentified_sender: true,
            was_plaintext: false,
            server_guid: None,
        },
        body: ContentBody::DataMessage(message),
    }
}

fn update(timer: Option<u32>) -> DataMessage {
    DataMessage {
        flags: Some(Flags::ExpirationTimerUpdate as u32),
        expire_timer: timer,
        timestamp: Some(1_700_000_000_123),
        ..Default::default()
    }
}

#[test]
fn a_timer_update_sets_the_chats_timer() {
    assert_eq!(
        timer_change(&from_peer(update(Some(604_800)))),
        Some(TimerChange {
            sender: PEER.into(),
            group: None,
            sent_at: 1_700_000_000_123,
            timer: 604_800,
        })
    );
}

#[test]
fn an_update_without_a_timer_turns_it_off() {
    assert_eq!(
        timer_change(&from_peer(update(None))).map(|change| change.timer),
        Some(0)
    );
}

#[test]
fn a_group_timer_update_names_the_group() {
    let message = DataMessage {
        group_v2: Some(GroupContextV2 {
            master_key: Some(vec![7; 32]),
            ..Default::default()
        }),
        ..update(Some(60))
    };

    assert_eq!(
        timer_change(&from_peer(message)).and_then(|change| change.group),
        group_id(&[7; 32])
    );
}

#[test]
fn other_messages_change_no_timer() {
    let text = DataMessage {
        body: Some("Hei".into()),
        expire_timer: Some(60),
        ..Default::default()
    };

    assert_eq!(timer_change(&from_peer(text)), None);
}
