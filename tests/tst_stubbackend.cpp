#include <QtTest>

#include "stubbackend.h"

class TestStubBackend : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void reportsConnectedAfterStart()
    {
        StubBackend backend;
        QSignalSpy connected(&backend, &Backend::connected);

        backend.start();

        QTRY_COMPARE(connected.count(), 1);
    }
};

QTEST_GUILESS_MAIN(TestStubBackend)
#include "tst_stubbackend.moc"
