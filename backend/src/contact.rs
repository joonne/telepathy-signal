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

/// Our profile name, from the account's display name. A new account is named
/// after its number, which must not become our public name.
pub fn own_name(display_name: &str, account: &str) -> Option<Name> {
    let given = part(display_name)?;
    let compact = |text: &str| {
        text.chars()
            .filter(|c| !c.is_whitespace())
            .collect::<String>()
    };
    if compact(&given) == compact(account) {
        return None;
    }
    Some(Name {
        given,
        family: None,
    })
}
