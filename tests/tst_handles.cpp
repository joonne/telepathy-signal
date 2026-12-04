#include <QtTest>

#include "handles.h"

namespace {

const QString Alice = QStringLiteral("1d4a6a5e-0e2f-4c2b-9a51-6a0f7e1c2b3d");
const QString Bob = QStringLiteral("7f3c9b2a-5d1e-4f60-8b7a-2c9d0e4f1a6b");

} // namespace

class TestHandles : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void sameIdKeepsItsHandle()
    {
        Handles handles;

        QCOMPARE(handles.ensure(Alice), handles.ensure(Alice));
    }

    void differentIdsGetDifferentHandles()
    {
        Handles handles;

        QVERIFY(handles.ensure(Alice) != handles.ensure(Bob));
    }

    void handleLeadsBackToItsId()
    {
        Handles handles;
        const uint alice = handles.ensure(Alice);

        QCOMPARE(handles.id(alice), Alice);
        QCOMPARE(handles.id(alice + 100), QString());
    }

    void parsesAGroupIdCaseInsensitively()
    {
        const QString id = QStringLiteral("0123456789abcdef").repeated(4);

        QCOMPARE(parseGroupId(id), std::optional<QString>(id));
        QCOMPARE(parseGroupId(id.toUpper()), std::optional<QString>(id));
    }

    void refusesWhatIsNotAGroupId()
    {
        QVERIFY(!parseGroupId(QStringLiteral("0123456789abcdef").repeated(3)));
        QVERIFY(!parseGroupId(QStringLiteral("0123456789abcdeg").repeated(4)));
        QVERIFY(!parseGroupId(Alice));
    }

    void parsesAnAciCaseInsensitively()
    {
        QCOMPARE(parseAci(Alice.toUpper()), std::optional<QString>(Alice));
    }

    void refusesWhatIsNotAnAci_data()
    {
        QTest::addColumn<QString>("id");
        QTest::newRow("empty") << QString();
        QTest::newRow("phone number") << QStringLiteral("+358401234567");
        QTest::newRow("braced") << QLatin1Char('{') + Alice + QLatin1Char('}');
        QTest::newRow("truncated") << Alice.left(30);
    }

    void refusesWhatIsNotAnAci()
    {
        QFETCH(QString, id);

        QCOMPARE(parseAci(id), std::optional<QString>());
    }

    // A peer found by number alone is known by its phone number identity.
    void parsesAPeerByItsAccountOrItsPhoneNumberIdentity()
    {
        const QString pni = QStringLiteral("PNI:") + Bob;

        QCOMPARE(parsePeer(Alice.toUpper()), std::optional<QString>(Alice));
        QCOMPARE(parsePeer(QStringLiteral("pni:") + Bob.toUpper()), std::optional<QString>(pni));
        QVERIFY(!parsePeer(QStringLiteral("PNI:") + Bob.left(30)));
        QVERIFY(!parsePeer(QStringLiteral("ACI:") + Bob));
    }

    void neverHandsOutTheSelfHandle()
    {
        Handles handles;

        QVERIFY(handles.ensure(Alice) != Handles::Self);
    }
};

QTEST_GUILESS_MAIN(TestHandles)
#include "tst_handles.moc"
