use presage::libsignal_service::content::{DataMessage, GroupContextV2};
use presage::libsignal_service::prelude::{GroupMasterKey, GroupSecretParams};
use signal_backend::group::{
    Ids, Membership, StoredGroup, group_id, group_outgoing, member_title, membership, title,
};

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
        description: String::new(),
        revision,
        timer,
        members: vec![],
        invited: vec![],
        roles: vec![],
    }
}

const ACI: &str = "5e6f7a8b-9c0d-4e1f-a2b3-c4d5e6f7a8b9";
const PNI: &str = "PNI:1a2b3c4d-5e6f-4a7b-8c9d-0e1f2a3b4c5d";

fn ours() -> Ids {
    Ids {
        aci: ACI.into(),
        pni: PNI.into(),
    }
}

fn with(members: &[&str], invited: &[&str]) -> StoredGroup {
    StoredGroup {
        members: members.iter().map(|id| id.to_string()).collect(),
        invited: invited.iter().map(|id| id.to_string()).collect(),
        ..stored(4, 0)
    }
}

#[test]
fn we_are_members_of_groups_that_list_our_account() {
    assert_eq!(
        membership(&with(&[ACI], &[]), &ours()),
        Some(Membership::Member)
    );
}

#[test]
fn an_invitation_names_our_account_or_our_number() {
    assert_eq!(
        membership(&with(&[], &[ACI]), &ours()),
        Some(Membership::Invited)
    );
    assert_eq!(
        membership(&with(&[], &[PNI]), &ours()),
        Some(Membership::InvitedByNumber)
    );
}

#[test]
fn a_group_without_us_is_not_ours() {
    assert_eq!(
        membership(
            &with(&["0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a"], &[]),
            &ours()
        ),
        None
    );
}

const OUR_KEY: [u8; 32] = [9; 32];

#[test]
fn a_group_message_carries_the_group_and_its_revision() {
    assert_eq!(
        group_outgoing("Hei", 1_700_000_000_123, &KEY, &stored(4, 0), OUR_KEY),
        DataMessage {
            body: Some("Hei".into()),
            timestamp: Some(1_700_000_000_123),
            profile_key: Some(OUR_KEY.to_vec()),
            group_v2: Some(GroupContextV2 {
                master_key: Some(KEY.to_vec()),
                revision: Some(4),
                ..Default::default()
            }),
            ..Default::default()
        }
    );
}

// Presage fills in the group's timer, as for a 1:1 chat.
#[test]
fn a_group_message_leaves_the_timer_to_presage() {
    let message = group_outgoing("Hei", 1_700_000_000_123, &KEY, &stored(4, 3600), OUR_KEY);

    assert_eq!(message.expire_timer, None);
}

// As Signal's apps show a member's label.
#[test]
fn a_labels_emoji_comes_before_its_text() {
    assert_eq!(member_title(Some("Fox"), Some("🦊")), "🦊 Fox");
}

#[test]
fn a_label_without_an_emoji_is_its_text() {
    assert_eq!(member_title(Some("Fox"), None), "Fox");
}
