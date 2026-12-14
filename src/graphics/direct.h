#pragma once
#include "bootstrap.h"
#include "guides.h"
#include <d3d12.h>
#include <wrl/client.h>
#include <chrono>
#include <cstring>
#include <functional>

namespace rrxx::graphics {
using Clock = std::chrono::steady_clock;
struct DirectFrame {
    ID3D12Device* device;
    ID3D12CommandQueue* queue;
    ID3D12Resource* color;
    uint32_t width, height;
    uint64_t present{}, serial{}, epoch{};
    Clock::time_point start{};
    DepthCandidate depth{};
};
uint64_t sceneSerial() noexcept;
uint64_t directEpoch() noexcept;
bool directRequested() noexcept;
void abandonScene() noexcept;
void captureDepth(const DirectFrame&);

inline bool shouldSplit(PresentInfoV1 p, uint32_t w, uint32_t h, uint64_t last, bool enabled) {
    return enabled && w == 2560 && h == 1440 && eligible(p,w,h,last);
}
inline bool sameImage(const unsigned char* a, const unsigned char* b, unsigned w, unsigned h, unsigned pitch) {
    for (size_t i=0; i<h; ++i)
        if (std::memcmp(a+i*pitch,b+i*pitch,size_t(w)*4)) return false;
    return true;
}
template<class Split, class Restore>
bool splitScene(Split split, Restore restore) {
    const bool submitted = split();
    restore();
    return submitted;
}

void configureDirect(std::filesystem::path session);
void reconcileDirect(const Request& request, bool sceneEligible) noexcept;
bool beginDirect(DirectFrame& frame, bool aligned) noexcept;
void processDirect(const DirectFrame& frame) noexcept;
void skipDirect() noexcept;
void retireDirect() noexcept;

class DirectCopies {
    template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    Ptr<ID3D12CommandAllocator> allocator;
    Ptr<ID3D12GraphicsCommandList> list;
    Ptr<ID3D12Fence> fence;
    Ptr<ID3D12Resource> readback;
    Ptr<ID3D12CommandQueue> queue;
    Guides guides;
    Motion motion;
    UINT64 value{}, bytes{};
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    bool open(const DirectFrame&);
    bool execute(const std::function<bool()>& accept={});
    bool wait();
    void capture(ID3D12Resource* source, UINT64 offset);
public:
    float depthSample(const DirectFrame&);
    void diagnose(const DirectFrame&, ID3D12Resource* vectors=nullptr);
    bool prepareGuides(const DirectFrame&, bool trace);
    void reset() { motion.reset(); }
    bool compose(const DirectFrame&,ID3D12Resource*,const std::function<bool()>&);
    ~DirectCopies();
    bool submitInputs(const DirectFrame&, ID3D12Resource* const* targets,bool transport);
    bool copyOutput(const DirectFrame&, ID3D12Resource* output);
};
}
