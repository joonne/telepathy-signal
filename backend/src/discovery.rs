use presage::libsignal_service::prelude::phonenumber::{self, Mode, metadata::DATABASE};

/// An address book number in the international form Signal looks up
/// (`+<country><number>`). Numbers written without a country code take the
/// country of our own number, `own`, which is in that form already.
pub fn e164(raw: &str, own: &str) -> Option<String> {
    let code = phonenumber::parse(None, own).ok()?.code().value();
    // A country code's first region is its main one (44: GB, 1: US).
    let country = DATABASE.region(&code)?.first()?.parse().ok();
    let number = phonenumber::parse(country, raw).ok()?;
    Some(number.format().mode(Mode::E164).to_string())
}
