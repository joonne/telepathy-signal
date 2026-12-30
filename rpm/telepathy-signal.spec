Name:       telepathy-signal
Summary:    Signal connection manager for Telepathy
Version:    0.1.0
Release:    100
License:    AGPL-3.0-or-later
Source0:    %{name}-%{version}.tar.gz
BuildRequires:  cmake
BuildRequires:  dbus
BuildRequires:  pkgconfig(Qt5Core)
BuildRequires:  pkgconfig(Qt5DBus)
BuildRequires:  pkgconfig(Qt5Contacts)
BuildRequires:  pkgconfig(Qt5Test)
BuildRequires:  pkgconfig(TelepathyQt5)
BuildRequires:  pkgconfig(TelepathyQt5Service)
# Deletes expired disappearing messages from the conversation history.
BuildRequires:  pkgconfig(commhistory-qt5)
# The Rust back end in backend/; its vendor/, vendor-config.toml and
# THIRD-PARTY-LICENSES come from backend/vendor.sh, run before sfdk build.
BuildRequires:  rust >= 1.95
BuildRequires:  rust-std-static
BuildRequires:  cargo >= 1.95
BuildRequires:  protobuf-compiler
# The well-known types (google/protobuf/*.proto) that libsignal imports.
BuildRequires:  protobuf-devel
BuildRequires:  pkgconfig(openssl)
# Opens the Signal registration signal-register stores.
Requires:       signal-register
# invoker, for the privileged group; and the address book behind QtContacts.
Requires:       mapplauncherd
Requires:       qtcontacts-sqlite-qt5

# Cargo builds for the compiler's own host unless told the target.
%ifarch aarch64
%define cargo_triple aarch64-unknown-linux-gnu
%endif
%define cargo_out backend/target-rpm/%{?cargo_triple}%{!?cargo_triple:.}/release

%description
Telepathy connection manager for Signal, with Sailfish OS as the primary
device registered by the Signal account in Settings.

%prep
%setup -q -n %{name}-%{version}

%build
test -f backend/vendor-config.toml || { echo "run backend/vendor.sh before building" >&2; exit 1; }
test -f backend/THIRD-PARTY-LICENSES || { echo "run backend/vendor.sh before building" >&2; exit 1; }
# A subshell keeps cargo's cross-build environment away from CMake.
(
cd backend
# Keep cargo's cache, configuration and output apart from host builds in the tree.
export CARGO_HOME="$PWD/.cargo-rpm"
export CARGO_TARGET_DIR="$PWD/target-rpm"
mkdir -p "$CARGO_HOME"
sed "s|directory = \"vendor\"|directory = \"$PWD/vendor\"|" vendor-config.toml > "$CARGO_HOME/config.toml"
export PROTOC=/usr/bin/protoc
%ifarch aarch64
export SB2_RUST_TARGET_TRIPLE=%{cargo_triple}
export CARGO_BUILD_TARGET=%{cargo_triple}
export CFLAGS_aarch64_unknown_linux_gnu="$CFLAGS"
export CXXFLAGS_aarch64_unknown_linux_gnu="$CXXFLAGS"
# sb2 maps cc to the target compiler; host code (build scripts, and the SQLite
# that sqlx-macros links) needs host-gcc. cc-rs adds the generic CFLAGS to
# every compile, so rpm's target flags must only reach the target's.
unset CFLAGS CXXFLAGS
export HOST_CC=host-gcc
export CC_i686_unknown_linux_gnu=host-gcc
export CFLAGS_i686_unknown_linux_gnu=-O2
export CXXFLAGS_i686_unknown_linux_gnu=-O2
export CARGO_TARGET_AARCH64_UNKNOWN_LINUX_GNU_LINKER=aarch64-meego-linux-gnu-gcc
export CC_aarch64_unknown_linux_gnu=aarch64-meego-linux-gnu-gcc
export CXX_aarch64_unknown_linux_gnu=aarch64-meego-linux-gnu-g++
export AR_aarch64_unknown_linux_gnu=aarch64-meego-linux-gnu-ar
export PKG_CONFIG_ALLOW_CROSS_aarch64_unknown_linux_gnu=1
# No libclang for boring-sys's bindgen here: bindings made on a PC
# (backend/boring-bindings/README.md).
export BORING_BSSL_PREGENERATED_BINDINGS="$PWD/boring-bindings/%{cargo_triple}.rs"
%endif
# First with a scripted Signal for the end-to-end test; the dependencies
# are shared, so only the back end itself is built twice.
cargo build --release --offline --locked --lib --features scripted
cp "$CARGO_TARGET_DIR/${CARGO_BUILD_TARGET:-}/release/libsignal_backend.a" libsignal_backend_scripted.a
cargo build --release --offline --locked --lib
)
%cmake -B build -DSIGNAL_BACKEND_LIBRARY="$PWD/%{cargo_out}/libsignal_backend.a" \
    -DSIGNAL_BACKEND_SCRIPTED_LIBRARY="$PWD/backend/libsignal_backend_scripted.a"
%make_build -C build

%check
ctest --test-dir build --output-on-failure
# The back end's tests run on the host: cargo test in backend/.

%install
%make_install -C build

%post
# Mission Control reads the managers only when it starts, and skips accounts
# of a manager it does not know. D-Bus starts it again when next needed.
if [ "$1" -eq 1 ]; then
    # Busybox pkill -x sees only the first 15 characters of the name.
    pkill -f "^/usr/libexec/mission-control-5" || :
else
    # A running manager keeps the old code: switching the account off and on
    # reuses it. Mission Control starts the new one and reconnects at once.
    pkill -f "^/usr/libexec/telepathy-signal$" || :
fi

%files
%license LICENSE backend/THIRD-PARTY-LICENSES
%{_libexecdir}/telepathy-signal
%{_datadir}/telepathy/managers/signal.manager
%{_datadir}/dbus-1/services/org.freedesktop.Telepathy.ConnectionManager.signal.service
%{_datadir}/mapplauncherd/privileges.d/telepathy-signal.privileges
