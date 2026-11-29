use presage::libsignal_service::Profile;

/// A peer's name as their Signal profile gives it.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Name {
    pub given: String,
    pub family: Option<String>,
}

fn part(text: &str) -> Option<String> {
    Some(text.trim())
        .filter(|part| !part.is_empty())
        .map(Into::into)
}

/// Signal requires a given name; the family name is optional.
pub fn name(profile: &Profile) -> Option<Name> {
    let name = profile.name.as_ref()?;
    Some(Name {
        given: part(&name.given_name)?,
        family: name.family_name.as_deref().and_then(part),
    })
}
