#pragma once

#include <QHash>
#include <QString>

// Contact handles for Signal peers, keyed by their TargetID (the ACI). A
// handle never changes for a peer while the connection lives.
class Handles
{
public:
    static const uint Self = 1;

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
