use chrono::{TimeZone, Utc};
use presage::libsignal_service::content::{
    Content, ContentBody, DataMessage, GroupContextV2, Metadata,
};
use presage::libsignal_service::prelude::Uuid;
use presage::libsignal_service::proto::data_message::Reaction as ReactionProto;
use presage::libsignal_service::protocol::{Aci, DeviceId, ServiceId};
use signal_backend::group::group_id;
use signal_backend::reaction::{OwnReaction, Reaction, own_reaction, reaction};

const PEER: &str = "0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a";
const ME: &str = "5e6f7a8b-9c0d-4e1f-a2b3-c4d5e6f7a8b9";
const TARGET: u64 = 1_700_000_000_123;
const REACTED_AT: u64 = 1_700_000_005_000;

fn aci(uuid: &str) -> ServiceId {
    ServiceId::Aci(Aci::from(Uuid::parse_str(uuid).unwrap()))
}

fn reacting(proto: ReactionProto, extra: DataMessage) -> Content {
    Content {
        metadata: Metadata {
            sender: aci(PEER),
            destination: aci(ME),
            sender_device: DeviceId::new(1).unwrap(),
            pni_verified: None,
            client_timestamp: Utc.timestamp_millis_opt(REACTED_AT as i64).unwrap(),
            server_timestamp: Utc.timestamp_millis_opt(REACTED_AT as i64).unwrap(),
            needs_receipt: true,
            unidentified_sender: true,
            was_plaintext: false,
            server_guid: None,
        },
        body: ContentBody::DataMessage(DataMessage {
            reaction: Some(proto),
            timestamp: Some(REACTED_AT),
            ..extra
        }),
    }
}

fn thumbs_up_to(author: &str) -> ReactionProto {
    ReactionProto {
        emoji: Some("👍".to_owned()),
        remove: Some(false),
        target_author_aci: Some(author.to_owned()),
        target_sent_timestamp: Some(TARGET),
        ..Default::default()
    }
}

#[test]
fn a_reaction_names_the_emoji_and_the_message_reacted_to() {
    assert_eq!(
        reaction(&reacting(thumbs_up_to(ME), DataMessage::default())),
        Some(Reaction {
            sender: PEER.to_owned(),
            group: None,
            sent_at: REACTED_AT,
            emoji: "👍".to_owned(),
            target_author: ME.to_owned(),
            target_sent_at: TARGET,
            expire_timer: 0,
        })
    );
}

#[test]
fn the_target_author_may_come_as_bytes() {
    let proto = ReactionProto {
        target_author_aci: None,
        target_author_aci_binary: Some(Uuid::parse_str(PEER).unwrap().as_bytes().to_vec()),
        ..thumbs_up_to(PEER)
    };

    assert_eq!(
        reaction(&reacting(proto, DataMessage::default())).map(|reaction| reaction.target_author),
        Some(PEER.to_owned())
    );
}

#[test]
fn a_reaction_in_a_group_names_the_group() {
    let key = [7u8; 32];
    let in_group = DataMessage {
        group_v2: Some(GroupContextV2 {
            master_key: Some(key.to_vec()),
            ..Default::default()
        }),
        ..Default::default()
    };

    assert_eq!(
        reaction(&reacting(thumbs_up_to(ME), in_group)).and_then(|reaction| reaction.group),
        group_id(&key)
    );
}

// The chat's timer tells telepathy-signal not to quote a disappearing
// message.
#[test]
fn a_reaction_carries_the_chats_timer() {
    let disappearing = DataMessage {
        expire_timer: Some(3600),
        ..Default::default()
    };

    assert_eq!(
        reaction(&reacting(thumbs_up_to(ME), disappearing)).map(|reaction| reaction.expire_timer),
        Some(3600)
    );
}

// A removed reaction comes without its emoji: the reactor took theirs away.
#[test]
fn a_removed_reaction_has_no_emoji() {
    let removed = ReactionProto {
        remove: Some(true),
        ..thumbs_up_to(ME)
    };

    assert_eq!(
        reaction(&reacting(removed, DataMessage::default())).map(|reaction| reaction.emoji),
        Some(String::new())
    );
}

#[test]
fn a_reaction_without_its_emoji_or_target_is_none() {
    let no_emoji = ReactionProto {
        emoji: None,
        ..thumbs_up_to(ME)
    };
    let no_target = ReactionProto {
        target_sent_timestamp: None,
        ..thumbs_up_to(ME)
    };
    let no_author = ReactionProto {
        target_author_aci: None,
        ..thumbs_up_to(ME)
    };

    assert_eq!(reaction(&reacting(no_emoji, DataMessage::default())), None);
    assert_eq!(reaction(&reacting(no_target, DataMessage::default())), None);
    assert_eq!(reaction(&reacting(no_author, DataMessage::default())), None);
}

#[test]
fn builds_our_reaction_to_a_message() {
    let ours = OwnReaction {
        emoji: "👍".to_owned(),
        remove: false,
        target_author: PEER.to_owned(),
        target_sent_at: TARGET,
    };

    assert_eq!(
        own_reaction(&ours, REACTED_AT, [9; 32]),
        DataMessage {
            reaction: Some(ReactionProto {
                emoji: Some("👍".to_owned()),
                remove: Some(false),
                target_author_aci: Some(PEER.to_owned()),
                // As for quotes: Signal's iPhone app reads the binary ACI only
                target_author_aci_binary: Some(Uuid::parse_str(PEER).unwrap().as_bytes().to_vec()),
                target_sent_timestamp: Some(TARGET),
            }),
            timestamp: Some(REACTED_AT),
            profile_key: Some([9; 32].to_vec()),
            ..Default::default()
        }
    );
}

// Signal takes a reaction away by naming the emoji taken away.
#[test]
fn takes_our_reaction_away_by_its_emoji() {
    let ours = OwnReaction {
        emoji: "👍".to_owned(),
        remove: true,
        target_author: PEER.to_owned(),
        target_sent_at: TARGET,
    };

    let reaction = own_reaction(&ours, REACTED_AT, [9; 32]).reaction.unwrap();

    assert_eq!(reaction.emoji.as_deref(), Some("👍"));
    assert_eq!(reaction.remove, Some(true));
}
