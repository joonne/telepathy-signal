//! One account's connection to Signal, independent of Presage and of C.
//!
//! Presage futures are not `Send`: the session runs on one thread, so its
//! traits need no `Send` bounds.
#![allow(async_fn_in_trait)]

use std::collections::HashSet;
use std::rc::Rc;

use futures_util::StreamExt;
use futures_util::stream::LocalBoxStream;
use presage::libsignal_service::Profile;
use presage::libsignal_service::content::{Content, DataMessage};
use presage::libsignal_service::prelude::Uuid;
use presage::libsignal_service::protocol::{Aci, ServiceId};
use tokio::sync::mpsc;

use crate::contact::{Name, name, own_name};
use crate::group::{master_key, title};
use crate::incoming::{Incoming, incoming};
use crate::outgoing::{self, SendFailure};
use crate::receipt::{Kind, receipt};

/// Why the connection failed; the values of SIGNAL_FAILURE_* in signal_backend.h.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[repr(i32)]
pub enum Failure {
    NotRegistered = 0,
    Unreachable = 1,
}

/// What telepathy-signal hears from the session.
pub trait Events {
    fn connected(&self);
    fn failed(&self, failure: Failure);
    fn message_received(&self, message: &Incoming);
    fn send_failed(&self, recipient: &str, sent_at: u64, failure: SendFailure);
    /// The peer's phone got, or the peer read, our message sent at `sent_at`.
    fn receipt(&self, peer: &str, sent_at: u64, kind: Kind);
    /// The peer's profile gives this name.
    fn named(&self, peer: &str, name: &Name);
    /// The peers in the store: those who have written to us.
    fn listed(&self, peers: &[String]);
    /// The group, by its public identifier, has this title.
    fn titled(&self, group: &str, title: &str);
}

/// A registered Signal account.
pub trait Signal: Clone {
    async fn messages(&mut self) -> Result<LocalBoxStream<'static, Content>, Failure>;
    /// The chat's disappearing timer and its version, if the chat has one.
    async fn chat_timer(&self, peer: &ServiceId) -> Option<(u32, u32)>;
    async fn send(
        &mut self,
        peer: ServiceId,
        message: DataMessage,
        sent_at: u64,
    ) -> Result<(), SendFailure>;
    /// Tells the peer its message sent at `sent_at` was delivered.
    async fn acknowledge(&mut self, peer: ServiceId, sent_at: u64) -> Result<(), SendFailure>;
    /// The peer's profile, if their profile key is known.
    async fn profile(&mut self, peer: &ServiceId) -> Option<Profile>;
    /// Our own profile key.
    fn profile_key(&self) -> [u8; 32];
    /// Our own profile as Signal last gave it.
    async fn own_profile(&mut self) -> Option<Profile>;
    /// Publishes our profile with this name.
    async fn upload_profile(&mut self, name: &Name) -> Result<(), Failure>;
    /// The UUIDs of the peers in the store.
    async fn contacts(&self) -> Vec<Uuid>;
    /// The stored title of the group with this master key.
    async fn group_title(&self, master_key: &[u8]) -> Option<String>;
}

/// Opens the account the session is for.
pub trait Opener {
    type Signal: Signal + 'static;
    async fn open(&self) -> Result<Self::Signal, Failure>;
}

#[derive(Debug)]
pub enum Command {
    Start,
    Stop,
    /// A text message to the peer with this ACI.
    Send {
        recipient: String,
        sent_at: u64,
        text: String,
    },
    /// The peer's message sent at `sent_at` is in the history.
    Acknowledge {
        sender: String,
        sent_at: u64,
    },
    /// Our profile name: the account's display name, unless that is the
    /// account's number.
    SetProfileName {
        display_name: String,
        account: String,
    },
}

