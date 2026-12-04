#pragma once

#include <QList>

#include "discovery.h"

// The address book's people with phone numbers, an entry per number. Needs the
// privileged group; without it the list is empty.
QList<BookEntry> readAddressBook();
