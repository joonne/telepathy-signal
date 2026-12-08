use signal_backend::lookups::{Lookup, Lookups};

const NUMBER: &str = "07700 900123";
const PNI: &str = "PNI:1a2b3c4d-5e6f-4a7b-8c9d-0e1f2a3b4c5d";
const ACI: &str = "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a";
const SENDER: &str = "5e6f7a8b-9c0d-4e1f-a2b3-c4d5e6f7a8b9";

fn after(found: &str) -> Lookups {
    let lookups = Lookups::default();
    lookups.done(Lookup {
        numbers: vec![NUMBER.into()],
        found: vec![(NUMBER.into(), found.into())],
    });
    lookups
}

#[test]
fn a_sender_not_found_is_looked_up_for_while_a_number_gave_only_its_pni() {
    assert_eq!(
        after(PNI).again_for(SENDER),
        Some(Lookup {
            numbers: vec![NUMBER.into()],
            found: vec![(NUMBER.into(), PNI.into())],
        })
    );
}

// Each lookup counts against the account's quota at Signal.
#[test]
fn a_sender_is_looked_up_for_once() {
    let lookups = after(PNI);
    lookups.again_for(SENDER);

    assert_eq!(lookups.again_for(SENDER), None);
}

#[test]
fn a_sender_found_already_is_not_looked_up_for() {
    let lookups = Lookups::default();
    lookups.done(Lookup {
        numbers: vec![NUMBER.into(), "07700 900124".into()],
        found: vec![
            (NUMBER.into(), PNI.into()),
            ("07700 900124".into(), SENDER.into()),
        ],
    });

    assert_eq!(lookups.again_for(SENDER), None);
}

#[test]
fn nothing_is_looked_up_again_when_every_number_gave_its_account() {
    assert_eq!(after(ACI).again_for(SENDER), None);
}

#[test]
fn nothing_is_looked_up_again_before_a_first_lookup() {
    assert_eq!(Lookups::default().again_for(SENDER), None);
}

#[test]
fn waiting_for_a_lookup_ends_once_one_is_done() {
    let lookups = Lookups::default();
    let runtime = tokio::runtime::Builder::new_current_thread()
        .build()
        .unwrap();

    runtime.block_on(async {
        let waiting = lookups.looked_up();
        lookups.done(Lookup {
            numbers: vec![],
            found: vec![],
        });
        waiting.await;
    });
}

#[test]
fn a_lookup_done_before_is_not_waited_for() {
    let lookups = after(PNI);
    let runtime = tokio::runtime::Builder::new_current_thread()
        .build()
        .unwrap();

    runtime.block_on(lookups.looked_up());
}
