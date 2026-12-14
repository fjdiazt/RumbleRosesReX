#pragma once
#include <d3d12.h>
#include <cstdint>
#include <wrl/client.h>

namespace rrxx::graphics {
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
