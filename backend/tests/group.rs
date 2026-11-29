use presage::libsignal_service::content::{DataMessage, GroupContextV2};
use presage::libsignal_service::prelude::{GroupMasterKey, GroupSecretParams};
use signal_backend::group::{StoredGroup, group_id, group_outgoing, title};
use signal_backend::outgoing::SendFailure;

const KEY: [u8; 32] = [7; 32];

fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|byte| format!("{byte:02x}")).collect()
}

#[test]
fn a_group_is_known_by_its_public_identifier() {
    let identifier =
        GroupSecretParams::derive_from_master_key(GroupMasterKey::new(KEY)).get_group_identifier();

    assert_eq!(group_id(&KEY), Some(hex(&identifier)));
}

// The master key admits to the group: it must never become an ID that
// commhistory stores.
#[test]
fn the_identifier_is_not_the_master_key() {
    assert_ne!(group_id(&KEY), Some(hex(&KEY)));
}

#[test]
fn a_malformed_master_key_identifies_no_group() {
    assert_eq!(group_id(&[7; 31]), None);
    assert_eq!(group_id(&[]), None);
}

#[test]
fn a_title_is_trimmed() {
    assert_eq!(title(" Book club\n"), Some("Book club".into()));
}

#[test]
fn a_blank_title_is_no_title() {
    assert_eq!(title(" "), None);
}

fn stored(revision: u32, timer: u32) -> StoredGroup {
    StoredGroup {
        title: "Book club".into(),
        revision,
        timer,
    }
}

const OUR_KEY: [u8; 32] = [9; 32];

#[test]
fn a_group_message_carries_the_group_and_its_revision() {
    assert_eq!(
        group_outgoing("Hei", 1_700_000_000_123, &KEY, &stored(4, 0), OUR_KEY),
        Ok(DataMessage {
            body: Some("Hei".into()),
            timestamp: Some(1_700_000_000_123),
            profile_key: Some(OUR_KEY.to_vec()),
            group_v2: Some(GroupContextV2 {
                master_key: Some(KEY.to_vec()),
                revision: Some(4),
                ..Default::default()
            }),
            ..Default::default()
        })
    );
}

// Presage would give the message the group's timer, which commhistory cannot
// honour yet (milestone 6).
#[test]
fn refuses_groups_with_disappearing_messages() {
    assert_eq!(
        group_outgoing("Hei", 1_700_000_000_123, &KEY, &stored(4, 3600), OUR_KEY),
        Err(SendFailure::Permanent)
    );
}
