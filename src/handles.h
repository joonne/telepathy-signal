#pragma once

#include <QHash>
#include <QRegularExpression>
#include <QString>

#include <optional>

// A Signal peer's ACI in its canonical form: a lowercase UUID.
inline std::optional<QString> parseAci(const QString &id)
{
    static const QRegularExpression uuid(
        QStringLiteral("^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$"));
    const QString aci = id.toLower();
    if (!uuid.match(aci).hasMatch())
        return std::nullopt;
    return aci;
}

// A Signal peer: its ACI, or, for a peer found by number alone, its phone
// number identity, `PNI:` and a lowercase UUID.
inline std::optional<QString> parsePeer(const QString &id)
{
    static const QString pni = QStringLiteral("PNI:");
    if (!id.startsWith(pni, Qt::CaseInsensitive))
        return parseAci(id);
    const std::optional<QString> uuid = parseAci(id.mid(pni.size()));
    if (!uuid)
        return std::nullopt;
    return pni + *uuid;
}

// A Signal group's public identifier: 32 bytes in lowercase hex. Never the
// group's master key, which the back end keeps.
inline std::optional<QString> parseGroupId(const QString &id)
{
    static const QRegularExpression hex(QStringLiteral("^[0-9a-f]{64}$"));
    const QString group = id.toLower();
    if (!hex.match(group).hasMatch())
        return std::nullopt;
    return group;
}

// A chat: a peer, or a group by its public identifier.
inline std::optional<QString> parseChat(const QString &id)
{
    if (const std::optional<QString> peer = parsePeer(id))
        return peer;
    return parseGroupId(id);
}

// Contact handles for Signal peers, keyed by their TargetID (the ACI). A
// handle never changes for a peer while the connection lives.
class Handles
{
public:
    static constexpr uint Self = 1;

    uint ensure(const QString &id)
    {
        const auto existing = m_handles.constFind(id);
        if (existing != m_handles.constEnd())
            return existing.value();
        const uint handle = Self + 1 + uint(m_ids.size());
        m_handles.insert(id, handle);
        m_ids.insert(handle, id);
        return handle;
    }

    QString id(uint handle) const { return m_ids.value(handle); }

private:
    QHash<QString, uint> m_handles;
    QHash<uint, QString> m_ids;
};
