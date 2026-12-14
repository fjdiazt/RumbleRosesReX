#include "direct.h"
#include <cassert>
#include <cmath>
using namespace rrxx::graphics;

static void test_depth_stamp() {
    DepthStamp d{7,2,2560,1440,1,true,true,false};
    assert(acceptsDepth(d,7,2));
    assert(!acceptsDepth(d,8,2) && !acceptsDepth(d,7,3));
    auto bad=d; bad.sceneMatch=false; assert(!acceptsDepth(bad,7,2));
    bad=d; bad.overwritten=true; assert(!acceptsDepth(bad,7,2));
    bad=d; bad.width=1024; assert(!acceptsDepth(bad,7,2));
    bad=d; bad.formatSupported=false; assert(!acceptsDepth(bad,7,2));
    bad=d; bad.samples=3; assert(!acceptsDepth(bad,7,2));
}

static void test_depth_readback() {
    using Microsoft::WRL::ComPtr;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> cmd;
    ComPtr<ID3D12DescriptorHeap> dsv;
    ComPtr<ID3D12Resource> src;
    D3D12_COMMAND_QUEUE_DESC q{};
    assert(SUCCEEDED(D3D12CreateDevice(nullptr,D3D_FEATURE_LEVEL_12_0,IID_PPV_ARGS(&device))));
    assert(SUCCEEDED(device->CreateCommandQueue(&q,IID_PPV_ARGS(&queue))));
    D3D12_RESOURCE_DESC desc{D3D12_RESOURCE_DIMENSION_TEXTURE2D,0,2560,1440,1,1,
        DXGI_FORMAT_R24G8_TYPELESS,{1,0},D3D12_TEXTURE_LAYOUT_UNKNOWN,D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL};
    D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
    assert(SUCCEEDED(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,
        D3D12_RESOURCE_STATE_DEPTH_WRITE,nullptr,IID_PPV_ARGS(&src))));
    D3D12_DESCRIPTOR_HEAP_DESC views{D3D12_DESCRIPTOR_HEAP_TYPE_DSV,1};
    assert(SUCCEEDED(device->CreateDescriptorHeap(&views,IID_PPV_ARGS(&dsv))));
    auto h=dsv->GetCPUDescriptorHandleForHeapStart();
    D3D12_DEPTH_STENCIL_VIEW_DESC view{DXGI_FORMAT_D24_UNORM_S8_UINT,D3D12_DSV_DIMENSION_TEXTURE2D};
    device->CreateDepthStencilView(src.Get(),&view,h);
    assert(SUCCEEDED(device->CreateCommandAllocator(q.Type,IID_PPV_ARGS(&allocator))));
    assert(SUCCEEDED(device->CreateCommandList(0,q.Type,allocator.Get(),nullptr,IID_PPV_ARGS(&cmd))));
    cmd->ClearDepthStencilView(h,D3D12_CLEAR_FLAG_DEPTH,0.8f,0,0,nullptr);
    assert(SUCCEEDED(cmd->Close()));
    ID3D12CommandList* lists[]={cmd.Get()};
    queue->ExecuteCommandLists(1,lists);
    DirectFrame f{device.Get(),queue.Get(),nullptr,2560,1440,7,7,2};
    f.depth={src.Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,desc.Format,{7,2,2560,1440,1,true,true,false},false};
    DirectCopies copies;
    assert(std::abs(copies.depthSample(f)-0.8f)<1e-5f);
    f.depth.reverse=true;
    assert(std::abs(copies.depthSample(f)-0.2f)<1e-5f);
}

int main() { test_depth_stamp(); test_depth_readback(); }
