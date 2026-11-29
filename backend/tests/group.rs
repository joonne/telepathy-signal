use presage::libsignal_service::prelude::{GroupMasterKey, GroupSecretParams};
use signal_backend::group::{group_id, title};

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
