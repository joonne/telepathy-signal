#include "peername.h"

namespace {

Tp::ContactInfoField field(const QString &name, const QStringList &values)
{
    Tp::ContactInfoField field;
    field.fieldName = name;
    field.fieldValue = values;
    return field;
}

} // namespace

QString alias(const PeerName &name)
{
    return name.family.isEmpty() ? name.given : name.given + QLatin1Char(' ') + name.family;
}

Tp::ContactInfoFieldList contactInfo(const PeerName &name)
{
    return {field(QStringLiteral("n"), {name.family, name.given, QString(), QString(), QString()}),
            field(QStringLiteral("fn"), {alias(name)})};
}
