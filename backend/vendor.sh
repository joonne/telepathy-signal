#!/bin/sh

# Vendor all crates (including git dependencies) into vendor/ and write the
# matching cargo source replacement to vendor-config.toml, so that
# rpm/telepathy-signal.spec can build offline in the Sailfish SDK.
# Run before every sfdk build after Cargo.lock changes.

set -eu
cd "$(dirname "$0")"
rm -rf vendor
cargo vendor --locked --versioned-dirs vendor > vendor-config.toml
