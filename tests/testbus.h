#pragma once

// A private dbus-daemon per test, so tests neither need nor touch a session bus.
// test-bus.conf avoids what the SDK build environment lacks: XDG_RUNTIME_DIR
// and a passwd entry for the build user.

#include <QDBusConnection>
#include <QProcess>
#include <QString>

class TestBus
{
public:
    TestBus()
    {
        m_daemon.start(QStringLiteral("dbus-daemon"),
                       {QStringLiteral("--config-file=" TEST_BUS_CONFIG), QStringLiteral("--nofork"),
                        QStringLiteral("--nopidfile"), QStringLiteral("--print-address")});
        m_daemon.waitForReadyRead();
        m_address = QString::fromUtf8(m_daemon.readLine()).trimmed();
        m_connection = QDBusConnection::connectToBus(m_address, QStringLiteral("test-bus"));
    }

    ~TestBus()
    {
        QDBusConnection::disconnectFromBus(QStringLiteral("test-bus"));
        m_daemon.kill();
        m_daemon.waitForFinished();
    }

    QDBusConnection connection() const { return m_connection; }
    QString address() const { return m_address; }

private:
    QProcess m_daemon;
    QString m_address;
    QDBusConnection m_connection{QString()};
};
