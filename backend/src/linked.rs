//! Keeps a chat begun at a phone number identity one chat once its owner's
//! account answers: telepathy-signal hears of the account by the chat's PNI,
//! and what it sends to the PNI goes to the account.

use std::cell::RefCell;
use std::fs;
use std::os::unix::fs::PermissionsExt;
use std::path::PathBuf;

use presage::libsignal_service::protocol::{Aci, Pni, ServiceId};

use crate::contact::Name;
use crate::device::Device;
use crate::group::{GroupInfo, MemberRole};
use crate::incoming::Incoming;
use crate::links::Links;
use crate::outgoing::SendFailure;
use crate::quote::{IncomingQuote, OutgoingQuote};
use crate::reaction::OwnReaction;
use crate::reaction::Reaction;
use crate::receipt::Kind;
use crate::session::{Command, Events, Failure};
use crate::timer::TimerChange;
use crate::typing::Typing;

type OnChange = Box<dyn Fn(&[(String, String)])>;

/// The account's links, read from and saved to `path` when there is one.
pub struct LinkBook {
    links: RefCell<Links>,
    path: Option<PathBuf>,
    on_change: RefCell<Option<OnChange>>,
}

impl LinkBook {
    pub fn open(path: Option<PathBuf>) -> Self {
        let text = path
            .as_ref()
            .and_then(|path| fs::read_to_string(path).ok())
            .unwrap_or_default();
        LinkBook {
            links: RefCell::new(Links::parse(&text)),
            path,
            on_change: RefCell::new(None),
        }
    }

    /// Calls `on_change` with the chats whenever a link changes.
    pub fn on_change(&self, on_change: impl Fn(&[(String, String)]) + 'static) {
        *self.on_change.borrow_mut() = Some(Box::new(on_change));
    }

    /// Links `pni` to `aci`, and saves the links if they changed.
    pub fn link(&self, pni: Pni, aci: Aci) {
        let pni = ServiceId::from(pni).service_id_string();
        let aci = ServiceId::from(aci).service_id_string();
        if !self.links.borrow_mut().link(&pni, &aci) {
            return;
        }
        if let Some(path) = &self.path {
            // Only the account's owner reads who answered whom.
            let saved = fs::write(path, self.links.borrow().serialize())
                .and_then(|()| fs::set_permissions(path, fs::Permissions::from_mode(0o600)));
            drop(saved);
        }
        if let Some(on_change) = &*self.on_change.borrow() {
            on_change(&self.chats());
        }
    }

    pub fn chats(&self) -> Vec<(String, String)> {
        self.links.borrow().chats()
    }

    pub fn chat(&self, id: &str) -> String {
        self.links.borrow().chat(id)
    }

    pub fn linked(&self, id: &str) -> bool {
        self.links.borrow().linked(id)
    }

    fn account(&self, id: &str) -> String {
        self.links.borrow().account(id)
    }

    /// The command with its chats named by the accounts to write to.
    pub fn command(&self, command: Command) -> Command {
        match command {
            Command::Send {
                recipient,
                sent_at,
                text,
                quote,
            } => Command::Send {
                recipient: self.account(&recipient),
                sent_at,
                text,
                quote: quote.map(|quote| OutgoingQuote {
                    author: self.account(&quote.author),
                    ..quote
                }),
            },
            Command::SendToGroup {
                group,
                sent_at,
                text,
                quote,
            } => Command::SendToGroup {
                group,
                sent_at,
                text,
                quote: quote.map(|quote| OutgoingQuote {
                    author: self.account(&quote.author),
                    ..quote
                }),
            },
            Command::SendReaction {
                chat,
                sent_at,
                reaction,
            } => Command::SendReaction {
                chat: self.account(&chat),
                sent_at,
                reaction: OwnReaction {
                    target_author: self.account(&reaction.target_author),
                    ..reaction
                },
            },
            Command::SendDelete {
                chat,
                sent_at,
                target_sent_at,
            } => Command::SendDelete {
                chat: self.account(&chat),
                sent_at,
                target_sent_at,
            },
            Command::SendEdit {
                chat,
                sent_at,
                target_sent_at,
                text,
                quote,
            } => Command::SendEdit {
                chat: self.account(&chat),
                sent_at,
                target_sent_at,
                text,
                quote: quote.map(|quote| OutgoingQuote {
                    author: self.account(&quote.author),
                    ..quote
                }),
            },
            Command::Acknowledge { sender, sent_at } => Command::Acknowledge {
                sender: self.account(&sender),
                sent_at,
            },
            Command::Typing { chat, started } => Command::Typing {
                chat: self.account(&chat),
                started,
            },
            Command::MarkRead { sender, sent_at } => Command::MarkRead {
                sender: self.account(&sender),
                sent_at,
            },
            Command::Forget { chat, sent_at } => Command::Forget {
                chat: self.account(&chat),
                sent_at,
            },
            Command::SendFiles {
                chat,
                sent_at,
                files,
                caption,
            } => Command::SendFiles {
                chat: self.account(&chat),
                sent_at,
                files,
                caption,
            },
            command => command,
        }
    }
}

