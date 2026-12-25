use chrono::{TimeZone, Utc};
use presage::libsignal_service::content::{
    AttachmentPointer, Content, ContentBody, DataMessage, GroupContextV2, Metadata, ReceiptMessage,
};
use presage::libsignal_service::prelude::Uuid;
use presage::libsignal_service::proto::data_message::StoryContext;
use presage::libsignal_service::protocol::{Aci, DeviceId, Pni, ServiceId};
use signal_backend::group::group_id;
use signal_backend::incoming::{Incoming, incoming, storage_changed_elsewhere};

const PEER: &str = "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a";
const ME: &str = "5e6f7a8b-9c0d-4e1f-a2b3-c4d5e6f7a8b9";

fn aci(uuid: &str) -> ServiceId {
    ServiceId::Aci(Aci::from(Uuid::parse_str(uuid).unwrap()))
}

fn metadata(sender: ServiceId) -> Metadata {
    Metadata {
        sender,
        destination: aci(ME),
        sender_device: DeviceId::new(1).unwrap(),
        pni_verified: None,
        client_timestamp: Utc.timestamp_millis_opt(1_700_000_000_123).unwrap(),
        server_timestamp: Utc.timestamp_millis_opt(1_700_000_000_456).unwrap(),
        needs_receipt: true,
        unidentified_sender: true,
        was_plaintext: false,
        server_guid: None,
    }
}

fn text(body: &str) -> DataMessage {
    DataMessage {
        body: Some(body.to_owned()),
        timestamp: Some(1_700_000_000_123),
        ..Default::default()
    }
}

fn content(sender: ServiceId, body: ContentBody) -> Content {
    Content {
        metadata: metadata(sender),
        body,
    }
}

#[test]
fn delivers_a_text_message_from_a_peer() {
    let message = content(aci(PEER), ContentBody::DataMessage(text("Hyvää päivää")));

    assert_eq!(
        incoming(&message),
        Some(Incoming {
            sender: PEER.to_owned(),
            group: None,
            sent_at: 1_700_000_000_123,
            text: "Hyvää päivää".to_owned(),
            expire_timer: 0,
            files: Vec::new(),
            quote: None,
        })
    );
}

#[test]
fn passes_on_the_disappearing_timer() {
    let message = content(
        aci(PEER),
        ContentBody::DataMessage(DataMessage {
            expire_timer: Some(3600),
            ..text("Hei")
        }),
    );

    assert_eq!(incoming(&message).map(|m| m.expire_timer), Some(3600));
}

#[test]
fn drops_messages_from_a_phone_number_identity() {
    let pni = ServiceId::Pni(Pni::from(Uuid::parse_str(PEER).unwrap()));
    let message = content(pni, ContentBody::DataMessage(text("Hei")));

    assert_eq!(incoming(&message), None);
}

#[test]
fn drops_content_other_than_data_messages() {
    let message = content(
        aci(PEER),
        ContentBody::ReceiptMessage(ReceiptMessage::default()),
    );

    assert_eq!(incoming(&message), None);
}

fn in_group(master_key: Vec<u8>) -> Content {
    content(
        aci(PEER),
        ContentBody::DataMessage(DataMessage {
            group_v2: Some(GroupContextV2 {
                master_key: Some(master_key),
                ..Default::default()
            }),
            ..text("Hei")
        }),
    )
}

#[test]
fn a_group_message_names_its_group() {
    let message = incoming(&in_group(vec![7; 32])).unwrap();

    assert_eq!(message.group, group_id(&[7; 32]));
    assert_eq!(message.sender, PEER);
}

#[test]
fn drops_group_messages_without_a_valid_master_key() {
    assert_eq!(incoming(&in_group(vec![7; 31])), None);
    let without_key = content(
        aci(PEER),
        ContentBody::DataMessage(DataMessage {
            group_v2: Some(GroupContextV2::default()),
            ..text("Hei")
        }),
    );
    assert_eq!(incoming(&without_key), None);
}

#[test]
fn drops_replies_to_stories() {
    let message = content(
        aci(PEER),
        ContentBody::DataMessage(DataMessage {
            story_context: Some(StoryContext::default()),
            ..text("Hei")
        }),
    );

    assert_eq!(incoming(&message), None);
}

#[test]
fn drops_messages_without_text() {
    let message = content(aci(PEER), ContentBody::DataMessage(text("")));

    assert_eq!(incoming(&message), None);
}

#[test]
fn falls_back_to_the_envelope_timestamp() {
    let message = content(
        aci(PEER),
        ContentBody::DataMessage(DataMessage {
            timestamp: None,
            ..text("Hei")
        }),
    );

    assert_eq!(
        incoming(&message).map(|m| m.sent_at),
        Some(1_700_000_000_123)
    );
}

fn image() -> AttachmentPointer {
    AttachmentPointer {
        content_type: Some("image/jpeg".into()),
        ..Default::default()
    }
}

#[test]
fn an_attachment_alone_is_a_message() {
    let message = content(
        aci(PEER),
        ContentBody::DataMessage(DataMessage {
            body: None,
            attachments: vec![image()],
            ..text("")
        }),
    );

    assert_eq!(incoming(&message).map(|m| m.text), Some("[image]".into()));
}

#[test]
fn attachments_follow_the_text_line_by_line() {
    let message = content(
        aci(PEER),
        ContentBody::DataMessage(DataMessage {
            attachments: vec![
                image(),
                AttachmentPointer {
                    content_type: Some("application/pdf".into()),
                    ..Default::default()
                },
            ],
            ..text("Katso")
        }),
    );

    assert_eq!(
        incoming(&message).map(|m| m.text),
        Some("Katso\n[image]\n[file]".into())
    );
}

fn fetch_latest(
    kind: presage::libsignal_service::proto::sync_message::fetch_latest::Type,
) -> ContentBody {
    use presage::libsignal_service::proto::SyncMessage;
    use presage::libsignal_service::proto::sync_message::{Content, FetchLatest};
    ContentBody::SynchronizeMessage(SyncMessage {
        content: Some(Content::FetchLatest(FetchLatest {
            r#type: Some(kind as i32),
        })),
        ..Default::default()
    })
}

// The main phone tells its linked devices when it changed the Storage
// Service, where its contacts' profile keys are.
#[test]
fn our_other_device_changing_storage_is_told() {
    use presage::libsignal_service::proto::sync_message::fetch_latest::Type;

    assert!(storage_changed_elsewhere(
        &content(aci(ME), fetch_latest(Type::StorageManifest)),
        &aci(ME)
    ));
    assert!(!storage_changed_elsewhere(
        &content(aci(ME), fetch_latest(Type::LocalProfile)),
        &aci(ME)
    ));
    assert!(!storage_changed_elsewhere(
        &content(aci(PEER), fetch_latest(Type::StorageManifest)),
        &aci(ME)
    ));
    assert!(!storage_changed_elsewhere(
        &content(aci(ME), ContentBody::DataMessage(text("hi"))),
        &aci(ME)
    ));
}
