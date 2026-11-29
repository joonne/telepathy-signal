use presage::libsignal_service::content::{Content, ContentBody, DataMessage, GroupContextV2};
use presage::libsignal_service::prelude::{GroupMasterKey, GroupSecretParams};

use crate::outgoing::SendFailure;

/// The group's public identifier, in hex. Telepathy and commhistory know a
/// group by it; the master key, which admits to the group, stays in Presage.
pub fn group_id(master_key: &[u8]) -> Option<String> {
    let master_key = GroupMasterKey::new(master_key.try_into().ok()?);
    let identifier = GroupSecretParams::derive_from_master_key(master_key).get_group_identifier();
    Some(
        identifier
            .iter()
            .map(|byte| format!("{byte:02x}"))
            .collect(),
    )
}

/// The group's title as Messages shows it; a blank one is none.
pub fn title(stored: &str) -> Option<String> {
    Some(stored.trim())
        .filter(|title| !title.is_empty())
        .map(Into::into)
}

/// The master key of the group a message went to. A secret: only for Presage.
pub fn master_key(content: &Content) -> Option<&[u8]> {
    let ContentBody::DataMessage(message) = &content.body else {
        return None;
    };
    message.group_v2.as_ref()?.master_key.as_deref()
}

/// A group as Presage stores it, as far as telepathy-signal needs it.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct StoredGroup {
    pub title: String,
    pub revision: u32,
    /// Seconds; 0 when the group has no disappearing messages.
    pub timer: u32,
    /// The members' ACIs, and the invitees' service IDs (ACI, or PNI:uuid).
    pub members: Vec<String>,
    pub invited: Vec<String>,
}

/// Our own service IDs, as Signal writes them.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Ids {
    pub aci: String,
    /// "PNI:" and the uuid.
    pub pni: String,
}

/// What we are in a group; the values of SIGNAL_GROUP_* in signal_backend.h.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[repr(i32)]
pub enum Membership {
    Member = 0,
    /// Invited by our account: we can accept.
    Invited = 1,
    /// Invited by our phone number's identity, which Presage cannot accept.
    InvitedByNumber = 2,
}

pub fn membership(group: &StoredGroup, ours: &Ids) -> Option<Membership> {
    if group.members.contains(&ours.aci) {
        Some(Membership::Member)
    } else if group.invited.contains(&ours.aci) {
        Some(Membership::Invited)
    } else if group.invited.contains(&ours.pni) {
        Some(Membership::InvitedByNumber)
    } else {
        None
    }
}

/// The text message to send to the group with this master key, with our
/// profile key. Presage would make a message in a disappearing group
/// disappear, which commhistory cannot do yet (milestone 6), so such groups
/// are refused.
pub fn group_outgoing(
    text: &str,
    sent_at: u64,
    master_key: &[u8],
    group: &StoredGroup,
    profile_key: [u8; 32],
) -> Result<DataMessage, SendFailure> {
    if group.timer > 0 {
        return Err(SendFailure::Permanent);
    }
    Ok(DataMessage {
        body: Some(text.to_owned()),
        timestamp: Some(sent_at),
        profile_key: Some(profile_key.to_vec()),
        group_v2: Some(GroupContextV2 {
            master_key: Some(master_key.to_vec()),
            revision: Some(group.revision),
            ..Default::default()
        }),
        ..Default::default()
    })
}

/// A group as the account page shows it.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct GroupInfo {
    /// The group's public identifier.
    pub id: String,
    /// Empty when the group has no title.
    pub title: String,
    pub membership: Membership,
}
