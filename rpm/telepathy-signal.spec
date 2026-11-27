Name:       telepathy-signal
Summary:    Signal connection manager for Telepathy
Version:    0.1.0
Release:    1
License:    AGPL-3.0-or-later
Source0:    %{name}-%{version}.tar.gz
BuildRequires:  cmake
BuildRequires:  dbus
BuildRequires:  pkgconfig(Qt5Core)
BuildRequires:  pkgconfig(Qt5DBus)
BuildRequires:  pkgconfig(Qt5Test)
BuildRequires:  pkgconfig(TelepathyQt5)
BuildRequires:  pkgconfig(TelepathyQt5Service)

%description
Telepathy connection manager for Signal, with Sailfish OS as the primary
device registered by the Signal account in Settings.

%prep
%setup -q -n %{name}-%{version}

%build
%cmake -B build
%make_build -C build

%check
ctest --test-dir build --output-on-failure

%install
%make_install -C build

%files
%{_libexecdir}/telepathy-signal
%{_datadir}/telepathy/managers/signal.manager
%{_datadir}/dbus-1/services/org.freedesktop.Telepathy.ConnectionManager.signal.service
