#include "addressbook.h"

#include <QContactDetailFilter>
#include <QContactFetchHint>
#include <QContactManager>
#include <QContactName>
#include <QContactPhoneNumber>

using namespace QtContacts;

QList<BookEntry> readAddressBook()
{
    QContactManager manager(QStringLiteral("org.nemomobile.contacts.sqlite"));
    QContactDetailFilter withNumber;
    withNumber.setDetailType(QContactPhoneNumber::Type);
    QContactFetchHint hint;
    hint.setDetailTypesHint({QContactName::Type, QContactPhoneNumber::Type});
    hint.setOptimizationHints(QContactFetchHint::NoRelationships
                              | QContactFetchHint::NoActionPreferences
                              | QContactFetchHint::NoBinaryBlobs);
    return bookEntries(manager.contacts(withNumber, {}, hint));
}
