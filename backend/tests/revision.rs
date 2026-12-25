use chrono::{TimeZone, Utc};
use presage::libsignal_service::content::{
    AttachmentPointer, Content, ContentBody, DataMessage, EditMessage, GroupContextV2, Metadata,
};
use presage::libsignal_service::prelude::Uuid;
use presage::libsignal_service::proto::data_message::{Delete, Quote};
use presage::libsignal_service::protocol::{Aci, DeviceId, ServiceId};
use signal_backend::group::group_id;
use signal_backend::incoming::Incoming;
use signal_backend::quote::Quoted;
use signal_backend::revision::{Edit, Revision, revision};

const PEER: &str = "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a";
const ME: &str = "5e6f7a8b-9c0d-4e1f-a2b3-c4d5e6f7a8b9";
const ORIGINAL: u64 = 1_700_000_000_123;
const EDITED_AT: u64 = 1_700_000_005_000;

fn aci(uuid: &str) -> ServiceId {
    ServiceId::Aci(Aci::from(Uuid::parse_str(uuid).unwrap()))
}

fn from_peer(body: ContentBody) -> Content {
    Content {
        metadata: Metadata {
            sender: aci(PEER),
            destination: aci(ME),
            sender_device: DeviceId::new(1).unwrap(),
            pni_verified: None,
            client_timestamp: Utc.timestamp_millis_opt(EDITED_AT as i64).unwrap(),
            server_timestamp: Utc.timestamp_millis_opt(EDITED_AT as i64).unwrap(),
            needs_receipt: true,
            unidentified_sender: true,
            was_plaintext: false,
            server_guid: None,
        },
        body,
    }
}

fn edit(target: Option<u64>, message: DataMessage) -> Content {
    from_peer(ContentBody::EditMessage(EditMessage {
        target_sent_timestamp: target,
        data_message: Some(message),
    }))
}

fn new_text(body: &str) -> DataMessage {
    DataMessage {
        body: Some(body.to_owned()),
        timestamp: Some(EDITED_AT),
        ..Default::default()
    }
}

// The edit names the original by its timestamp, which identifies it in the
// history.
#[test]
fn an_edit_gives_the_new_text_of_the_original() {
    assert_eq!(
        revision(&edit(Some(ORIGINAL), new_text("See you at seven"))),
        Some(Revision::Edited(Edit {
            message: Incoming {
                sender: PEER.to_owned(),
                group: None,
                sent_at: ORIGINAL,
                text: "See you at seven".to_owned(),
                expire_timer: 0,
                files: Vec::new(),
                quote: None,
            },
            quote: None,
        }))
    );
}

// The edit's attachments are the original's, saved already: they are only
// named again.
#[test]
fn an_edited_message_keeps_its_attachments_lines() {
    let message = DataMessage {
        attachments: vec![AttachmentPointer {
            content_type: Some("image/jpeg".to_owned()),
            ..Default::default()
        }],
        ..new_text("Katso tätä")
    };

    let Some(Revision::Edited(edited)) = revision(&edit(Some(ORIGINAL), message)) else {
        panic!("not an edit");
    };
    assert_eq!(edited.message.text, "Katso tätä\n[image]");
}

#[test]
fn an_edit_in_a_group_names_the_group() {
    let key = [7u8; 32];
    let message = DataMessage {
        group_v2: Some(GroupContextV2 {
            master_key: Some(key.to_vec()),
            ..Default::default()
        }),
        ..new_text("Korjattu")
    };

    let Some(Revision::Edited(edited)) = revision(&edit(Some(ORIGINAL), message)) else {
        panic!("not an edit");
    };
    assert_eq!(edited.message.group, group_id(&key));
}

#[test]
fn an_edited_reply_keeps_its_quote() {
    let message = DataMessage {
        quote: Some(Quote {
            author_aci: Some(ME.to_owned()),
            text: Some("Coffee?".to_owned()),
            ..Default::default()
        }),
        ..new_text("Sure, at six")
    };

    let Some(Revision::Edited(edited)) = revision(&edit(Some(ORIGINAL), message)) else {
        panic!("not an edit");
    };
    assert_eq!(
        edited.quote,
        Some(Quoted {
            author: ME.to_owned(),
            sent_at: 0,
            summary: "Coffee?".to_owned(),
        })
    );
}

#[test]
fn an_edit_without_its_target_is_no_revision() {
    assert_eq!(revision(&edit(None, new_text("?"))), None);
}

#[test]
fn a_delete_for_everyone_names_the_original() {
    let delete = from_peer(ContentBody::DataMessage(DataMessage {
        delete: Some(Delete {
            target_sent_timestamp: Some(ORIGINAL),
        }),
        timestamp: Some(EDITED_AT),
        ..Default::default()
    }));

    assert_eq!(
        revision(&delete),
        Some(Revision::Deleted {
            sender: PEER.to_owned(),
            sent_at: ORIGINAL,
        })
    );
}

#[test]
fn an_ordinary_message_is_no_revision() {
    assert_eq!(
        revision(&from_peer(ContentBody::DataMessage(new_text("Hei")))),
        None
    );
}
