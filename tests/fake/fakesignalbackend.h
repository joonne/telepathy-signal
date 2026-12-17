#pragma once

#include <signal_backend.h>

#include <string>
#include <utility>
#include <vector>

struct FakeSent
{
    std::string recipient;
    uint64_t sentAt;
    std::string text;
};

// Stands in for the Rust implementation of signal_backend.h.
struct SignalBackend
{
    std::string account;
    SignalBackendCallbacks callbacks;
    bool saveToGallery = true;
    int starts = 0;
    int stops = 0;
    std::vector<FakeSent> sent;
    std::vector<FakeSent> sentToGroups;
    std::vector<std::pair<std::string, uint64_t>> acknowledged;
    std::vector<std::pair<std::string, uint64_t>> markedRead;
    std::vector<std::string> profileNames;
    int groupLists = 0;
    std::vector<std::string> accepted;
    std::vector<std::string> declined;
    std::vector<std::pair<std::string, uint64_t>> forgotten;
    std::vector<std::string> filesSentTo;
    std::vector<std::string> discovering;
    std::vector<std::string> foundBefore;
    std::vector<std::string> foundNumbers;
    std::vector<std::string> foundAccounts;
    int deviceLists = 0;
    std::vector<std::string> linking;
    std::vector<uint32_t> unlinked;
    std::vector<std::pair<std::string, bool>> typed;
};

namespace fake {
// The most recently created back end, or null once it is freed.
SignalBackend *current();
int freed();
}
