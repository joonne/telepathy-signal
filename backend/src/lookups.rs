//! The last lookup of the address book's numbers, kept to look them up
//! again when someone not yet linked writes with their profile key: Signal
//! then gives their number as their account, linking the two at once.

use std::cell::RefCell;
use std::collections::HashSet;

use presage::libsignal_service::protocol::ServiceId;
use tokio::sync::Notify;

/// Numbers looked up, and what each was found as.
#[derive(Debug, Clone, PartialEq)]
pub struct Lookup {
    pub numbers: Vec<String>,
    pub found: Vec<(String, String)>,
}

#[derive(Default)]
pub struct Lookups {
    last: RefCell<Option<Lookup>>,
    repeated_for: RefCell<HashSet<String>>,
    looked_up: Notify,
}

impl Lookups {
    pub fn done(&self, lookup: Lookup) {
        *self.last.borrow_mut() = Some(lookup);
        self.looked_up.notify_waiters();
    }

    /// Ends once some lookup is done.
    pub async fn looked_up(&self) {
        let done = self.looked_up.notified();
        if self.last.borrow().is_none() {
            done.await;
        }
    }

    /// The last lookup, to repeat with new profile keys: when it found some
    /// number only by its phone number identity.
    pub fn again(&self) -> Option<Lookup> {
        let last = self.last.borrow().clone()?;
        let pni_only = last.found.iter().any(|(_, id)| {
            matches!(
                ServiceId::parse_from_service_id_string(id),
                Some(ServiceId::Pni(_))
            )
        });
        pni_only.then_some(last)
    }

    /// The last lookup, to repeat with `sender`'s profile key: as `again`,
    /// when it did not find the sender's account. Once per sender.
    pub fn again_for(&self, sender: &str) -> Option<Lookup> {
        let last = self.again()?;
        let found = last.found.iter().any(|(_, id)| id == sender);
        if found || !self.repeated_for.borrow_mut().insert(sender.to_owned()) {
            return None;
        }
        Some(last)
    }
}
