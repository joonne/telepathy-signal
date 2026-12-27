#include "fakesignalbackend.h"

namespace {
SignalBackend *s_current = nullptr;
int s_freed = 0;
}

SignalBackend *fake::current()
{
    return s_current;
}

int fake::freed()
{
    return s_freed;
}

SignalBackend *signal_backend_new(const char *account, SignalBackendCallbacks callbacks,
                                  bool save_to_gallery)
{
    s_current = new SignalBackend{account, callbacks, save_to_gallery};
    return s_current;
}

void signal_backend_start(SignalBackend *backend)
{
    ++backend->starts;
}

void signal_backend_stop(SignalBackend *backend)
{
    ++backend->stops;
}

void signal_backend_send(SignalBackend *backend, const char *recipient, uint64_t sent_at,
                         const char *text, const char *, uint64_t, const char *)
{
    backend->sent.push_back({recipient, sent_at, text});
}

void signal_backend_send_to_group(SignalBackend *backend, const char *group, uint64_t sent_at,
                                  const char *text, const char *, uint64_t, const char *)
{
    backend->sentToGroups.push_back({group, sent_at, text});
}

void signal_backend_send_edit(SignalBackend *, const char *, uint64_t, uint64_t, const char *,
                              const char *, uint64_t, const char *)
{
}

void signal_backend_send_delete(SignalBackend *, const char *, uint64_t, uint64_t)
{
}

void signal_backend_send_reaction(SignalBackend *, const char *, uint64_t, const char *, bool,
                                  const char *, uint64_t)
{
}

void signal_backend_mark_read(SignalBackend *backend, const char *sender, uint64_t sent_at)
{
    backend->markedRead.emplace_back(sender, sent_at);
}

void signal_backend_acknowledge(SignalBackend *backend, const char *sender, uint64_t sent_at)
{
    backend->acknowledged.emplace_back(sender, sent_at);
}

void signal_backend_set_profile_name(SignalBackend *backend, const char *display_name)
{
    backend->profileNames.emplace_back(display_name);
}

void signal_backend_send_files(SignalBackend *backend, const char *chat, uint64_t, const char *,
                               const SignalFile *, size_t)
{
    backend->filesSentTo.emplace_back(chat);
}

void signal_backend_forget(SignalBackend *backend, const char *chat, uint64_t sent_at)
{
    backend->forgotten.emplace_back(chat, sent_at);
}

void signal_backend_discover(SignalBackend *backend, const char *const *numbers,
                             const char *const *found_before, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        backend->discovering.emplace_back(numbers[i]);
        backend->foundBefore.emplace_back(found_before[i]);
    }
}

void signal_backend_found(SignalBackend *backend, const char *const *numbers,
                          const char *const *accounts, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        backend->foundNumbers.emplace_back(numbers[i]);
        backend->foundAccounts.emplace_back(accounts[i]);
    }
}

void signal_backend_list_groups(SignalBackend *backend)
{
    ++backend->groupLists;
}

void signal_backend_accept_invitation(SignalBackend *backend, const char *group)
{
    backend->accepted.emplace_back(group);
}

void signal_backend_decline_invitation(SignalBackend *backend, const char *group)
{
    backend->declined.emplace_back(group);
}

void signal_backend_list_devices(SignalBackend *backend)
{
    ++backend->deviceLists;
}

void signal_backend_link_device(SignalBackend *backend, const char *url)
{
    backend->linking.emplace_back(url);
}

void signal_backend_unlink_device(SignalBackend *backend, uint32_t id)
{
    backend->unlinked.push_back(id);
}

void signal_backend_send_typing(SignalBackend *backend, const char *chat, bool started)
{
    backend->typed.emplace_back(chat, started);
}

void signal_backend_free(SignalBackend *backend)
{
    if (backend == s_current)
        s_current = nullptr;
    ++s_freed;
    delete backend;
}
