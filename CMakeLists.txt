cmake_minimum_required(VERSION 3.16)
project(telepathy-signal VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

include(GNUInstallDirs)
find_package(Qt5 REQUIRED COMPONENTS Core DBus Contacts Test)
find_package(PkgConfig REQUIRED)
pkg_check_modules(TP REQUIRED IMPORTED_TARGET TelepathyQt5 TelepathyQt5Service)
pkg_check_modules(COMMHISTORY REQUIRED IMPORTED_TARGET commhistory-qt5)

add_library(signal-cm STATIC
    src/backend.h
    src/connection.cpp
    src/messageparts.cpp
    src/peername.cpp
    src/discovery.cpp
    src/privatefile.cpp
    src/accountname.cpp
    src/groupsadaptor.cpp
    src/disappearing.cpp
    src/readreceipts.cpp
    src/typists.cpp
    src/owntyping.cpp
    src/expirer.cpp
    src/expiry.cpp
    src/historyeraser.cpp
    src/historywriter.cpp
    src/protocol.cpp
    src/sharedfiles.cpp
    src/textchannel.cpp
)
target_include_directories(signal-cm PUBLIC src)
target_link_libraries(signal-cm PUBLIC Qt5::Core Qt5::DBus Qt5::Contacts PkgConfig::TP PkgConfig::COMMHISTORY)

# Adapts the C interface of the Presage back end; the implementation is
# linked in separately (a fake in tests).
add_library(signal-presage STATIC
    src/presagebackend.cpp
    src/signal_backend.h
)
target_link_libraries(signal-presage PUBLIC signal-cm)

# The Rust back end (backend/), built by cargo before CMake runs, as
# rpm/telepathy-signal.spec does. Without it only the tests are built.
set(SIGNAL_BACKEND_LIBRARY "" CACHE FILEPATH "libsignal_backend.a from backend/")
if(SIGNAL_BACKEND_LIBRARY)
    add_library(signal-backend STATIC IMPORTED)
    # The system libraries cargo reports with --print native-static-libs.
    set_target_properties(signal-backend PROPERTIES
        IMPORTED_LOCATION ${SIGNAL_BACKEND_LIBRARY}
        INTERFACE_LINK_LIBRARIES "crypto;gcc_s;util;rt;pthread;m;dl;c")

    add_executable(telepathy-signal src/main.cpp src/addressbook.cpp)
    target_link_libraries(telepathy-signal PRIVATE signal-presage signal-backend)

    install(TARGETS telepathy-signal DESTINATION ${CMAKE_INSTALL_LIBEXECDIR})
else()
    message(STATUS "SIGNAL_BACKEND_LIBRARY not set: building the tests only")
endif()
install(FILES data/signal.manager DESTINATION ${CMAKE_INSTALL_DATADIR}/telepathy/managers)
install(FILES data/org.freedesktop.Telepathy.ConnectionManager.signal.service
        DESTINATION ${CMAKE_INSTALL_DATADIR}/dbus-1/services)
install(FILES data/telepathy-signal.privileges
        DESTINATION ${CMAKE_INSTALL_DATADIR}/mapplauncherd/privileges.d)

enable_testing()
foreach(test protocol connection handles messageparts peername accountname expiry expirer disappearing readreceipts discovery typists owntyping)
    add_executable(tst_${test} tests/tst_${test}.cpp)
    target_link_libraries(tst_${test} PRIVATE signal-cm Qt5::Test)
    target_compile_definitions(tst_${test} PRIVATE
        TEST_BUS_CONFIG="${CMAKE_CURRENT_SOURCE_DIR}/tests/test-bus.conf"
        MANAGER_FILE="${CMAKE_CURRENT_SOURCE_DIR}/data/signal.manager")
    add_test(NAME ${test} COMMAND tst_${test})
endforeach()

# The connection keeps the conversation history: keep it local, as below.
set_tests_properties(connection PROPERTIES
    ENVIRONMENT "XDG_DATA_HOME=/tmp/telepathy-signal-connection")

add_executable(tst_historyeraser tests/tst_historyeraser.cpp)
target_link_libraries(tst_historyeraser PRIVATE signal-cm Qt5::Test)
add_test(NAME historyeraser COMMAND tst_historyeraser)
set_tests_properties(historyeraser PROPERTIES
    # SQLite journals fail on the SDK's shared host folders: keep it local.
    ENVIRONMENT "XDG_DATA_HOME=/tmp/telepathy-signal-historyeraser")

add_executable(tst_historywriter tests/tst_historywriter.cpp)
target_link_libraries(tst_historywriter PRIVATE signal-cm Qt5::Test)
add_test(NAME historywriter COMMAND tst_historywriter)
set_tests_properties(historywriter PROPERTIES
    ENVIRONMENT "XDG_DATA_HOME=/tmp/telepathy-signal-historywriter")

add_executable(tst_presagebackend tests/tst_presagebackend.cpp tests/fake/fakesignalbackend.cpp)
target_link_libraries(tst_presagebackend PRIVATE signal-presage Qt5::Test)
add_test(NAME presagebackend COMMAND tst_presagebackend)

# The back end built with its "scripted" feature, for the end-to-end test:
# telepathy-signal's C++ with the real back end and a scripted Signal.
set(SIGNAL_BACKEND_SCRIPTED_LIBRARY "" CACHE FILEPATH
    "libsignal_backend.a from backend/, built with --features scripted")
if(SIGNAL_BACKEND_SCRIPTED_LIBRARY)
    add_library(signal-backend-scripted STATIC IMPORTED)
    set_target_properties(signal-backend-scripted PROPERTIES
        IMPORTED_LOCATION ${SIGNAL_BACKEND_SCRIPTED_LIBRARY}
        INTERFACE_LINK_LIBRARIES "crypto;gcc_s;util;rt;pthread;m;dl;c")
    add_executable(tst_endtoend tests/tst_endtoend.cpp)
    target_link_libraries(tst_endtoend PRIVATE signal-presage signal-backend-scripted Qt5::Test)
    add_test(NAME endtoend COMMAND tst_endtoend)
endif()
