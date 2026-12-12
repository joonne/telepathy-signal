//! A person's phone number identity (PNI) linked to their account (ACI):
//! one chat, kept at the PNI, as People knows the person by their number.
//! What is written to the chat goes to the account.

use std::collections::BTreeMap;

use presage::libsignal_service::protocol::ServiceId;

#[derive(Debug, Default, PartialEq)]
pub struct Links {
    /// Each PNI's account.
    links: BTreeMap<String, String>,
}

impl Links {
    /// Links as `serialize` writes them, a `PNI:<uuid>` then its account.
    /// Releases 44 to 56 also wrote the account first, for a chat they kept
    /// there. Lines that link anything else are left out.
    pub fn parse(text: &str) -> Self {
        let mut links = Links::default();
        for line in text.lines() {
            let mut ids = line.split(' ').map(ServiceId::parse_from_service_id_string);
            match (ids.next(), ids.next(), ids.next()) {
                (
                    Some(Some(pni @ ServiceId::Pni(_))),
                    Some(Some(aci @ ServiceId::Aci(_))),
                    None,
                )
                | (
                    Some(Some(aci @ ServiceId::Aci(_))),
                    Some(Some(pni @ ServiceId::Pni(_))),
                    None,
                ) => {
                    links.link(&pni.service_id_string(), &aci.service_id_string());
                }
                _ => {}
            }
        }
        links
    }

    pub fn serialize(&self) -> String {
        self.links
            .iter()
            .map(|(pni, aci)| format!("{pni} {aci}\n"))
            .collect()
    }

    /// Links `pni` to the account `aci`; false when they were linked so
    /// already.
    pub fn link(&mut self, pni: &str, aci: &str) -> bool {
        if self.links.get(pni).map(String::as_str) == Some(aci) {
            return false;
        }
        self.links.retain(|_, linked| linked != aci);
        self.links.insert(pni.to_owned(), aci.to_owned());
        true
    }

    /// The chat a peer's events belong in: the PNI an account is linked to,
    /// else the peer's own ID.
    pub fn chat(&self, id: &str) -> String {
        self.chats()
            .into_iter()
            .find_map(|(linked, chat)| (linked == id).then_some(chat))
            .unwrap_or_else(|| id.to_owned())
    }

    /// Each linked account, with the PNI its chat is kept at.
    pub fn chats(&self) -> Vec<(String, String)> {
        self.links
            .iter()
            .map(|(pni, aci)| (aci.clone(), pni.clone()))
            .collect()
    }

    /// Whether `id` is either side of a link.
    pub fn linked(&self, id: &str) -> bool {
        self.links.iter().any(|(pni, aci)| pni == id || aci == id)
    }

    /// The account to write to for a chat: a PNI's linked account, else the
    /// chat's ID.
    pub fn account(&self, id: &str) -> String {
        self.links.get(id).cloned().unwrap_or_else(|| id.to_owned())
    }
}
