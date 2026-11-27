#pragma once

#include <QObject>
#include <QString>

#include <functional>
#include <memory>

// The Signal side of one connection: Presage behind a C interface on the
// device, a fake in tests.
class Backend : public QObject
{
    Q_OBJECT

public:
    enum class Failure {
        // No registered Signal store for the account, or Signal no longer
        // accepts it (for example after the number moved to another phone).
        NotRegistered,
        Unreachable,
    };

    using QObject::QObject;

    virtual void start() = 0;
    virtual void stop() = 0;

Q_SIGNALS:
    void connected();
    void failed(Backend::Failure failure);
};

Q_DECLARE_METATYPE(Backend::Failure)

using BackendFactory = std::function<std::unique_ptr<Backend>(const QString &account)>;
