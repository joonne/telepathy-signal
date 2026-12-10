# telepathy-signal

A Telepathy connection manager for Signal on Sailfish OS: a TelepathyQt front end (C++) over a Rust back end built on [Presage](https://github.com/joonne/presage/tree/sailfish).
Part of [sailfish-telepathy](https://github.com/joonne/sailfish-telepathy), which has the account plugin, `signal-register` and the SDK Rust toolchain it needs.

## Build

Needs the `SailfishOS-5.2.0.22-aarch64-rust` SDK target ([how](https://github.com/joonne/sailfish-telepathy/blob/main/docs/sdk-rust-toolchain.md)), and on the PC cargo-about (`cargo install --locked --features cli cargo-about`), with which `vendor.sh` lists the licences of the linked crates.

```sh
backend/vendor.sh        # after every Cargo.lock change
sfdk -c target=SailfishOS-5.2.0.22-aarch64-rust -c no-snapshot build
```

The RPM lands in `RPMS/`; the C++ tests run during the build.

## Test on the PC

```sh
cd backend && cargo test && cargo clippy --all-targets && cargo fmt --check
```

## Install

```sh
devel-su pkcon -y -p install-local ~/telepathy-signal-*.rpm
pkill mission-control-5    # first install only
```

Needs `signal-register` from sailfish-telepathy.

## Licence

AGPL-3.0-or-later ([LICENSE](LICENSE)), as Presage and libsignal, which it links, are AGPL-3.0.