/// Serves `commands` until their sender is gone. Runs inside a `LocalSet`.
pub async fn run(
    opener: impl Opener,
    events: impl Events + 'static,
    mut commands: mpsc::UnboundedReceiver<Command>,
) {
    let events = Rc::new(events);
    let mut connection: Option<Connection<_>> = None;
    let mut profile_name = None;
    while let Some(command) = commands.recv().await {
        match command {
            Command::Start if connection.is_some() => {}
            Command::Start => match opener.open().await {
                Ok(signal) => {
                    let receiving = tokio::task::spawn_local(receive(
                        signal.clone(),
                        events.clone(),
                        profile_name.clone(),
                    ));
                    connection = Some(Connection { signal, receiving });
                }
                Err(failure) => events.failed(failure),
            },
            Command::Stop => connection = None,
            Command::SetProfileName {
                display_name,
                account,
            } => {
                profile_name = own_name(&display_name, &account);
                if let (Some(connection), Some(name)) = (&connection, &profile_name) {
                    tokio::task::spawn_local(publish_name(connection.signal.clone(), name.clone()));
                }
            }
            Command::Send {
                recipient,
                sent_at,
                text,
            } => match &connection {
                Some(connection) => {
                    tokio::task::spawn_local(send(
                        connection.signal.clone(),
                        events.clone(),
                        recipient,
                        sent_at,
                        text,
                    ));
                }
                None => events.send_failed(&recipient, sent_at, SendFailure::Temporary),
            },
            // Offline, the receipt is lost: the peer only misses a tick.
            Command::Acknowledge { sender, sent_at } => {
                if let (Some(connection), Ok(peer)) = (&connection, outgoing::recipient(&sender)) {
                    let mut signal = connection.signal.clone();
                    tokio::task::spawn_local(async move {
                        let _ = signal.acknowledge(peer, sent_at).await;
                    });
                }
            }
        }
    }
}

/// A started session: receiving until dropped.
struct Connection<S> {
    signal: S,
    receiving: tokio::task::JoinHandle<()>,
}

impl<S> Drop for Connection<S> {
    fn drop(&mut self) {
        self.receiving.abort();
    }
}

async fn receive(
    mut signal: impl Signal + 'static,
    events: Rc<impl Events + 'static>,
    profile_name: Option<Name>,
) {
    let mut messages = match signal.messages().await {
        Ok(messages) => messages,
        Err(failure) => return events.failed(failure),
    };
    events.connected();
    if let Some(profile_name) = profile_name {
        tokio::task::spawn_local(publish_name(signal.clone(), profile_name));
    }
    let stored: Vec<ServiceId> = signal
        .contacts()
        .await
        .into_iter()
        .map(|uuid| Aci::from(uuid).into())
        .collect();
    events.listed(
        &stored
            .iter()
            .map(ServiceId::service_id_string)
            .collect::<Vec<_>>(),
    );
    // Each connection names a peer once: when listed, or when they first write.
    let mut named = HashSet::new();
    for peer in stored {
        named.insert(peer.service_id_string());
        tokio::task::spawn_local(name_peer(signal.clone(), events.clone(), peer));
    }
    // Each connection titles a group once, when its first message arrives.
    let mut titled = HashSet::new();
    while let Some(content) = messages.next().await {
        if let Some(message) = incoming(&content) {
            events.message_received(&message);
            if named.insert(message.sender.clone()) {
                tokio::task::spawn_local(name_peer(
                    signal.clone(),
                    events.clone(),
                    content.metadata.sender,
                ));
            }
            if let (Some(group), Some(key)) = (&message.group, master_key(&content))
                && titled.insert(group.clone())
            {
                tokio::task::spawn_local(title_group(
                    signal.clone(),
                    events.clone(),
                    key.to_vec(),
                    group.clone(),
                ));
            }
        }
        if let Some(receipt) = receipt(&content) {
            for sent_at in receipt.sent_at {
                events.receipt(&receipt.peer, sent_at, receipt.kind);
            }
        }
    }
    events.failed(Failure::Unreachable);
}

async fn name_peer(mut signal: impl Signal, events: Rc<impl Events>, peer: ServiceId) {
    if let Some(name) = signal.profile(&peer).await.as_ref().and_then(name) {
        events.named(&peer.service_id_string(), &name);
    }
}

/// Uploads our profile unless Signal already has this name. A failed upload
/// is tried again on the next connection.
async fn publish_name(mut signal: impl Signal, profile_name: Name) {
    if signal.own_profile().await.as_ref().and_then(name) != Some(profile_name.clone()) {
        let _ = signal.upload_profile(&profile_name).await;
    }
}

async fn title_group(signal: impl Signal, events: Rc<impl Events>, key: Vec<u8>, group: String) {
    if let Some(title) = signal.group_title(&key).await.as_deref().and_then(title) {
        events.titled(&group, &title);
    }
}

async fn send(
    mut signal: impl Signal,
    events: Rc<impl Events>,
    recipient: String,
    sent_at: u64,
    text: String,
) {
    let sent = async {
        let peer = outgoing::recipient(&recipient)?;
        let timer = signal.chat_timer(&peer).await;
        let message = outgoing::outgoing(&text, sent_at, timer, signal.profile_key())?;
        signal.send(peer, message, sent_at).await
    };
    if let Err(failure) = sent.await {
        events.send_failed(&recipient, sent_at, failure);
    }
}
