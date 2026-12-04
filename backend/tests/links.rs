use signal_backend::links::{Kept, Links, kept};

const PNI: &str = "PNI:1a2b3c4d-5e6f-4a7b-8c9d-0e1f2a3b4c5d";
const ACI: &str = "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a";
const OTHER: &str = "5e6f7a8b-9c0d-4e1f-a2b3-c4d5e6f7a8b9";

fn linked() -> Links {
    let mut links = Links::default();
    links.link(PNI, ACI, Kept::Pni);
    links
}

fn kept_at_account() -> Links {
    let mut links = Links::default();
    links.link(PNI, ACI, Kept::Aci);
    links
}

// The chat began at the phone number identity: the account's messages go there.
#[test]
fn a_linked_account_is_known_by_the_chat_it_began_in() {
    assert_eq!(linked().chat(ACI), PNI);
    assert_eq!(linked().chat(OTHER), OTHER);
}

#[test]
fn a_linked_chat_is_written_to_at_its_account() {
    assert_eq!(linked().account(PNI), ACI);
    assert_eq!(linked().account(OTHER), OTHER);
}

#[test]
fn linking_tells_whether_anything_changed() {
    let mut links = linked();

    assert!(!links.link(PNI, ACI, Kept::Pni));
    assert!(links.link(PNI, ACI, Kept::Aci));
    assert!(links.link(PNI, OTHER, Kept::Pni));
    assert_eq!(links.account(PNI), OTHER);
    assert_eq!(links.chat(ACI), ACI);
}

// A chat that began at the account stays there: the PNI's events join it.
#[test]
fn a_chat_kept_at_the_account_takes_in_the_phone_number_identity() {
    assert_eq!(kept_at_account().chat(PNI), ACI);
    assert_eq!(kept_at_account().chat(ACI), ACI);
    assert_eq!(kept_at_account().account(PNI), ACI);
}

#[test]
fn links_survive_being_saved_and_read() {
    assert_eq!(Links::parse(&linked().serialize()), linked());
    assert_eq!(
        Links::parse(&kept_at_account().serialize()),
        kept_at_account()
    );
}

// Release 43 wrote PNI-kept links only, PNI first: they read as before.
#[test]
fn links_written_before_keeping_by_account_read_as_kept_at_the_pni() {
    assert_eq!(Links::parse(&format!("{PNI} {ACI}\n")), linked());
}

// Only a phone number identity can be linked, and only to an account.
#[test]
fn what_is_no_link_is_left_out() {
    let text = format!("{ACI} {OTHER}\nnonsense\n{PNI} {ACI}\n{PNI} {PNI}\n");

    assert_eq!(Links::parse(&text), linked());
}

// The chat stays where it began: at the account if it began first or alone.
#[test]
fn a_chat_is_kept_where_it_began() {
    assert_eq!(kept(Some(2), Some(1)), Kept::Aci);
    assert_eq!(kept(None, Some(1)), Kept::Aci);
    assert_eq!(kept(Some(1), Some(2)), Kept::Pni);
    assert_eq!(kept(Some(1), None), Kept::Pni);
    assert_eq!(kept(None, None), Kept::Pni);
}