/// Events with linked accounts named by the chats they answered.
pub struct Linked<E> {
    pub events: E,
    pub book: std::rc::Rc<LinkBook>,
}

impl<E: Events> Linked<E> {
    fn chat(&self, id: &str) -> String {
        self.book.chat(id)
    }

    fn reaction(&self, reaction: &Reaction) -> Reaction {
        Reaction {
            sender: self.chat(&reaction.sender),
            target_author: self.chat(&reaction.target_author),
            ..reaction.clone()
        }
    }

    fn incoming(&self, message: &Incoming) -> Incoming {
        Incoming {
            sender: self.chat(&message.sender),
            group: message.group.clone(),
            sent_at: message.sent_at,
            text: message.text.clone(),
            expire_timer: message.expire_timer,
            files: message.files.clone(),
            quote: message.quote.as_ref().map(|quote| IncomingQuote {
                author: quote.author.as_deref().map(|author| self.chat(author)),
                ..quote.clone()
            }),
        }
    }
}

impl<E: Events> Events for Linked<E> {
    fn connected(&self) {
        let chats = self.book.chats();
        if !chats.is_empty() {
            self.events.linked(&chats);
        }
        self.events.connected();
    }
    fn failed(&self, failure: Failure) {
        self.events.failed(failure);
    }
    fn message_received(&self, message: &Incoming) {
        self.events.message_received(&self.incoming(message));
    }
    fn read_elsewhere(&self, author: &str, sent_at: u64) {
        self.events.read_elsewhere(&self.chat(author), sent_at);
    }
    fn sent_elsewhere(&self, message: &Incoming) {
        self.events.sent_elsewhere(&self.incoming(message));
    }
    fn edited_elsewhere(&self, message: &Incoming) {
        self.events.edited_elsewhere(&self.incoming(message));
    }
    fn send_failed(&self, recipient: &str, sent_at: u64, failure: SendFailure) {
        self.events
            .send_failed(&self.chat(recipient), sent_at, failure);
    }
    fn receipt(&self, peer: &str, sent_at: u64, kind: Kind) {
        self.events.receipt(&self.chat(peer), sent_at, kind);
    }
    fn named(&self, peer: &str, name: &Name) {
        self.events.named(&self.chat(peer), name);
    }
    fn avatar(&self, peer: &str, token: &str, picture: &[u8]) {
        self.events.avatar(&self.chat(peer), token, picture);
    }
    fn group_picture(&self, group: &str, token: &str, picture: &[u8]) {
        self.events.group_picture(group, token, picture);
    }
    fn listed(&self, peers: &[String]) {
        let peers: Vec<String> = peers.iter().map(|peer| self.chat(peer)).collect();
        self.events.listed(&peers);
    }
    fn titled(&self, group: &str, title: &str) {
        self.events.titled(group, title);
    }
    fn groups(&self, groups: &[GroupInfo]) {
        let groups: Vec<GroupInfo> = groups
            .iter()
            .map(|group| GroupInfo {
                members: group.members.iter().map(|m| self.chat(m)).collect(),
                roles: (group.roles.iter())
                    .map(|role| MemberRole {
                        member: self.chat(&role.member),
                        ..role.clone()
                    })
                    .collect(),
                ..group.clone()
            })
            .collect();
        self.events.groups(&groups);
    }
    fn timer_changed(&self, change: &TimerChange) {
        self.events.timer_changed(&TimerChange {
            sender: self.chat(&change.sender),
            ..change.clone()
        });
    }
    fn edited(&self, message: &Incoming) {
        self.events.edited(&self.incoming(message));
    }
    fn deleted(&self, sender: &str, sent_at: u64) {
        self.events.deleted(&self.chat(sender), sent_at);
    }
    fn reacted(&self, reaction: &Reaction) {
        self.events.reacted(&self.reaction(reaction));
    }
    fn typing(&self, typing: &Typing) {
        self.events.typing(&Typing {
            sender: self.chat(&typing.sender),
            ..typing.clone()
        });
    }
    fn reacted_elsewhere(&self, reaction: &Reaction) {
        self.events.reacted_elsewhere(&self.reaction(reaction));
    }
    fn discovered(&self, found: &[(String, String)]) {
        let found: Vec<(String, String)> = found
            .iter()
            .map(|(number, account)| (number.clone(), self.chat(account)))
            .collect();
        self.events.discovered(&found);
    }
    fn expiring(&self, chat: &str, sent_at: u64, timer: u32) {
        self.events.expiring(&self.chat(chat), sent_at, timer);
    }
    fn linked(&self, chats: &[(String, String)]) {
        self.events.linked(chats);
    }
    fn devices(&self, devices: &[Device]) {
        self.events.devices(devices);
    }
    fn device_linked(&self, linked: bool) {
        self.events.device_linked(linked);
    }
    fn note(&self, line: &str) {
        self.events.note(line);
    }
}
