//! Keeps the Storage Service current: a wish to sync waits until changes
//! settle, so a burst of them becomes one sync.

use std::future::Future;
use std::rc::Rc;
use std::time::Duration;

use futures_util::FutureExt;
use tokio::sync::Notify;

/// How long a wish waits for more changes before syncing.
pub const SETTLE: Duration = Duration::from_secs(10);

/// Syncs once per settled burst of wishes; a wish made while syncing is
/// kept after.
pub async fn keep_storage<F, S>(wanted: Rc<Notify>, sync: S)
where
    S: Fn() -> F,
    F: Future<Output = ()>,
{
    loop {
        wanted.notified().await;
        tokio::time::sleep(SETTLE).await;
        // The wishes made while settling are this sync's.
        let _ = wanted.notified().now_or_never();
        sync().await;
    }
}
