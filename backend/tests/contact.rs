use presage::libsignal_service::Profile;
use presage::libsignal_service::profile_name::ProfileName;
use signal_backend::contact::{Name, name, own_name};

fn profile(name: Option<(&str, Option<&str>)>) -> Profile {
    Profile {
        name: name.map(|(given, family)| ProfileName {
            given_name: given.into(),
            family_name: family.map(Into::into),
        }),
        about: None,
        about_emoji: None,
        avatar: None,
        unrestricted_unidentified_access: false,
    }
}

#[test]
fn a_profile_names_its_owner() {
    assert_eq!(
        name(&profile(Some(("Ada", Some("Lovelace"))))),
        Some(Name {
            given: "Ada".into(),
            family: Some("Lovelace".into()),
        })
    );
}

#[test]
fn a_blank_family_name_is_no_family_name() {
    assert_eq!(
        name(&profile(Some(("Ada", Some(" "))))),
        Some(Name {
            given: "Ada".into(),
            family: None,
        })
    );
}

#[test]
fn a_profile_without_a_given_name_names_no_one() {
    assert_eq!(name(&profile(None)), None);
    assert_eq!(name(&profile(Some((" ", Some("Lovelace"))))), None);
}

#[test]
fn names_are_trimmed() {
    assert_eq!(
        name(&profile(Some((" Ada ", Some(" Lovelace\n"))))),
        Some(Name {
            given: "Ada".into(),
            family: Some("Lovelace".into()),
        })
    );
}

#[test]
fn our_profile_name_is_the_whole_display_name() {
    assert_eq!(
        own_name(" Ada Lovelace ", "+358401234567"),
        Some(Name {
            given: "Ada Lovelace".into(),
            family: None,
        })
    );
}

// The account plugin names a new account after its number, which must not
// become our public name.
#[test]
fn a_display_name_that_is_the_number_or_blank_is_no_name() {
    assert_eq!(own_name("+358401234567", "+358401234567"), None);
    assert_eq!(own_name(" +358 40 1234567 ", "+358401234567"), None);
    assert_eq!(own_name(" ", "+358401234567"), None);
}
