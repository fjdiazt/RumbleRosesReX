#pragma once
#include "qualified.h"
#include <windows.h>
#include <feed_ipc.h>
#include <optional>
#include <atomic>
#include <vector>

namespace rrxx::graphics {
static_assert(FEED_IPC_VERSION == 0x5252000Cu);
bool copyHostFile(const std::filesystem::path& relative, bool systemDxgi);
std::filesystem::path reserveHost(const std::filesystem::path& base);
inline bool validPeer(uint32_t version, LUID game, LUID host) {
    return version == FEED_IPC_VERSION && game.LowPart == host.LowPart && game.HighPart == host.HighPart;
}
inline bool completed(uint64_t n, uint64_t returned, bool alive) {
    return alive && n && returned != UINT64_MAX && returned == n;
}
class SessionCopies {
    std::vector<std::filesystem::path> binaries;
public:
    void copy(const std::filesystem::path& source, const std::filesystem::path& dest);
    void clear() noexcept;
    ~SessionCopies() { clear(); }
};
class Host {
    SessionCopies copies;
    HANDLE pipe = INVALID_HANDLE_VALUE, process{}, job{}, event{};
    HANDLE cancelledEvent = CreateEventW(nullptr,TRUE,FALSE,nullptr);
    HANDLE modelLock = INVALID_HANDLE_VALUE;
    ULONGLONG deadline{};
    bool transfer(void*, DWORD, bool);
public:
    std::filesystem::path session, directory;
    DWORD pid() const { return process ? GetProcessId(process) : 0; }
    uint64_t started() const {
        FILETIME start{},exit{},kernel{},user{};
        if (!process || !GetProcessTimes(process,&start,&exit,&kernel,&user)) return 0;
        return (uint64_t(start.dwHighDateTime)<<32)|start.dwLowDateTime;
    }
    void cancel() { SetEvent(cancelledEvent); }
    bool cancelled() const { return WaitForSingleObject(cancelledEvent,0)!=WAIT_TIMEOUT; }
    Host() = default;
    Host(const Host&) = delete;
    Host& operator=(const Host&) = delete;
    ~Host() { stop(); if (cancelledEvent) CloseHandle(cancelledEvent); }
    bool alive() const { return process && WaitForSingleObject(process,0) == WAIT_TIMEOUT; }
    bool start(Choice, LUID, DWORD, const std::string& signedDigest = {});
    std::optional<FeedBuildAck> build(const FeedBuild&);
    bool submit(const FeedFrameMsg&);
    void stop() noexcept;
};
}
