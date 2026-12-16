//! The devices on our account: the phone is the primary, and others, such
//! as Signal Desktop, link to it.

use url::Url;

/// The link a device to add shows as a QR code,
/// `sgnl://linkdevice?uuid=…&pub_key=…`: where to send the account, and the
/// key to encrypt it with. Anything else is no device link.
pub fn link_url(text: &str) -> Option<Url> {
    let url = Url::parse(text.trim()).ok()?;
    let has = |key: &str| {
        url.query_pairs()
            .any(|(name, value)| name == key && !value.is_empty())
    };
    (url.scheme() == "sgnl"
        && url.host_str() == Some("linkdevice")
        && has("uuid")
        && has("pub_key"))
    .then_some(url)
}

/// A device on our account, as the account page lists it.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Device {
    /// Signal's number for it; the primary, this phone, is 1.
    pub id: u32,
    /// The name it gave itself; empty when it has none.
    pub name: String,
    /// When it was linked and last seen, in milliseconds since the epoch.
    pub created: u64,
    pub last_seen: u64,
}
