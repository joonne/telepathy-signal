# BoringSSL bindings for the device build

Contact discovery (Presage's `cdsi` feature) needs libsignal-net, which uses
BoringSSL through `boring-sys`. Its build script runs bindgen, which needs
libclang; the Sailfish OS SDK tooling has none. So the bindings are generated
on a PC and `boring-sys` (fork: github.com/joonne/boring, branch `sailfish`)
takes them from `BORING_BSSL_PREGENERATED_BINDINGS`, which the RPM spec sets.
Host builds (`cargo test`) run bindgen as usual.

`aarch64-unknown-linux-gnu.rs` is for boring-sys signal-v5.4.0 with the
Sailfish OS 5.2.0.22 aarch64 sysroot. Regenerate it when boring-sys or
BoringSSL changes:

```sh
B=$(ls -d ~/.cargo/git/checkouts/boring-*/<commit>)   # the boring-sys in Cargo.lock
cp -r $B/boring-sys/deps/boringssl /tmp/boringssl
(cd /tmp/boringssl && git init -q && git apply --whitespace=fix $B/boring-sys/patches/boring-pq.patch)
cd generator && cargo run --release -- /tmp/boringssl/include \
    ~/SailfishOS/mersdk/targets/SailfishOS-5.2.0.22-aarch64.default \
    aarch64-unknown-linux-gnu ../aarch64-unknown-linux-gnu.rs
```

The generator uses the bindgen version and options of boring-sys's
`generate_bindings()` and applies the same `boring-pq.patch` that boring-sys
applies by default; keep them in step.
