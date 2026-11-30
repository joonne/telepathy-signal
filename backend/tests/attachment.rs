use presage::libsignal_service::content::AttachmentPointer;
use signal_backend::attachment::{Kind, kind, placeholder};

fn pointer(content_type: &str, flags: u32) -> AttachmentPointer {
    AttachmentPointer {
        content_type: Some(content_type.into()),
        flags: Some(flags),
        ..Default::default()
    }
}

#[test]
fn the_content_type_tells_the_kind() {
    assert_eq!(kind(&pointer("image/jpeg", 0)), Kind::Image);
    assert_eq!(kind(&pointer("video/mp4", 0)), Kind::Video);
    assert_eq!(kind(&pointer("audio/aac", 0)), Kind::Audio);
    assert_eq!(kind(&pointer("application/pdf", 0)), Kind::File);
    assert_eq!(kind(&AttachmentPointer::default()), Kind::File);
}

#[test]
fn a_voice_message_is_flagged() {
    assert_eq!(kind(&pointer("audio/aac", 1)), Kind::VoiceMessage);
}

#[test]
fn each_kind_has_a_placeholder() {
    assert_eq!(placeholder(Kind::Image), "[image]");
    assert_eq!(placeholder(Kind::Video), "[video]");
    assert_eq!(placeholder(Kind::Audio), "[audio]");
    assert_eq!(placeholder(Kind::VoiceMessage), "[voice message]");
    assert_eq!(placeholder(Kind::File), "[file]");
}

use signal_backend::attachment::{Outcome, file_name, folder, note, unused_path};
use std::path::{Path, PathBuf};

#[test]
fn each_kind_goes_where_the_phones_apps_look() {
    assert_eq!(folder(Kind::Image), "Pictures/Signal");
    assert_eq!(folder(Kind::Video), "Videos/Signal");
    assert_eq!(folder(Kind::Audio), "Music/Signal");
    assert_eq!(folder(Kind::VoiceMessage), "Music/Signal");
    assert_eq!(folder(Kind::File), "Documents/Signal");
}

#[test]
fn notes_tell_what_became_of_the_attachment() {
    assert_eq!(
        note(Kind::Image, &Outcome::Saved),
        "[image] saved in Pictures/Signal"
    );
    assert_eq!(
        note(Kind::Video, &Outcome::TooLarge),
        "[video] too large to download"
    );
    assert_eq!(
        note(Kind::File, &Outcome::Failed),
        "[file] could not be downloaded"
    );
    assert_eq!(
        note(Kind::Image, &Outcome::Disappearing),
        "[image] not saved: disappearing message"
    );
}

#[test]
fn a_file_keeps_a_safe_form_of_its_name() {
    let named = |name: &str| AttachmentPointer {
        file_name: Some(name.into()),
        content_type: Some("application/pdf".into()),
        ..Default::default()
    };

    assert_eq!(
        file_name(&named("menu.pdf"), 1_700_000_000_123, 0),
        "menu.pdf"
    );
    assert_eq!(
        file_name(&named("../../.bashrc"), 1_700_000_000_123, 0),
        "bashrc"
    );
    assert_eq!(
        file_name(&named("a/b\\c.pdf"), 1_700_000_000_123, 0),
        "c.pdf"
    );
}

#[test]
fn an_unnamed_file_is_named_after_the_message() {
    assert_eq!(
        file_name(&pointer("image/jpeg", 0), 1_700_000_000_123, 1),
        "signal-1700000000123-1.jpg"
    );
    assert_eq!(
        file_name(&AttachmentPointer::default(), 1_700_000_000_123, 0),
        "signal-1700000000123-0"
    );
}

#[test]
fn an_existing_file_is_not_overwritten() {
    let taken = [PathBuf::from("/m/a.jpg"), PathBuf::from("/m/a-1.jpg")];
    let exists = |path: &Path| taken.iter().any(|taken| taken == path);

    assert_eq!(
        unused_path(Path::new("/m"), "a.jpg", exists),
        PathBuf::from("/m/a-2.jpg")
    );
    assert_eq!(
        unused_path(Path::new("/m"), "b.jpg", exists),
        PathBuf::from("/m/b.jpg")
    );
}

use signal_backend::attachment::{OutgoingFile, spec};

#[test]
fn a_file_is_uploaded_with_its_type_length_and_name() {
    let file = OutgoingFile {
        contents: b"jpeg bytes".to_vec(),
        content_type: "image/jpeg".into(),
        file_name: Some("view.jpg".into()),
    };

    let spec = spec(&file);

    assert_eq!(spec.content_type, "image/jpeg");
    assert_eq!(spec.length, 10);
    assert_eq!(spec.file_name.as_deref(), Some("view.jpg"));
    assert_eq!(spec.caption, None);
    assert_eq!(spec.voice_note, None);
}
