use presage::libsignal_service::content::{Content, ContentBody};
use presage::libsignal_service::prelude::{GroupMasterKey, GroupSecretParams};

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
