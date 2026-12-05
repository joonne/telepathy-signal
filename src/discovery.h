#pragma once

#include <QContact>
#include <QDateTime>
#include <QList>
#include <QMap>
#include <QPair>
#include <QString>
#include <TelepathyQt/Types>

#include <functional>

// A person in the address book, by one of their numbers.
struct BookEntry
{
    QString given;
    QString family;
    QString number; // as the address book writes it
};

// The vCard fields of a peer found on Signal by this entry's number. With the
// name and the number, contactsd joins the peer to the address book's person.
Tp::ContactInfoFieldList contactInfo(const BookEntry &entry);

// What discovery last found: address book numbers, as written there, and the
// ACIs of their Signal accounts.
struct Discovered
{
    QDateTime checkedAt; // invalid when never checked
    QMap<QString, QString> found;
};

// Whether to ask Signal again: each lookup counts against the account's quota.
bool discoveryDue(const QDateTime &checkedAt, const QDateTime &now);

QByteArray serializeDiscovered(const Discovered &discovered);
// An unreadable cache reads as never checked.
Discovered parseDiscovered(const QByteArray &data);

// The found peers' ACIs, each with the address book entry whose number found
// them.
QList<QPair<QString, BookEntry>> foundPeers(const QList<BookEntry> &book,
                                            const QMap<QString, QString> &found);

// The address book's people, an entry for each of their numbers.
QList<BookEntry> bookEntries(const QList<QtContacts::QContact> &contacts);

// Where an account keeps what discovery found.
QString discoveredPath(const QString &dataHome, const QString &account);

// Finds the address book's people on Signal: at most once a day, and lists
// those found before on every connection in between.
class Discovery
{
public:
    using ReadBook = std::function<QList<BookEntry>()>;
    // Asks Signal which numbers it knows, telling what the last lookup found
    // for them; the answer comes to discovered().
    using Lookup =
        std::function<void(const QStringList &numbers, const QMap<QString, QString> &foundBefore)>;
    // The found peers' ACIs, each with its address book entry.
    using Found = std::function<void(const QList<QPair<QString, BookEntry>> &peers)>;
    using Clock = std::function<QDateTime()>;

    Discovery(ReadBook readBook, Lookup lookup, Found found, const QString &path,
              Clock now = &QDateTime::currentDateTimeUtc);

    void connected();
    // What the last lookup found, by number.
    QMap<QString, QString> foundBefore() const;
    // Signal's answer: address book numbers, as written there, and ACIs.
    void discovered(const QMap<QString, QString> &found);

private:
    ReadBook m_readBook;
    Lookup m_lookup;
    Found m_found;
    const QString m_path;
    Clock m_now;
};
