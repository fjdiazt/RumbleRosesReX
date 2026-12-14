#pragma once
#include <d3d12.h>
#include <cstdint>
#include <memory>
#include <wrl/client.h>

namespace rrxx::graphics {
template<class Surface,class Texture>
struct SceneTargets {
    Surface *color{}, *depth{}, *cleared{};
    std::unique_ptr<Texture> saved;
    bool snapshot{},mixed{};
    unsigned writes{};
    void overwrite(Surface* dst) {
        if (dst && (dst==color || dst==depth)) mixed=true;
        if (dst==cleared) cleared=nullptr;
    }
    bool readable(bool depthWrite) const {
        return depth && depth==cleared && writes && !mixed && (snapshot ? bool(saved) : depthWrite);
    }
    void retireDevice() { *this={}; }
};
struct DepthStamp {
    uint64_t serial{}, epoch{};
    uint32_t width{}, height{}, samples{};
    bool sceneMatch{}, formatSupported{}, overwritten{};
};
inline bool acceptsDepth(const DepthStamp& d,uint64_t serial,uint64_t epoch) {
    return serial && d.serial==serial && d.epoch==epoch && d.width==2560 && d.height==1440 &&
           d.samples==1 && d.sceneMatch && d.formatSupported && !d.overwritten;
}
struct DepthCandidate {
    ID3D12Resource* texture{};
    D3D12_RESOURCE_STATES state{};
    DXGI_FORMAT format{};
    DepthStamp stamp{};
    bool reverse{};
};
struct DirectFrame;
inline bool consecutive(uint64_t prev,uint64_t next,bool sameEpoch,bool cut) {
    return prev && next && next==prev+1 && sameEpoch && !cut;
}
enum class MotionSource { Unavailable, Renderer, Estimated };
struct MotionStats {
    unsigned reliable,covered,highCost,moving;
    uint64_t begin,end;
    // 320x180 tiles. Reject low confidence, sparse menu depth and large appearance changes.
    bool valid() const { return reliable>=28800 && covered>=34560 && highCost<8640; }
};
class Motion {
    template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    Ptr<ID3D12RootSignature> root;
    Ptr<ID3D12PipelineState> stages[3];
    Ptr<ID3D12DescriptorHeap> views;
    Ptr<ID3D12Resource> plane[9],readback;
    Ptr<ID3D12QueryHeap> timestamps;
    uint64_t serial{},epoch{};
    bool swap{};
    bool init(ID3D12Device*);
public:
    MotionSource recordMotion(ID3D12GraphicsCommandList*,const DirectFrame&,ID3D12Resource* depth);
    bool result(const DirectFrame&,MotionStats&);
    ID3D12Resource* vectors() const { return plane[7].Get(); }
    ID3D12Resource* tiles() const { return plane[6].Get(); }
    void reset() { serial=0; }
};
class Guides {
    template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    Ptr<ID3D12RootSignature> root;
    Ptr<ID3D12PipelineState> pipeline;
    Ptr<ID3D12DescriptorHeap> views;
    Ptr<ID3D12Resource> converted;
    bool init(ID3D12Device*);
public:
    bool recordDepth(ID3D12GraphicsCommandList*,const DirectFrame&);
    ID3D12Resource* depth() const { return converted.Get(); }
};
void transition(ID3D12GraphicsCommandList* list, ID3D12Resource* r,
                D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to);
}
