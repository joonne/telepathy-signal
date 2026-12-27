#pragma once

#include "backend.h"
#include "signal_backend.h"

// The Presage back end, reached through its C interface.
class PresageBackend : public Backend
{
    Q_OBJECT

public:
    explicit PresageBackend(const QString &account, bool saveToGallery = true);
    ~PresageBackend() override;

    void start() override;
    void stop() override;
    void send(const OutgoingMessage &message) override;
    void acknowledge(const QString &sender, quint64 sentAt) override;
    void markRead(const QString &sender, quint64 sentAt) override;
    void setProfileName(const QString &displayName) override;
    void listGroups() override;
    void discover(const QStringList &numbers, const QMap<QString, QString> &foundBefore) override;
    void found(const QMap<QString, QString> &found) override;
    void forget(const QString &chat, quint64 sentAt) override;
    void sendFiles(const QString &chat, quint64 sentAt, const QList<SharedFile> &files,
                   const QString &caption) override;
    void acceptInvitation(const QString &group) override;
    void declineInvitation(const QString &group) override;
    void listDevices() override;
    void linkDevice(const QString &url) override;
    void unlinkDevice(uint id) override;
    void sendTyping(const QString &chat, bool started) override;
    void sendReaction(const QString &chat, quint64 sentAt, const ReactionToSend &reaction) override;
    void sendDelete(const QString &chat, quint64 sentAt, quint64 targetSentAt) override;
    void sendEdit(const QString &chat, quint64 sentAt, quint64 targetSentAt, const QString &text,
                  const std::optional<QuoteToSend> &quote) override;

private:
    SignalBackend *m_backend;
};
