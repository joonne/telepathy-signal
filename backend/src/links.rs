//! A person's phone number identity (PNI) linked to their account (ACI):
//! one chat, kept under the ID it began at. What is written to the chat goes
//! to the account.

use std::collections::BTreeMap;

use presage::libsignal_service::protocol::ServiceId;

/// Which ID a linked chat is kept under.
#[derive(Debug, Clone, Copy, PartialEq)]
pub enum Kept {
    Pni,
    Aci,
}

/// The chat is kept where it began: at the account if its chat began first
/// or alone, else at the PNI.
pub fn kept(pni_began: Option<u64>, aci_began: Option<u64>) -> Kept {
    match (pni_began, aci_began) {
        (None, Some(_)) => Kept::Aci,
        (Some(pni), Some(aci)) if aci < pni => Kept::Aci,
        _ => Kept::Pni,
    }
}

#[derive(Debug, Default, PartialEq)]
pub struct Links {
    /// Each PNI's account, and which of the two the chat is kept under.
    links: BTreeMap<String, (String, Kept)>,
}

impl Links {
    /// Links as `serialize` writes them: the kept ID, then the other, one a
    /// `PNI:<uuid>` and the other an account. Lines that link anything else
    /// are left out.
    pub fn parse(text: &str) -> Self {
        let mut links = Links::default();
        for line in text.lines() {
            let mut ids = line.split(' ').map(ServiceId::parse_from_service_id_string);
            match (ids.next(), ids.next(), ids.next()) {
                (
                    Some(Some(pni @ ServiceId::Pni(_))),
                    Some(Some(aci @ ServiceId::Aci(_))),
                    None,
                ) => {
                    links.link(
                        &pni.service_id_string(),
                        &aci.service_id_string(),
                        Kept::Pni,
                    );
                }
                (
                    Some(Some(aci @ ServiceId::Aci(_))),
                    Some(Some(pni @ ServiceId::Pni(_))),
                    None,
                ) => {
                    links.link(
                        &pni.service_id_string(),
                        &aci.service_id_string(),
                        Kept::Aci,
                    );
                }
                _ => {}
            }
        }
        links
    }

    pub fn serialize(&self) -> String {
        self.links
            .iter()
            .map(|(pni, (aci, kept))| match kept {
                Kept::Pni => format!("{pni} {aci}\n"),
                Kept::Aci => format!("{aci} {pni}\n"),
            })
            .collect()
    }

    /// Links `pni` to the account `aci`, keeping the chat under `kept`;
    /// false when they were linked so already.
    pub fn link(&mut self, pni: &str, aci: &str, kept: Kept) -> bool {
        let link = (aci.to_owned(), kept);
        if self.links.get(pni) == Some(&link) {
            return false;
        }
        self.links.retain(|_, (linked, _)| linked != aci);
        self.links.insert(pni.to_owned(), link);
        true
    }

    /// The chat a peer's events belong in: the kept ID of its link, else
    /// the peer's own ID.
    pub fn chat(&self, id: &str) -> String {
        self.links
            .iter()
            .find_map(|(pni, (aci, kept))| match kept {
                Kept::Pni if aci == id => Some(pni.clone()),
                Kept::Aci if pni == id => Some(aci.clone()),
                _ => None,
            })
            .unwrap_or_else(|| id.to_owned())
    }

    /// Whether `id` is either side of a link.
    pub fn linked(&self, id: &str) -> bool {
        self.links
            .iter()
            .any(|(pni, (aci, _))| pni == id || aci == id)
    }

    /// The account to write to for a chat: a PNI's linked account, else the
    /// chat's ID.
    pub fn account(&self, id: &str) -> String {
        self.links
            .get(id)
            .map(|(aci, _)| aci.clone())
            .unwrap_or_else(|| id.to_owned())
    }
}
