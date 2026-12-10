#!/bin/sh

# Vendor all crates (including git dependencies) into vendor/ and write the
# matching cargo source replacement to vendor-config.toml, so that
# rpm/telepathy-signal.spec can build offline in the Sailfish SDK, and the
# licences of the crates it links to THIRD-PARTY-LICENSES (cargo-about,
# configured in about.toml), which the RPM installs.
# Run before every sfdk build after Cargo.lock changes.

set -eu
cd "$(dirname "$0")"
cargo about --version >/dev/null 2>&1 || { echo "needs cargo-about: cargo install --locked --features cli cargo-about" >&2; exit 1; }
rm -rf vendor
cargo vendor --locked --versioned-dirs vendor > vendor-config.toml
cargo about generate --offline --locked -o THIRD-PARTY-LICENSES about.hbs
