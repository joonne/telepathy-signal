//! Chats begun at a phone number identity (PNI) and the accounts (ACIs)
//! that answered them. A reply carrying a verified PNI signature links the
//! two; the chat keeps the PNI it began with.

use std::collections::BTreeMap;

use presage::libsignal_service::protocol::ServiceId;

#[derive(Debug, Default, PartialEq)]
pub struct Links {
    accounts: BTreeMap<String, String>,
    chats: BTreeMap<String, String>,
}

impl Links {
    /// Links as `serialize` writes them: `PNI:<uuid> <aci>` lines. Lines that
    /// link anything else are left out.
    pub fn parse(text: &str) -> Self {
        let mut links = Links::default();
        for line in text.lines() {
            let mut ids = line.split(' ').map(ServiceId::parse_from_service_id_string);
            if let (
                Some(Some(pni @ ServiceId::Pni(_))),
                Some(Some(aci @ ServiceId::Aci(_))),
                None,
            ) = (ids.next(), ids.next(), ids.next())
            {
                links.link(&pni.service_id_string(), &aci.service_id_string());
            }
        }
        links
    }

    pub fn serialize(&self) -> String {
        self.accounts
            .iter()
            .map(|(pni, aci)| format!("{pni} {aci}\n"))
            .collect()
    }

    /// Links the chat begun at `pni` to the account `aci`; false when they
    /// were linked already.
    pub fn link(&mut self, pni: &str, aci: &str) -> bool {
        if self.accounts.get(pni).map(String::as_str) == Some(aci) {
            return false;
        }
        if let Some(previous) = self.accounts.insert(pni.to_owned(), aci.to_owned()) {
            self.chats.remove(&previous);
        }
        if let Some(previous) = self.chats.insert(aci.to_owned(), pni.to_owned()) {
            self.accounts.remove(&previous);
        }
        true
    }

    /// The chat a peer's messages belong in: the PNI the chat began at, if
    /// linked, else the peer's own ID.
    pub fn chat(&self, id: &str) -> String {
        self.chats.get(id).cloned().unwrap_or_else(|| id.to_owned())
    }

    /// The account to write to for a chat: its linked ACI, else the chat's ID.
    pub fn account(&self, id: &str) -> String {
        self.accounts
            .get(id)
            .cloned()
            .unwrap_or_else(|| id.to_owned())
    }
}
