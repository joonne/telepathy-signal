//! The session's Signal account, through Presage and the store signal-register made.

use std::ffi::OsString;
use std::path::PathBuf;

use futures_util::StreamExt;
use futures_util::stream::LocalBoxStream;
use presage::Manager;
use presage::libsignal_service::content::{Content, DataMessage};
use presage::libsignal_service::protocol::ServiceId;
use presage::libsignal_service::push_service::ServiceError;
use presage::manager::Registered;
use presage::model::identity::OnNewIdentity;
use presage::model::messages::Received;
use presage::store::{ContentsStore, Thread};
use presage_store_sqlite::SqliteStore;

use crate::outgoing::{SendFailure, send_failure};
use crate::session::{Failure, Opener, Signal};

/// The account's store: `<data home>/telepathy-signal/<account>/store.db3`, as
/// signal-register's `paths::store_root` and `prepare_store` lay it out.
/// An empty `XDG_DATA_HOME` counts as unset, as the XDG spec says.
pub fn store_path(
    xdg_data_home: Option<OsString>,
    home: Option<OsString>,
    account: &str,
) -> Option<PathBuf> {
    let data_home = match xdg_data_home.filter(|value| !value.is_empty()) {
        Some(data_home) => PathBuf::from(data_home),
        None => PathBuf::from(home?).join(".local/share"),
    };
    Some(
        data_home
            .join("telepathy-signal")
            .join(account)
            .join("store.db3"),
    )
}

/// Why the connection to Signal failed.
pub fn connection_failure<S: std::error::Error>(error: &presage::Error<S>) -> Failure {
    match error {
        presage::Error::NotYetRegisteredError
        | presage::Error::ServiceError(ServiceError::Unauthorized) => Failure::NotRegistered,
        _ => Failure::Unreachable,
    }
}

/// Opens the account registered in the store at a path.
pub struct PresageOpener {
    store: PathBuf,
}

impl PresageOpener {
    pub fn new(store: PathBuf) -> Self {
        PresageOpener { store }
    }
}

impl Opener for PresageOpener {
    type Signal = Manager<SqliteStore, Registered>;

    async fn open(&self) -> Result<Self::Signal, Failure> {
        // Opening a store creates it: only signal-register may do that.
        if !self.store.is_file() {
            return Err(Failure::NotRegistered);
        }
        let path = self.store.to_str().ok_or(Failure::NotRegistered)?;
        let store = SqliteStore::open_with_passphrase(path, None, OnNewIdentity::Trust)
            .await
            .map_err(|_| Failure::NotRegistered)?;
        Manager::load_registered(store)
            .await
            .map_err(|_| Failure::NotRegistered)
    }
}

impl Signal for Manager<SqliteStore, Registered> {
    async fn messages(&mut self) -> Result<LocalBoxStream<'static, Content>, Failure> {
        let received = self
            .receive_messages()
            .await
            .map_err(|error| connection_failure(&error))?;
        Ok(received
            .filter_map(|received| async move {
                match received {
                    Received::Content(content) => Some(*content),
                    _ => None,
                }
            })
            .boxed_local())
    }

    async fn chat_timer(&self, peer: &ServiceId) -> Option<(u32, u32)> {
        let ServiceId::Aci(aci) = peer else {
            return None;
        };
        let thread = Thread::Contact((*aci).into());
        self.store().expire_timer(&thread).await.ok().flatten()
    }

    async fn send(
        &mut self,
        peer: ServiceId,
        message: DataMessage,
        sent_at: u64,
    ) -> Result<(), SendFailure> {
        self.send_message(peer, message, sent_at)
            .await
            .map(drop)
            .map_err(|error| send_failure(&error))
    }
}
