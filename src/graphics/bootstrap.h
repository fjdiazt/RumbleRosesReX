#pragma once
#include "policy.h"
namespace rrxx::graphics {
struct PresentInfoV1 {
    uint64_t frame;
    uint32_t width, height, fitWidth, fitHeight, fsr;
};
inline bool eligible(PresentInfoV1 p, uint32_t w, uint32_t h, uint64_t last) {
    return p.frame > last && !p.fsr && w && h && p.width == w && p.height == h &&
           p.fitWidth == w && p.fitHeight == h;
}
bool startClient(const std::filesystem::path& root, Request request, bool native) noexcept;
void updateRequest(Request request);
#ifdef RRXX_DIRECT_D3D12
void shutdownDirect() noexcept;
struct DirectRow {
    uint64_t tick,serial,epoch,helper,started,provider,motion;
    uint64_t delivered,invalid,timeouts,resets,fallbacks;
};
DirectRow& directRow() noexcept;
extern "C" void RRXXRecordPresent(unsigned, unsigned, unsigned, unsigned, bool);
extern "C" __declspec(dllexport) bool RRXXGetPresentInfo(PresentInfoV1*);
extern "C" __declspec(dllexport) void RRXXRecordOutput(uint64_t frame, bool nr);
#endif
void beforeOverlay(uint32_t width, uint32_t height, bool (*submitScene)());
extern "C" __declspec(dllexport) bool RRXXGetGraphicsRequest(uint32_t, Request*);
}
