#include <QContactName>
#include <QContactPhoneNumber>
#include <QtTest>

#include "discovery.h"

#include <QTemporaryDir>

// Ofcom's range for drama: numbers that belong to no one.
const QString Number = QStringLiteral("07700 900123");
const QString OtherNumber = QStringLiteral("07700 900124");
const QString Peer = QStringLiteral("0b2f7a4e-5d1c-4c3e-9a8b-7f6e5d4c3b2a");
const QDateTime Checked = QDateTime(QDate(2026, 12, 4), QTime(9, 0), Qt::UTC);

using Peers = QList<QPair<QString, BookEntry>>;

const BookEntry Ada{QStringLiteral("Ada"), QStringLiteral("Lovelace"), Number};
const BookEntry Charles{QStringLiteral("Charles"), QStringLiteral("Babbage"), OtherNumber};

// A Discovery over a fake address book, recording lookups and found peers.
struct Harness
{
    explicit Harness(const QString &path)
        : discovery([this] { return book; },
                    [this](const QStringList &numbers, const QMap<QString, QString> &foundBefore) {
                        lookups.append(numbers);
                        before.append(foundBefore);
                    },
                    [this](const Peers &peers) { found.append(peers); }, path,
                    [this] { return now; })
    {
    }

    QList<BookEntry> book{Ada, Charles};
    QDateTime now = Checked;
    QList<QStringList> lookups;
    QList<QMap<QString, QString>> before;
    Peers found;
    Discovery discovery;
};

class TestDiscovery : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;

    QString cachePath() const { return m_dir.path() + QStringLiteral("/discovered.json"); }

