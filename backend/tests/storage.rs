use std::cell::Cell;
use std::rc::Rc;
use std::time::Duration;

use signal_backend::storage::{SETTLE, keep_storage};
use tokio::sync::Notify;

/// Runs the keeper on a paused clock for `script`, counting the syncs.
fn kept(script: impl AsyncFnOnce(Rc<Notify>, Rc<Cell<usize>>)) -> usize {
    let runtime = tokio::runtime::Builder::new_current_thread()
        .enable_all()
        .start_paused(true)
        .build()
        .unwrap();
    let local = tokio::task::LocalSet::new();
    local.block_on(&runtime, async {
        let wanted = Rc::new(Notify::new());
        let synced = Rc::new(Cell::new(0));
        let counter = synced.clone();
        let keeper = tokio::task::spawn_local(keep_storage(wanted.clone(), move || {
            let counter = counter.clone();
            async move {
                // A sync takes a while.
                tokio::time::sleep(Duration::from_secs(5)).await;
                counter.set(counter.get() + 1);
            }
        }));
        script(wanted, synced.clone()).await;
        keeper.abort();
        synced.get()
    })
}

#[test]
fn a_wish_is_kept_once_it_settles() {
    let synced = kept(async |wanted, synced| {
        wanted.notify_one();
        tokio::time::sleep(SETTLE - Duration::from_secs(1)).await;
        assert_eq!(synced.get(), 0, "synced before settling");
        tokio::time::sleep(Duration::from_secs(10)).await;
    });

    assert_eq!(synced, 1);
}

#[test]
fn wishes_while_settling_are_kept_together() {
    let synced = kept(async |wanted, _| {
        wanted.notify_one();
        tokio::time::sleep(Duration::from_secs(3)).await;
        wanted.notify_one();
        wanted.notify_one();
        tokio::time::sleep(SETTLE * 3).await;
    });

    assert_eq!(synced, 1);
}

#[test]
fn a_wish_while_syncing_is_kept_after() {
    let synced = kept(async |wanted, _| {
        wanted.notify_one();
        tokio::time::sleep(SETTLE + Duration::from_secs(2)).await;
        wanted.notify_one();
        tokio::time::sleep(SETTLE * 3).await;
    });

    assert_eq!(synced, 2);
}

#[test]
fn without_a_wish_nothing_is_kept() {
    assert_eq!(kept(async |_, _| tokio::time::sleep(SETTLE * 3).await), 0);
}
