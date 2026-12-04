use signal_backend::links::Links;

const PNI: &str = "PNI:1a2b3c4d-5e6f-4a7b-8c9d-0e1f2a3b4c5d";
const ACI: &str = "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a";
const OTHER: &str = "5e6f7a8b-9c0d-4e1f-a2b3-c4d5e6f7a8b9";

fn linked() -> Links {
    let mut links = Links::default();
    links.link(PNI, ACI);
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

    assert!(!links.link(PNI, ACI));
    assert!(links.link(PNI, OTHER));
    assert_eq!(links.account(PNI), OTHER);
    assert_eq!(links.chat(ACI), ACI);
}

#[test]
fn links_survive_being_saved_and_read() {
    assert_eq!(Links::parse(&linked().serialize()), linked());
}

// Only a phone number identity can be linked, and only to an account.
#[test]
fn what_is_no_link_is_left_out() {
    let text = format!("{ACI} {PNI}\nnonsense\n{PNI} {ACI}\n");

    assert_eq!(Links::parse(&text), linked());
}
