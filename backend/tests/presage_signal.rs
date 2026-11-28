use presage::libsignal_service::push_service::ServiceError;
use signal_backend::presage_signal::{PresageOpener, connection_failure, store_path};
use signal_backend::session::{Failure, Opener};

type PresageError = presage::Error<std::io::Error>;

#[test]
fn store_is_the_one_signal_register_made() {
    assert_eq!(
        store_path(
            Some("/data".into()),
            Some("/home/u".into()),
            "+358401234567"
        ),
        Some("/data/telepathy-signal/+358401234567/store.db3".into())
    );
    assert_eq!(
        store_path(None, Some("/home/u".into()), "+358401234567"),
        Some("/home/u/.local/share/telepathy-signal/+358401234567/store.db3".into())
    );
    assert_eq!(
        store_path(Some("".into()), Some("/home/u".into()), "+358401234567"),
        Some("/home/u/.local/share/telepathy-signal/+358401234567/store.db3".into())
    );
    assert_eq!(store_path(None, None, "+358401234567"), None);
}

#[test]
fn a_deregistered_device_is_not_registered() {
    assert_eq!(
        connection_failure(&PresageError::ServiceError(ServiceError::Unauthorized)),
        Failure::NotRegistered
    );
    assert_eq!(
        connection_failure(&PresageError::NotYetRegisteredError),
        Failure::NotRegistered
    );
}

#[test]
fn other_connection_errors_are_unreachable() {
    assert_eq!(
        connection_failure(&PresageError::ServiceError(ServiceError::WsClosing {
            reason: "closed"
        })),
        Failure::Unreachable
    );
}

#[test]
fn a_missing_store_is_not_registered_and_stays_missing() {
    let home = tempfile::tempdir().unwrap();
    let store = home.path().join("telepathy-signal/+358401234567/store.db3");

    let opened = tokio::runtime::Builder::new_current_thread()
        .enable_all()
        .build()
        .unwrap()
        .block_on(PresageOpener::new(store.clone()).open());

    assert!(matches!(opened, Err(Failure::NotRegistered)));
    assert!(!store.exists());
}

// The store holds the identity keys and received messages.
#[test]
fn opening_makes_the_store_and_its_journals_private() {
    use std::os::unix::fs::PermissionsExt;

    let home = tempfile::tempdir().unwrap();
    let store = home.path().join("store.db3");
    let files = [
        store.clone(),
        home.path().join("store.db3-wal"),
        home.path().join("store.db3-shm"),
    ];
    for file in &files {
        std::fs::write(file, b"").unwrap();
        std::fs::set_permissions(file, std::fs::Permissions::from_mode(0o644)).unwrap();
    }

    let _ = tokio::runtime::Builder::new_current_thread()
        .enable_all()
        .build()
        .unwrap()
        .block_on(PresageOpener::new(store).open());

    for file in &files {
        let mode = std::fs::metadata(file).unwrap().permissions().mode() & 0o777;
        assert_eq!(mode, 0o600, "{}", file.display());
    }
}
