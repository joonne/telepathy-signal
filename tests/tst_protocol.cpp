#include <QtTest>

#include <TelepathyQt/BaseConnection>
#include <TelepathyQt/BaseProtocol>
#include <TelepathyQt/ProtocolParameterList>
#include <TelepathyQt/Types>

#include "protocol.h"

namespace {

Tp::SharedPtr<SignalProtocol> makeProtocol()
{
    return Tp::SharedPtr<SignalProtocol>(new SignalProtocol(
        QDBusConnection::sessionBus(), QStringLiteral("signal"), [](const QString &) {
            return std::unique_ptr<Backend>();
        }));
}

} // namespace

class TestProtocol : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        Tp::registerTypes();
    }

    void requiresOnlyTheAccountPhoneNumber()
    {
        const auto protocol = makeProtocol();

        const Tp::ProtocolParameterList parameters = protocol->parameters();

        QCOMPARE(parameters.size(), 1);
        QCOMPARE(parameters.first().name(), QStringLiteral("account"));
        QCOMPARE(parameters.first().dbusSignature().signature(), QStringLiteral("s"));
        QVERIFY(parameters.first().isRequired());
    }

    void refusesAccountsThatAreNotE164_data()
    {
        QTest::addColumn<QVariantMap>("parameters");
        QTest::newRow("missing") << QVariantMap();
        QTest::newRow("no country code")
            << QVariantMap{{QStringLiteral("account"), QStringLiteral("0401234567")}};
        QTest::newRow("formatted")
            << QVariantMap{{QStringLiteral("account"), QStringLiteral("+358 40 123 4567")}};
        QTest::newRow("too short")
            << QVariantMap{{QStringLiteral("account"), QStringLiteral("+358401")}};
    }

    void refusesAccountsThatAreNotE164()
    {
        QFETCH(QVariantMap, parameters);
        const auto protocol = makeProtocol();
        Tp::DBusError error;

        const Tp::BaseConnectionPtr connection = protocol->createConnection(parameters, &error);

        QVERIFY(connection.isNull());
        QCOMPARE(error.name(), TP_QT_ERROR_INVALID_ARGUMENT);
    }

    // Mission Control reads the .manager file, not the running process.
    void managerFileDeclaresTheProtocolParameters()
    {
        QSettings manager(QStringLiteral(MANAGER_FILE), QSettings::IniFormat);
        manager.beginGroup(QStringLiteral("Protocol signal"));
        QStringList declared;
        for (const Tp::ProtocolParameter &parameter : makeProtocol()->parameters()) {
            declared << QStringLiteral("param-%1=%2%3")
                            .arg(parameter.name(), parameter.dbusSignature().signature(),
                                 parameter.isRequired() ? QStringLiteral(" required") : QString());
        }

        QStringList listed;
        for (const QString &key : manager.childKeys()) {
            if (key.startsWith(QLatin1String("param-")))
                listed << key + QLatin1Char('=') + manager.value(key).toString();
        }

        QCOMPARE(listed, declared);
    }
};

QTEST_GUILESS_MAIN(TestProtocol)
#include "tst_protocol.moc"
