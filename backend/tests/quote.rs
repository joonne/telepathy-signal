use chrono::{TimeZone, Utc};
use presage::libsignal_service::content::SyncMessage;
use presage::libsignal_service::content::{Content, ContentBody, DataMessage, Metadata};
use presage::libsignal_service::prelude::Uuid;
use presage::libsignal_service::proto::data_message::Quote;
use presage::libsignal_service::proto::data_message::quote::QuotedAttachment;
use presage::libsignal_service::proto::sync_message::{Content as SyncContent, Sent};
use presage::libsignal_service::protocol::{Aci, DeviceId, ServiceId};
use signal_backend::contact::Name;
use signal_backend::quote::{
    OutgoingQuote, Quoted, author_name, message_in, quoted, quoted_text, replying,
};

const PEER: &str = "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a";
const ME: &str = "5e6f7a8b-9c0d-4e1f-a2b3-c4d5e6f7a8b9";

fn aci(uuid: &str) -> ServiceId {
    ServiceId::Aci(Aci::from(Uuid::parse_str(uuid).unwrap()))
}

fn reply(quote: Option<Quote>) -> Content {
    Content {
        metadata: Metadata {
            sender: aci(PEER),
            destination: aci(ME),
            sender_device: DeviceId::new(1).unwrap(),
            pni_verified: None,
            client_timestamp: Utc.timestamp_millis_opt(1_700_000_000_123).unwrap(),
            server_timestamp: Utc.timestamp_millis_opt(1_700_000_000_456).unwrap(),
            needs_receipt: true,
            unidentified_sender: true,
            was_plaintext: false,
            server_guid: None,
        },
        body: ContentBody::DataMessage(DataMessage {
            body: Some("Sure".to_owned()),
            timestamp: Some(1_700_000_000_123),
            quote,
            ..Default::default()
        }),
    }
}

fn quote_of(author: &str, text: Option<&str>) -> Quote {
    Quote {
        id: Some(1_699_999_999_000),
        author_aci: Some(author.to_owned()),
        text: text.map(str::to_owned),
        ..Default::default()
    }
}

fn attachment(content_type: &str) -> QuotedAttachment {
    QuotedAttachment {
        content_type: Some(content_type.to_owned()),
        ..Default::default()
    }
}

#[test]
fn a_reply_quotes_the_author_and_their_text_on_one_line() {
    let message = reply(Some(quote_of(ME, Some("See you\nat six"))));

    assert_eq!(
        quoted(&message),
        Some(Quoted {
            author: ME.to_owned(),
            sent_at: 1_699_999_999_000,
            summary: "See you at six".to_owned(),
        })
    );
}

// Newer clients send the author as 16 bytes only.
#[test]
fn the_author_may_come_as_bytes() {
    let quote = Quote {
        author_aci: None,
        author_aci_binary: Some(Uuid::parse_str(PEER).unwrap().as_bytes().to_vec()),
        ..quote_of(PEER, Some("Hei"))
    };

    assert_eq!(
        quoted(&reply(Some(quote))).map(|quoted| quoted.author),
        Some(PEER.to_owned())
    );
}

#[test]
fn quoted_media_without_text_is_told_by_its_kind() {
    let quote = Quote {
        attachments: vec![attachment("image/jpeg"), attachment("application/pdf")],
        ..quote_of(PEER, None)
    };

    assert_eq!(
        quoted(&reply(Some(quote))).map(|quoted| quoted.summary),
        Some("[image] [file]".to_owned())
    );
}

#[test]
fn a_message_without_a_quote_has_none() {
    assert_eq!(quoted(&reply(None)), None);
}

#[test]
fn a_quote_without_an_author_is_left_out() {
    let quote = Quote {
        author_aci: None,
        ..quote_of(PEER, Some("Hei"))
    };

    assert_eq!(quoted(&reply(Some(quote))), None);
}

// As tdlib-purple shows a Telegram reply: the quote, then the reply.
#[test]
fn the_reply_follows_the_quote() {
    let quote = Quoted {
        author: PEER.to_owned(),
        sent_at: 1_699_999_999_000,
        summary: "See you at six".to_owned(),
    };

    assert_eq!(
        quoted_text("Ada", &quote, "Sure"),
        "> Ada wrote:\n> See you at six\nSure"
    );
}

#[test]
fn our_own_messages_are_quoted_as_ours() {
    let ada = Name {
        given: "Ada".to_owned(),
        family: Some("Lovelace".to_owned()),
    };

    assert_eq!(author_name(ME, ME, None), "You");
    assert_eq!(author_name(PEER, ME, Some(&ada)), "Ada Lovelace");
    assert_eq!(
        author_name(
            PEER,
            ME,
            Some(&Name {
                given: "Ada".to_owned(),
                family: None
            })
        ),
        "Ada"
    );
    assert_eq!(author_name(PEER, ME, None), "Someone");
}

#[test]
fn our_reply_quotes_its_message() {
    let ours = OutgoingQuote {
        author: PEER.to_owned(),
        sent_at: 1_700_000_000_001,
        text: "Lunch?".to_owned(),
    };

    assert_eq!(
        replying(DataMessage::default(), &ours, None).quote,
        Some(Quote {
            id: Some(1_700_000_000_001),
            author_aci: Some(PEER.to_owned()),
            text: Some("Lunch?".to_owned()),
            r#type: Some(
                presage::libsignal_service::proto::data_message::quote::Type::Normal.into()
            ),
            ..Default::default()
        })
    );
}

// Only its message is named: the text may be gone, as from a photo's.
#[test]
fn our_reply_to_a_message_without_text_quotes_none() {
    let ours = OutgoingQuote {
        author: PEER.to_owned(),
        sent_at: 1_700_000_000_001,
        text: String::new(),
    };

    assert_eq!(
        replying(DataMessage::default(), &ours, None)
            .quote
            .unwrap()
            .text,
        None
    );
}

// A message our reply quotes is stored as it came: from its author, or as
// ours from our other device.
#[test]
fn a_stored_message_is_what_came() {
    let stored = reply(None);

    assert_eq!(
        message_in(&stored).and_then(|message| message.body),
        Some("Sure".to_owned())
    );
}

#[test]
fn a_stored_message_of_ours_from_our_other_device_is_what_we_sent() {
    let stored = Content {
        body: ContentBody::SynchronizeMessage(SyncMessage {
            content: Some(SyncContent::Sent(Sent {
                message: Some(DataMessage {
                    body: Some("Coffee?".to_owned()),
                    ..Default::default()
                }),
                ..Default::default()
            })),
            ..Default::default()
        }),
        ..reply(None)
    };

    assert_eq!(
        message_in(&stored).and_then(|message| message.body),
        Some("Coffee?".to_owned())
    );
}
