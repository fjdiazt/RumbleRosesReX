#include "direct.h"
#include <cassert>
#include <cmath>
using namespace rrxx::graphics;

static void test_scene_targets() {
    int color{},depth{},other{};
    SceneTargets<int,int> s;
    s.color=&color;
    s.depth=s.cleared=&depth;
    s.writes=1;
    s.overwrite(&other);
    assert(s.readable(true) && !s.readable(false));
    s.overwrite(&color);
    assert(!s.readable(true));
    s.mixed=false;
    s.saved=std::make_unique<int>(42);
    s.snapshot=true;
    assert(s.readable(false));
    s.overwrite(&depth);
    assert(!s.readable(true));
    s.retireDevice();
    assert(!s.saved && !s.snapshot && !s.color && !s.depth && !s.cleared && !s.writes);
}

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

struct MotionSample { float x,y,bgX,bgY; bool valid; };
static MotionSample measureShift(int dx,int dy,bool cut,bool occluded,bool stripes=false);
static void test_motion() {
    assert(!consecutive(0,1,true,false) && !consecutive(4,6,true,false));
    assert(!consecutive(4,5,false,false) && !consecutive(4,5,true,true));
    assert(consecutive(4,5,true,false));
    // Singles probe 4081 region, menu, camera cut, and fast motion near the cut.
    assert((MotionStats{51243,57600,3,9989}.valid()));
    assert((!MotionStats{55508,9008,9,4002}.valid()));
    assert((!MotionStats{1605,57600,41178,1603}.valid()));
    assert((!MotionStats{34361,57600,8735,33745}.valid()));
    auto m=measureShift(8,-4,false,false);
    assert(m.valid && std::abs(m.x+8)<0.5f && std::abs(m.y-4)<0.5f);
    assert(std::abs(m.bgX)<0.5f && std::abs(m.bgY)<0.5f);
    assert(!measureShift(0,0,true,false).valid);
    assert(!measureShift(8,0,false,true).valid);
    assert(measureShift(0,0,false,false).valid);
    assert(!measureShift(8,0,false,false,true).valid);
}
#include <cstdlib>
#include <signal.h>
int main() {
    _set_error_mode(_OUT_TO_STDERR);
    _set_abort_behavior(0,_WRITE_ABORT_MSG|_CALL_REPORTFAULT);
    signal(SIGABRT,[](int){std::_Exit(3);});
    test_scene_targets(); test_depth_stamp(); test_depth_readback(); test_motion();
}
#include <DirectXPackedVector.h>
static MotionSample measureShift(int dx,int dy,bool cut,bool occluded,bool stripes) {
    using Microsoft::WRL::ComPtr;
    ComPtr<ID3D12Device> dev;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> cmd;
    ComPtr<ID3D12DescriptorHeap> views;
    ComPtr<ID3D12Resource> color,depth,samples;
    ComPtr<ID3D12Fence> fence;
    D3D12_COMMAND_QUEUE_DESC q{};
    assert(SUCCEEDED(D3D12CreateDevice(nullptr,D3D_FEATURE_LEVEL_12_0,IID_PPV_ARGS(&dev))));
    assert(SUCCEEDED(dev->CreateCommandQueue(&q,IID_PPV_ARGS(&queue))));
    assert(SUCCEEDED(dev->CreateCommandAllocator(q.Type,IID_PPV_ARGS(&allocator))));
    assert(SUCCEEDED(dev->CreateCommandList(0,q.Type,allocator.Get(),nullptr,IID_PPV_ARGS(&cmd))));
    assert(SUCCEEDED(dev->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence))));
    D3D12_DESCRIPTOR_HEAP_DESC rt{D3D12_DESCRIPTOR_HEAP_TYPE_RTV,2};
    assert(SUCCEEDED(dev->CreateDescriptorHeap(&rt,IID_PPV_ARGS(&views))));
    auto c=views->GetCPUDescriptorHandleForHeapStart(),z=c;
    z.ptr+=dev->GetDescriptorHandleIncrementSize(rt.Type);
    D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
    auto rtState=D3D12_RESOURCE_STATE_RENDER_TARGET;
    auto src=D3D12_RESOURCE_STATE_COPY_SOURCE;
    D3D12_RESOURCE_DESC tex{D3D12_RESOURCE_DIMENSION_TEXTURE2D,0,2560,1440,1,1,
        DXGI_FORMAT_B8G8R8A8_UNORM,{1,0},D3D12_TEXTURE_LAYOUT_UNKNOWN,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET};
    assert(SUCCEEDED(dev->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&tex,rtState,nullptr,IID_PPV_ARGS(&color))));
    tex.Format=DXGI_FORMAT_R32_FLOAT;
    assert(SUCCEEDED(dev->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&tex,rtState,nullptr,IID_PPV_ARGS(&depth))));
    dev->CreateRenderTargetView(color.Get(),nullptr,c);
    dev->CreateRenderTargetView(depth.Get(),nullptr,z);
    heap.Type=D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC buf{D3D12_RESOURCE_DIMENSION_BUFFER,0,1536,1,1,1,DXGI_FORMAT_UNKNOWN,
                           {1,0},D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    assert(SUCCEEDED(dev->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&buf,
        D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&samples))));
    Motion motion;
    DirectFrame f{dev.Get(),queue.Get(),color.Get(),2560,1440,0,1,1};
    for (;f.serial<=2;++f.serial) {
        bool now=f.serial==2;
        if (now) {
            assert(SUCCEEDED(allocator->Reset()) && SUCCEEDED(cmd->Reset(allocator.Get(),nullptr)));
            transition(cmd.Get(),depth.Get(),src,rtState);
        }
        float bg=now && cut ? 1.f : 0.f;
        float sky[]={bg,bg,bg,1},farZ[4]={.8f},nearZ[4]={.2f};
        cmd->ClearRenderTargetView(c,sky,0,nullptr);
        cmd->ClearRenderTargetView(z,farZ,0,nullptr);
        if (now || !occluded) {
            int ox=1248-(now ? 0 : dx),oy=688-(now ? 0 : dy);
            D3D12_RECT rect{ox,oy,ox+64,oy+64};
            cmd->ClearRenderTargetView(z,nearZ,1,&rect);
            for (int x=0;x<64;x+=4) for(int y=0;y<64;y+=4) {
                float v=.1f+.8f*((x*17+y*7+x*y)%101)/100.f;
                if (stripes) v=x%8 ? .9f : .1f;
                float rgb[]={v,v,v,1};
                D3D12_RECT block{ox+x,oy+y,ox+x+4,oy+y+4};
                cmd->ClearRenderTargetView(c,rgb,1,&block);
            }
        }
        transition(cmd.Get(),depth.Get(),rtState,src);
        auto provider=motion.recordMotion(cmd.Get(),f,depth.Get());
        assert(provider==(now ? MotionSource::Estimated : MotionSource::Unavailable));
        if (now) {
            auto sample=[&](ID3D12Resource* tex,UINT x,UINT y,UINT offset) {
                D3D12_TEXTURE_COPY_LOCATION from{},to{};
                from.pResource=tex;
                to.pResource=samples.Get();
                to.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                to.PlacedFootprint={offset,{tex->GetDesc().Format,1,1,1,256}};
                D3D12_BOX pixel{x,y,0,x+1,y+1,1};
                cmd->CopyTextureRegion(&to,0,0,0,&from,&pixel);
            };
            sample(motion.vectors(),1280,720,0);
            sample(motion.vectors(),512,512,512);
            transition(cmd.Get(),motion.tiles(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,src);
            sample(motion.tiles(),160,90,1024);
        }
        assert(SUCCEEDED(cmd->Close()));
        ID3D12CommandList* lists[]={cmd.Get()};
        queue->ExecuteCommandLists(1,lists);
        assert(SUCCEEDED(queue->Signal(fence.Get(),f.serial)));
        assert(SUCCEEDED(fence->SetEventOnCompletion(f.serial,nullptr)));
        assert(fence->GetCompletedValue()==f.serial);
    }
    MotionStats stats{};
    assert(!motion.result(f,stats));
    --f.serial;
    void* data{};
    assert(SUCCEEDED(samples->Map(0,nullptr,&data)));
    auto* p=static_cast<uint16_t*>(data);
    using DirectX::PackedVector::XMConvertHalfToFloat;
    MotionSample result{XMConvertHalfToFloat(p[0]),XMConvertHalfToFloat(p[1]),
        XMConvertHalfToFloat(p[256]),XMConvertHalfToFloat(p[257]),motion.result(f,stats) && p[512]!=0};
    samples->Unmap(0,nullptr);
    return result;
}
