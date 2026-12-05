#include "discovery.h"

#include "peername.h"
#include "privatefile.h"

#include <QContactName>
#include <QContactPhoneNumber>
#include <QJsonDocument>
#include <QJsonObject>

Tp::ContactInfoFieldList contactInfo(const BookEntry &entry)
{
    Tp::ContactInfoField tel;
    tel.fieldName = QStringLiteral("tel");
    tel.fieldValue = QStringList{entry.number};
    return contactInfo(PeerName{entry.given, entry.family}) << tel;
}

bool discoveryDue(const QDateTime &checkedAt, const QDateTime &now)
{
    if (!checkedAt.isValid())
        return true;
    const qint64 since = checkedAt.secsTo(now);
    return since < 0 || since >= 24 * 3600;
}

QByteArray serializeDiscovered(const Discovered &discovered)
{
    QJsonObject found;
    for (auto entry = discovered.found.constBegin(); entry != discovered.found.constEnd(); ++entry)
        found.insert(entry.key(), entry.value());
    return QJsonDocument(QJsonObject{
                             {QStringLiteral("checkedAt"),
                              discovered.checkedAt.toUTC().toString(Qt::ISODate)},
                             {QStringLiteral("found"), found},
                         })
        .toJson(QJsonDocument::Compact);
}

Discovered parseDiscovered(const QByteArray &data)
{
    const QJsonObject object = QJsonDocument::fromJson(data).object();
    Discovered discovered;
    discovered.checkedAt =
        QDateTime::fromString(object.value(QStringLiteral("checkedAt")).toString(), Qt::ISODate);
    const QJsonObject found = object.value(QStringLiteral("found")).toObject();
    for (auto entry = found.constBegin(); entry != found.constEnd(); ++entry) {
        if (entry.value().isString())
            discovered.found.insert(entry.key(), entry.value().toString());
    }
    return discovered;
}

QList<QPair<QString, BookEntry>> foundPeers(const QList<BookEntry> &book,
                                            const QMap<QString, QString> &found)
{
    QList<QPair<QString, BookEntry>> peers;
    for (const BookEntry &entry : book) {
        const auto peer = found.constFind(entry.number);
        if (peer != found.constEnd())
            peers.append(qMakePair(*peer, entry));
    }
    return peers;
}

QList<BookEntry> bookEntries(const QList<QtContacts::QContact> &contacts)
{
    QList<BookEntry> entries;
    for (const QtContacts::QContact &contact : contacts) {
        const auto name = contact.detail<QtContacts::QContactName>();
        for (const auto &phone : contact.details<QtContacts::QContactPhoneNumber>())
            entries.append(BookEntry{name.firstName(), name.lastName(), phone.number()});
    }
    return entries;
}

QString discoveredPath(const QString &dataHome, const QString &account)
{
    return dataHome + QStringLiteral("/telepathy-signal/") + account
        + QStringLiteral("/discovered.json");
}

Discovery::Discovery(ReadBook readBook, Lookup lookup, Found found, const QString &path, Clock now)
    : m_readBook(std::move(readBook))
    , m_lookup(std::move(lookup))
    , m_found(std::move(found))
    , m_path(path)
    , m_now(std::move(now))
{
}

void Discovery::connected()
{
    const Discovered cached = parseDiscovered(readFile(m_path));
    const QList<BookEntry> book = m_readBook();
    const QList<QPair<QString, BookEntry>> peers = foundPeers(book, cached.found);
    if (!peers.isEmpty())
        m_found(peers);
    if (!discoveryDue(cached.checkedAt, m_now()))
        return;
    QStringList numbers;
    for (const BookEntry &entry : book)
        numbers.append(entry.number);
    m_lookup(numbers, cached.found);
}

QMap<QString, QString> Discovery::foundBefore() const
{
    return parseDiscovered(readFile(m_path)).found;
}

void Discovery::discovered(const QMap<QString, QString> &found)
{
    writePrivately(m_path, serializeDiscovered(Discovered{m_now(), found}));
    const QList<QPair<QString, BookEntry>> peers = foundPeers(m_readBook(), found);
    if (!peers.isEmpty())
        m_found(peers);
}