private Q_SLOTS:
    // contactsd joins a contact to the address book's person when the name
    // and the number match: n is family, given, middle, prefix, suffix.
    void infoIsTheAddressBookNameAndNumber()
    {
        const Tp::ContactInfoFieldList info =
            contactInfo(BookEntry{QStringLiteral("Ada"), QStringLiteral("Lovelace"), Number});

        QCOMPARE(info.size(), 3);
        QCOMPARE(info[0].fieldName, QStringLiteral("n"));
        QCOMPARE(info[0].fieldValue,
                 QStringList({QStringLiteral("Lovelace"), QStringLiteral("Ada"), QString(),
                              QString(), QString()}));
        QCOMPARE(info[1].fieldName, QStringLiteral("fn"));
        QCOMPARE(info[1].fieldValue, QStringList{QStringLiteral("Ada Lovelace")});
        QCOMPARE(info[2].fieldName, QStringLiteral("tel"));
        QCOMPARE(info[2].fieldValue, QStringList{Number});
    }

    // Each lookup counts against the account's quota at Signal.
    void discoveryIsDueOncePerDay()
    {
        QVERIFY(discoveryDue(QDateTime(), Checked));
        QVERIFY(!discoveryDue(Checked, Checked.addSecs(23 * 3600)));
        QVERIFY(discoveryDue(Checked, Checked.addDays(1)));
        // A clock set back does not stop discovery for good.
        QVERIFY(discoveryDue(Checked, Checked.addDays(-1)));
    }

    void theCacheKeepsWhenAndWhatWasFound()
    {
        const Discovered discovered{Checked, {{Number, Peer}}};

        const Discovered read = parseDiscovered(serializeDiscovered(discovered));

        QCOMPARE(read.checkedAt, Checked);
        QCOMPARE(read.found, discovered.found);
    }

    void anUnreadableCacheWasNeverChecked()
    {
        const Discovered read = parseDiscovered("not json");

        QVERIFY(!read.checkedAt.isValid());
        QVERIFY(read.found.isEmpty());
    }

    void foundPeersAreMatchedToTheirAddressBookEntries()
    {
        const BookEntry ada{QStringLiteral("Ada"), QStringLiteral("Lovelace"), Number};
        const BookEntry charles{QStringLiteral("Charles"), QStringLiteral("Babbage"), OtherNumber};

        const QList<QPair<QString, BookEntry>> peers =
            foundPeers({ada, charles}, {{Number, Peer}});

        QCOMPARE(peers.size(), 1);
        QCOMPARE(peers[0].first, Peer);
        QCOMPARE(peers[0].second.family, QStringLiteral("Lovelace"));
    }

    void eachNumberOfAPersonIsAnEntry()
    {
        QtContacts::QContact ada;
        QtContacts::QContactName name;
        name.setFirstName(QStringLiteral("Ada"));
        name.setLastName(QStringLiteral("Lovelace"));
        ada.saveDetail(&name);
        for (const QString &number : {Number, OtherNumber}) {
            QtContacts::QContactPhoneNumber phone;
            phone.setNumber(number);
            ada.saveDetail(&phone);
        }
        QtContacts::QContact withoutNumber;
        withoutNumber.saveDetail(&name);

        const QList<BookEntry> entries = bookEntries({ada, withoutNumber});

        QCOMPARE(entries.size(), 2);
        QCOMPARE(entries[0].given, QStringLiteral("Ada"));
        QCOMPARE(entries[0].family, QStringLiteral("Lovelace"));
        QCOMPARE(entries[0].number, Number);
        QCOMPARE(entries[1].number, OtherNumber);
    }

    void init() { QFile::remove(cachePath()); }

    void theFirstConnectionLooksUpEveryNumber()
    {
        Harness harness(cachePath());

        harness.discovery.connected();

        QCOMPARE(harness.lookups, QList<QStringList>{QStringList({Number, OtherNumber})});
        QVERIFY(harness.found.isEmpty());
    }

    void foundPeersAreReportedWithTheirEntries()
    {
        Harness harness(cachePath());
        harness.discovery.connected();

        harness.discovery.discovered({{Number, Peer}});

        QCOMPARE(harness.found.size(), 1);
        QCOMPARE(harness.found[0].first, Peer);
        QCOMPARE(harness.found[0].second.number, Number);
    }

    // Reconnecting within the day lists the peers found before, unasked.
    void aReconnectionWithinTheDayReportsWhatWasFound()
    {
        {
            Harness first(cachePath());
            first.discovery.connected();
            first.discovery.discovered({{Number, Peer}});
        }
        Harness again(cachePath());
        again.now = Checked.addSecs(3600);

        again.discovery.connected();

        QVERIFY(again.lookups.isEmpty());
        QCOMPARE(again.found.size(), 1);
        QCOMPARE(again.found[0].first, Peer);
    }

    // A number found by its phone number identity may come back as an
    // account: the back end links the two when it knows what was found before.
    void aLookupCarriesWhatWasFoundBefore()
    {
        const QString pni = QStringLiteral("PNI:1a2b3c4d-5e6f-4a7b-8c9d-0e1f2a3b4c5d");
        {
            Harness first(cachePath());
            first.discovery.connected();
            first.discovery.discovered({{Number, pni}});
        }
        Harness again(cachePath());
        again.now = Checked.addDays(1);

        again.discovery.connected();

        QCOMPARE(again.before, (QList<QMap<QString, QString>>{{{Number, pni}}}));
    }

    // Given to the back end before connecting, to look up again for someone
    // who writes first.
    void whatWasFoundBeforeIsAtHand()
    {
        {
            Harness first(cachePath());
            first.discovery.connected();
            first.discovery.discovered({{Number, Peer}});
        }
        Harness again(cachePath());

        QCOMPARE(again.discovery.foundBefore(), (QMap<QString, QString>{{Number, Peer}}));
    }

    void aReconnectionADayLaterLooksUpAgain()
    {
        {
            Harness first(cachePath());
            first.discovery.connected();
            first.discovery.discovered({{Number, Peer}});
        }
        Harness again(cachePath());
        again.now = Checked.addDays(1);

        again.discovery.connected();

        QCOMPARE(again.lookups.size(), 1);
        QCOMPARE(again.found.size(), 1);
    }
};

QTEST_GUILESS_MAIN(TestDiscovery)
#include "tst_discovery.moc"
