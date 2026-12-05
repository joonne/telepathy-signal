//! The scripted Signal that the C++ end-to-end tests run the back end with.
#![cfg(feature = "scripted")]

use presage::libsignal_service::content::ContentBody;
use presage::libsignal_service::protocol::ServiceId;
use signal_backend::scripted::Script;

const PEER: &str = "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a";

#[test]
fn a_scripted_message_comes_from_its_sender_with_its_text() {
    let script = Script::parse(&format!("message {PEER} 1700000000001 hello there\n"));

    assert_eq!(script.arriving.len(), 1);
    let content = &script.arriving[0];
    assert_eq!(
        content.metadata.sender,
        ServiceId::parse_from_service_id_string(PEER).unwrap()
    );
    let ContentBody::DataMessage(message) = &content.body else {
        panic!("not a data message");
    };
    assert_eq!(message.body.as_deref(), Some("hello there"));
    assert_eq!(message.timestamp, Some(1_700_000_000_001));
}

#[test]
fn lines_that_are_no_event_are_left_out() {
    assert!(
        Script::parse("nonsense\nmessage not-an-id 1 hi\n")
            .arriving
            .is_empty()
    );
}
