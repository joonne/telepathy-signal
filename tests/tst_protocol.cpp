#include <QtTest>

#include <TelepathyQt/BaseConnection>
#include <TelepathyQt/BaseProtocol>
#include <TelepathyQt/ProtocolParameterList>
#include <TelepathyQt/RequestableChannelClassSpec>
#include <TelepathyQt/Types>

#include "protocol.h"
#include "textchannel.h"

namespace {

Tp::SharedPtr<SignalProtocol> makeProtocol()
{
    return Tp::SharedPtr<SignalProtocol>(new SignalProtocol(
        QDBusConnection::sessionBus(), QStringLiteral("signal"),
        [](const QString &, bool) { return std::unique_ptr<Backend>(); },
        [] { return QList<BookEntry>(); }));
}

using KeyFile = QHash<QString, QHash<QString, QString>>;

// The manager file is a GKeyFile, which QSettings misreads (';' starts a
// comment there): group -> key -> raw value.
KeyFile readKeyFile(const QString &path)
{
    QFile file(path);
    file.open(QIODevice::ReadOnly | QIODevice::Text);
    KeyFile groups;
    QString group;
    for (const QString &line : QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'))) {
        if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']')))
            group = line.mid(1, line.size() - 2);
        else if (line.contains(QLatin1Char('=')) && !line.startsWith(QLatin1Char('#')))
            groups[group].insert(line.section(QLatin1Char('='), 0, 0).trimmed(),
                                 line.section(QLatin1Char('='), 1).trimmed());
    }
    return groups;
}

QStringList keyFileList(const QString &value)
{
    return value.split(QLatin1Char(';'), QString::SkipEmptyParts);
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
        const Tp::ProtocolParameterList parameters = makeProtocol()->parameters();

        QCOMPARE(parameters.size(), 2);
        QCOMPARE(parameters.first().name(), QStringLiteral("account"));
        QCOMPARE(parameters.first().dbusSignature().signature(), QStringLiteral("s"));
        QVERIFY(parameters.first().isRequired());
        QVERIFY(!parameters.last().isRequired());
    }

    // Received media are saved to the gallery unless the account says not.
    void savesMediaToTheGalleryUnlessTold()
    {
        const Tp::ProtocolParameterList parameters = makeProtocol()->parameters();
        QCOMPARE(parameters.last().name(), QStringLiteral("save-to-gallery"));
        QCOMPARE(parameters.last().dbusSignature().signature(), QStringLiteral("b"));
        QCOMPARE(parameters.last().defaultValue(), QVariant(true));

        QVERIFY(saveToGallery({{QStringLiteral("account"), QStringLiteral("+358401234567")}}));
        QVERIFY(!saveToGallery({{QStringLiteral("account"), QStringLiteral("+358401234567")},
                                {QStringLiteral("save-to-gallery"), false}}));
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
        const QHash<QString, QString> protocol =
            readKeyFile(QStringLiteral(MANAGER_FILE)).value(QStringLiteral("Protocol signal"));
        QStringList declared;
        for (const Tp::ProtocolParameter &parameter : makeProtocol()->parameters()) {
            declared << QStringLiteral("param-%1=%2%3")
                            .arg(parameter.name(), parameter.dbusSignature().signature(),
                                 parameter.isRequired() ? QStringLiteral(" required") : QString());
        }

        QStringList listed;
        for (auto entry = protocol.constBegin(); entry != protocol.constEnd(); ++entry) {
            if (entry.key().startsWith(QLatin1String("param-")))
                listed << entry.key() + QLatin1Char('=') + entry.value();
        }

        listed.sort();
        declared.sort();
        QCOMPARE(listed, declared);
    }

    void protocolAndManagerFileOfferOneToOneAndRoomTextChannels()
    {
        const Tp::RequestableChannelClassSpecList classes =
            makeProtocol()->requestableChannelClasses();
        QCOMPARE(classes.size(), 2);
        QCOMPARE(classes.first().bareClass(), TextChannel::requestableClass());
        QCOMPARE(classes.last().bareClass(), TextChannel::roomRequestableClass());

        const KeyFile manager = readKeyFile(QStringLiteral(MANAGER_FILE));
        QCOMPARE(keyFileList(manager.value(QStringLiteral("Protocol signal"))
                                 .value(QStringLiteral("RequestableChannelClasses"))),
                 QStringList({QStringLiteral("text-1on1"), QStringLiteral("text-room")}));
        const QHash<QString, QString> textChat = manager.value(QStringLiteral("text-1on1"));
        QCOMPARE(textChat.value(TP_QT_IFACE_CHANNEL + QLatin1String(".ChannelType s")),
                 TP_QT_IFACE_CHANNEL_TYPE_TEXT);
        QCOMPARE(textChat.value(TP_QT_IFACE_CHANNEL + QLatin1String(".TargetHandleType u")),
                 QStringLiteral("1"));
        QCOMPARE(keyFileList(textChat.value(QStringLiteral("allowed"))),
                 classes.first().allowedProperties());
        const QHash<QString, QString> room = manager.value(QStringLiteral("text-room"));
        QCOMPARE(room.value(TP_QT_IFACE_CHANNEL + QLatin1String(".ChannelType s")),
                 TP_QT_IFACE_CHANNEL_TYPE_TEXT);
        QCOMPARE(room.value(TP_QT_IFACE_CHANNEL + QLatin1String(".TargetHandleType u")),
                 QStringLiteral("2"));
        QCOMPARE(keyFileList(room.value(QStringLiteral("allowed"))),
                 classes.last().allowedProperties());
    }
};

QTEST_GUILESS_MAIN(TestProtocol)
#include "tst_protocol.moc"
