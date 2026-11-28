#pragma once

#include <QObject>
#include <QString>

#include <functional>
#include <memory>

// A 1:1 text message from a Signal peer.
struct IncomingMessage
{
    QString sender; // the peer's ACI
    quint64 sentAt = 0; // Signal timestamp: milliseconds since the epoch
    QString text;
    uint expireTimer = 0; // seconds; 0 when the chat has no disappearing messages
};

// A 1:1 text message to a Signal peer.
struct OutgoingMessage
{
    QString recipient; // the peer's ACI
    quint64 sentAt = 0; // Signal timestamp: milliseconds since the epoch
    QString text;
};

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

    enum class SendFailure {
        Temporary, // worth retrying, for example no network
        Permanent,
    };

    using QObject::QObject;

    virtual void start() = 0;
    virtual void stop() = 0;
    virtual void send(const OutgoingMessage &message) = 0;

Q_SIGNALS:
    void connected();
    void failed(Backend::Failure failure);
    void messageReceived(const IncomingMessage &message);
    void sendFailed(const QString &recipient, quint64 sentAt, Backend::SendFailure failure);
    // The peer's phone got our message sent at sentAt.
    void delivered(const QString &peer, quint64 sentAt);
};

Q_DECLARE_METATYPE(IncomingMessage)
Q_DECLARE_METATYPE(Backend::Failure)
Q_DECLARE_METATYPE(Backend::SendFailure)

using BackendFactory = std::function<std::unique_ptr<Backend>(const QString &account)>;
