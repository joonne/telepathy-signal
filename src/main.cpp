#include <QCoreApplication>
#include <TelepathyQt/BaseConnectionManager>
#include <TelepathyQt/Debug>
#include <TelepathyQt/Types>

#include "addressbook.h"
#include "protocol.h"
#include "presagebackend.h"

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    Tp::registerTypes();
    // tp-qt debug output includes connection parameters: the phone number.
    Tp::enableDebug(false);

    const QString name = QStringLiteral("signal");
    Tp::BaseProtocolPtr protocol(
        new SignalProtocol(
            QDBusConnection::sessionBus(), name,
            [](const QString &account, bool saveToGallery) {
                return std::unique_ptr<Backend>(new PresageBackend(account, saveToGallery));
            },
            &readAddressBook));
    Tp::BaseConnectionManagerPtr manager = Tp::BaseConnectionManager::create(name);
    if (!manager->addProtocol(protocol))
        return 1;
    if (!manager->registerObject())
        return 2;
    return app.exec();
}
