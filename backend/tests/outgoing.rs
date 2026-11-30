use presage::libsignal_service::content::DataMessage;
use presage::libsignal_service::prelude::Uuid;
use presage::libsignal_service::protocol::{Aci, ServiceId};
use signal_backend::outgoing::{SendFailure, outgoing, recipient};

const KEY: [u8; 32] = [9; 32];

#[test]
fn builds_a_text_message() {
    assert_eq!(
        outgoing("Hyvää päivää", 1_700_000_000_123, KEY),
        DataMessage {
            body: Some("Hyvää päivää".to_owned()),
            timestamp: Some(1_700_000_000_123),
            // Lets the peer read our profile, and add us to groups.
            profile_key: Some(KEY.to_vec()),
            ..Default::default()
        }
    );
}

// Presage fills in the chat's disappearing timer and its version; a timer
// set here would announce a timer change instead.
#[test]
fn leaves_the_disappearing_timer_to_presage() {
    let message = outgoing("Hei", 1_700_000_000_123, KEY);

    assert_eq!(message.expire_timer, None);
    assert_eq!(message.expire_timer_version, None);
}

#[test]
fn addresses_a_peer_by_aci() {
    let expected = Aci::from(Uuid::parse_str("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a").unwrap());

    assert_eq!(
        recipient("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a"),
        Ok(ServiceId::Aci(expected))
    );
}

#[test]
fn refuses_recipients_that_are_not_acis() {
    assert_eq!(recipient("+358401234567"), Err(SendFailure::Permanent));
    assert_eq!(
        recipient("PNI:0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a"),
        Err(SendFailure::Permanent)
    );
}
