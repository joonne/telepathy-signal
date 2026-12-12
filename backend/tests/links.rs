use signal_backend::links::Links;

const PNI: &str = "PNI:1a2b3c4d-5e6f-4a7b-8c9d-0e1f2a3b4c5d";
const ACI: &str = "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a";
const OTHER: &str = "5e6f7a8b-9c0d-4e1f-a2b3-c4d5e6f7a8b9";

fn linked() -> Links {
    let mut links = Links::default();
    links.link(PNI, ACI);
    links
}

// People knows the person by their number: the account's messages go to the
// chat at the phone number identity, wherever the chat began.
#[test]
fn a_linked_account_is_known_by_its_phone_number_identity() {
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

// Telepathy hears of each linked person by one ID: a request for the
// other is for the chat it is kept under.
#[test]
fn each_linked_id_is_listed_with_the_chat_it_is_kept_under() {
    let mut links = linked();
    links.link("PNI:9c8b7a6d-5e4f-4a3b-8c2d-1e0f9a8b7c6d", OTHER);

    assert_eq!(
        links.chats(),
        vec![
            (ACI.to_owned(), PNI.to_owned()),
            (
                OTHER.to_owned(),
                "PNI:9c8b7a6d-5e4f-4a3b-8c2d-1e0f9a8b7c6d".to_owned()
            ),
        ]
    );
}

#[test]
fn links_survive_being_saved_and_read() {
    assert_eq!(Links::parse(&linked().serialize()), linked());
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

// Releases 44 to 56 kept a chat begun at the account there, writing the
// account first. A link always keeps the chat at the phone number identity
// now, as People knows the person by their number.
#[test]
fn links_saved_as_kept_at_the_account_read_as_kept_at_the_pni() {
    assert_eq!(
        Links::parse(&format!(
            "{ACI} {PNI}
"
        )),
        linked()
    );
}
