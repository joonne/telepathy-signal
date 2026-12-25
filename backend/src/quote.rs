//! Replies: the message a Signal reply quotes, shown above the reply as
//! tdlib-purple shows a Telegram reply, since Messages has no quote view.

use presage::libsignal_service::content::{Content, ContentBody, DataMessage, SyncMessage};
use presage::libsignal_service::prelude::Uuid;
use presage::libsignal_service::proto::data_message::quote::QuotedAttachment;
use presage::libsignal_service::proto::data_message::{Quote, quote};
use presage::libsignal_service::proto::sync_message::Content as SyncContent;

use crate::attachment::{kind_of, placeholder};
use crate::contact::Name;

/// The message a reply quotes.
#[derive(Debug, PartialEq, Eq)]
pub struct Quoted {
    /// The author's ACI.
    pub author: String,
    /// When the quoted message was sent: it is known by its author and this.
    pub sent_at: u64,
    /// The quoted text on one line, or its media when it had no text.
    pub summary: String,
}

/// What a received reply quotes, handed over for the UI to draw: by whom
/// (None for us), when it was sent, and its text on one line.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct IncomingQuote {
    pub author: Option<String>,
    pub sent_at: u64,
    pub text: String,
}

/// The quote handed over, ours when by our own ACI.
pub fn incoming_quote(quoted: &Quoted, own_aci: &str) -> IncomingQuote {
    IncomingQuote {
        author: Some(quoted.author.clone()).filter(|author| author != own_aci),
        sent_at: quoted.sent_at,
        text: quoted.summary.clone(),
    }
}

/// The message the content's reply quotes; None for no reply, or a quote
/// without an author.
pub fn quoted(content: &Content) -> Option<Quoted> {
    let ContentBody::DataMessage(message) = &content.body else {
        return None;
    };
    quote_in(message)
}

/// The message this one quotes, as for `quoted`.
pub fn quote_in(message: &DataMessage) -> Option<Quoted> {
    let quote = message.quote.as_ref()?;
    Some(Quoted {
        author: author(quote)?,
        sent_at: quote.id.unwrap_or_default(),
        summary: summary(quote),
    })
}

fn author(quote: &Quote) -> Option<String> {
    aci_of(
        quote.author_aci.as_deref(),
        quote.author_aci_binary.as_deref(),
    )
}

/// An ACI given as text or, by newer clients, as 16 bytes.
pub fn aci_of(text: Option<&str>, bytes: Option<&[u8]>) -> Option<String> {
    match (text, bytes) {
        (Some(aci), _) => Uuid::parse_str(aci).ok(),
        (None, Some(bytes)) => Uuid::from_slice(bytes).ok(),
        (None, None) => None,
    }
    .map(|uuid| uuid.to_string())
}

fn summary(quote: &Quote) -> String {
    let text = quote
        .text
        .as_deref()
        .map(|text| text.split_whitespace().collect::<Vec<_>>().join(" "))
        .filter(|text| !text.is_empty());
    text.unwrap_or_else(|| {
        quote
            .attachments
            .iter()
            .map(|attachment| placeholder(kind_of(attachment.content_type())))
            .collect::<Vec<_>>()
            .join(" ")
    })
}

/// Who the quote is by: "You" for our own message, else the author's profile
/// name, or "Someone" without one.
pub fn author_name(author: &str, own_aci: &str, name: Option<&Name>) -> String {
    if author == own_aci {
        return "You".to_owned();
    }
    match name {
        Some(Name {
            given,
            family: Some(family),
        }) => format!("{given} {family}"),
        Some(Name {
            given,
            family: None,
        }) => given.clone(),
        None => "Someone".to_owned(),
    }
}

/// The reply's text, below the quote.
pub fn quoted_text(author_name: &str, quoted: &Quoted, text: &str) -> String {
    format!("> {author_name} wrote:\n> {}\n{text}", quoted.summary)
}

/// The message our reply quotes: its author's ACI, when it was sent, and
/// its text, empty for none.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct OutgoingQuote {
    pub author: String,
    pub sent_at: u64,
    pub text: String,
}

/// The message a stored content holds: what came, or ours as sent from our
/// other device; none for anything else.
pub fn message_in(content: &Content) -> Option<DataMessage> {
    match &content.body {
        ContentBody::DataMessage(message) => Some(message.clone()),
        ContentBody::SynchronizeMessage(SyncMessage {
            content: Some(SyncContent::Sent(sent)),
            ..
        }) => sent.message.clone(),
        _ => None,
    }
}

/// The message as our reply to the quoted one. The quote is of the
/// original as stored, when it is: its body, and its first media by type
/// and name, as Signal's apps quote; else of the text we were given.
pub fn replying(
    message: DataMessage,
    quote: &OutgoingQuote,
    original: Option<&DataMessage>,
) -> DataMessage {
    let (text, attachments) = match original {
        Some(original) => (
            original.body.clone().unwrap_or_default(),
            original
                .attachments
                .first()
                .map(|attachment| QuotedAttachment {
                    content_type: attachment.content_type.clone(),
                    file_name: attachment.file_name.clone(),
                    thumbnail: None,
                })
                .into_iter()
                .collect(),
        ),
        None => (quote.text.clone(), Vec::new()),
    };
    DataMessage {
        quote: Some(Quote {
            id: Some(quote.sent_at),
            author_aci: Some(quote.author.clone()),
            text: Some(text).filter(|text| !text.is_empty()),
            attachments,
            r#type: Some(quote::Type::Normal.into()),
            ..Default::default()
        }),
        ..message
    }
}
