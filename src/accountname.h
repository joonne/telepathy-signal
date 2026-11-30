#pragma once

#include <QDBusConnection>
#include <QHash>
#include <QObject>
#include <QString>
#include <QVariantMap>

#include <optional>

// Mission Control's object path of the Signal account registered with this
// number, among accounts given by path with their parameters. None when no
// account or more than one has the number.
std::optional<QString> ownAccount(const QHash<QString, QVariantMap> &accounts,
                                  const QString &number);

class QDBusPendingCallWatcher;

// The display name of our account in Mission Control, which is our Signal
// profile name. Tells it once found, and again on every rename.
class AccountName : public QObject
{
    Q_OBJECT

public:
    AccountName(const QDBusConnection &bus, const QString &number, QObject *parent = nullptr);

Q_SIGNALS:
    void changed(const QString &displayName);
    // Our account in Mission Control, by its object path.
    void found(const QString &path);

private Q_SLOTS:
    void onAccountPropertyChanged(const QVariantMap &properties);

private:
    void onValidAccounts(QDBusPendingCallWatcher *call);
    void onAccount(const QString &path, QDBusPendingCallWatcher *call);
    void choose();

    QDBusConnection m_bus;
    const QString m_number;
    int m_pending = 0;
    QHash<QString, QVariantMap> m_parameters;
    QHash<QString, QString> m_displayNames;
};
