#include <QtTest>

#include "peername.h"

class TestPeerName : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void aliasIsTheFullName()
    {
        QCOMPARE(alias(PeerName{QStringLiteral("Ada"), QStringLiteral("Lovelace")}),
                 QStringLiteral("Ada Lovelace"));
    }

    void aliasWithoutAFamilyNameIsTheGivenName()
    {
        QCOMPARE(alias(PeerName{QStringLiteral("Ada"), QString()}), QStringLiteral("Ada"));
    }

    // contactsd reads n as family, given, middle, prefix, suffix.
    void infoIsTheStructuredAndTheFormattedName()
    {
        const Tp::ContactInfoFieldList info =
            contactInfo(PeerName{QStringLiteral("Ada"), QStringLiteral("Lovelace")});

        QCOMPARE(info.size(), 2);
        QCOMPARE(info[0].fieldName, QStringLiteral("n"));
        QCOMPARE(info[0].parameters, QStringList());
        QCOMPARE(info[0].fieldValue,
                 QStringList({QStringLiteral("Lovelace"), QStringLiteral("Ada"), QString(),
                              QString(), QString()}));
        QCOMPARE(info[1].fieldName, QStringLiteral("fn"));
        QCOMPARE(info[1].fieldValue, QStringList{QStringLiteral("Ada Lovelace")});
    }
};

QTEST_GUILESS_MAIN(TestPeerName)
#include "tst_peername.moc"
