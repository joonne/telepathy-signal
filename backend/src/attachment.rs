use presage::libsignal_service::content::{AttachmentPointer, Content, ContentBody};
use presage::libsignal_service::proto::attachment_pointer::Flags;

/// What an attachment is, as far as where it goes and how it is told.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Kind {
    Image,
    Video,
    Audio,
    VoiceMessage,
    File,
}

pub fn kind(attachment: &AttachmentPointer) -> Kind {
    if attachment.flags() & Flags::VoiceMessage as u32 != 0 {
        return Kind::VoiceMessage;
    }
    kind_of(attachment.content_type())
}

/// The kind of a content type; anything unknown is a file.
pub fn kind_of(content_type: &str) -> Kind {
    if content_type.starts_with("image/") {
        Kind::Image
    } else if content_type.starts_with("video/") {
        Kind::Video
    } else if content_type.starts_with("audio/") {
        Kind::Audio
    } else {
        Kind::File
    }
}

/// The line that stands for the attachment in the message text.
pub fn placeholder(kind: Kind) -> &'static str {
    match kind {
        Kind::Image => "[image]",
        Kind::Video => "[video]",
        Kind::Audio => "[audio]",
        Kind::VoiceMessage => "[voice message]",
        Kind::File => "[file]",
    }
}

/// Where the phone's own apps show this kind, under the home folder.
pub fn folder(kind: Kind) -> &'static str {
    match kind {
        Kind::Image => "Pictures/Signal",
        Kind::Video => "Videos/Signal",
        Kind::Audio | Kind::VoiceMessage => "Music/Signal",
        Kind::File => "Documents/Signal",
    }
}

/// Where received attachments go: the gallery's folders under the home
/// folder, or a private folder, only to go with their message (which
/// commhistoryd keeps).
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Media {
    Gallery(std::path::PathBuf),
    Private(std::path::PathBuf),
}

impl Media {
    /// The folder an attachment of this kind is written to.
    pub fn folder_for(&self, kind: Kind) -> std::path::PathBuf {
        match self {
            Media::Gallery(home) => home.join(folder(kind)),
            Media::Private(dir) => dir.clone(),
        }
    }

    /// What became of an attachment written there.
    pub fn outcome(&self) -> Outcome {
        match self {
            Media::Gallery(_) => Outcome::Saved,
            Media::Private(_) => Outcome::Attached,
        }
    }
}

/// What became of an attachment.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Outcome {
    Saved,
    /// Kept only to go with its message.
    Attached,
    TooLarge,
    Failed,
    /// Not saved: the chat's messages disappear, and a saved copy would not.
    Disappearing,
}

/// The attachment's line in the message text.
pub fn note(kind: Kind, outcome: &Outcome) -> String {
    let what = placeholder(kind);
    match outcome {
        Outcome::Saved => format!("{what} saved in {}", folder(kind)),
        Outcome::Attached => what.to_owned(),
        Outcome::TooLarge => format!("{what} too large to download"),
        Outcome::Failed => format!("{what} could not be downloaded"),
        Outcome::Disappearing => format!("{what} not saved: disappearing message"),
    }
}

fn extension(content_type: &str) -> Option<&'static str> {
    Some(match content_type {
        "image/jpeg" => "jpg",
        "image/png" => "png",
        "image/gif" => "gif",
        "image/webp" => "webp",
        "image/heic" => "heic",
        "video/mp4" => "mp4",
        "video/quicktime" => "mov",
        "audio/aac" => "aac",
        "audio/mpeg" => "mp3",
        "audio/ogg" => "ogg",
        "audio/mp4" => "m4a",
        "application/pdf" => "pdf",
        _ => return None,
    })
}

/// A file name for the attachment: the sender's, reduced to a plain name, or
/// one made from the message's timestamp and the attachment's place in it.
pub fn file_name(attachment: &AttachmentPointer, sent_at: u64, index: usize) -> String {
    let given = attachment
        .file_name()
        .rsplit(['/', '\\'])
        .next()
        .unwrap_or("")
        .trim_start_matches('.')
        .trim();
    if !given.is_empty() {
        return given.to_owned();
    }
    let stem = format!("signal-{sent_at}-{index}");
    match extension(attachment.content_type()) {
        Some(extension) => format!("{stem}.{extension}"),
        None => stem,
    }
}

/// The path for the name in the folder that no file has yet: "a.jpg", then
/// "a-1.jpg", "a-2.jpg" and so on.
pub fn unused_path(
    folder: &std::path::Path,
    name: &str,
    exists: impl Fn(&std::path::Path) -> bool,
) -> std::path::PathBuf {
    let (stem, extension) = match name.rsplit_once('.') {
        Some((stem, extension)) if !stem.is_empty() => (stem, Some(extension)),
        _ => (name, None),
    };
    (0..)
        .map(|n| {
            let candidate = match (n, extension) {
                (0, _) => name.to_owned(),
                (n, Some(extension)) => format!("{stem}-{n}.{extension}"),
                (n, None) => format!("{stem}-{n}"),
            };
            folder.join(candidate)
        })
        .find(|path| !exists(path))
        .expect("some name is unused")
}

/// Larger attachments are not downloaded: Presage holds them in memory whole.
pub const LARGEST_DOWNLOAD: u32 = 100_000_000;

/// The message's attachments, and its text.
pub fn attachments(content: &Content) -> (&[AttachmentPointer], Option<&str>) {
    match &content.body {
        ContentBody::DataMessage(message) => (&message.attachments, message.body.as_deref()),
        _ => (&[], None),
    }
}

/// A file we send, read by telepathy-signal.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct OutgoingFile {
    pub contents: Vec<u8>,
    pub content_type: String,
    pub file_name: Option<String>,
}

/// How the file is uploaded: its type, length and name, nothing more.
pub fn spec(file: &OutgoingFile) -> presage::libsignal_service::sender::AttachmentSpec {
    presage::libsignal_service::sender::AttachmentSpec {
        content_type: file.content_type.clone(),
        length: file.contents.len(),
        file_name: file.file_name.clone(),
        preview: None,
        voice_note: None,
        borderless: None,
        width: None,
        height: None,
        caption: None,
        blur_hash: None,
    }
}
