#include "direct.h"
#include "frame.h"
#include <fstream>

namespace rrxx::graphics {
// Keep large image readbacks out of timing runs, even when both switches are inherited.
static bool compareFrames() {
    static const bool enabled=GetEnvironmentVariableW(L"RRXX_COMPARE",nullptr,0)!=0 &&
        !GetEnvironmentVariableW(L"RRXX_TIMING",nullptr,0);
    return enabled;
}
void transition(ID3D12GraphicsCommandList* list, ID3D12Resource* r,
                       D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
    if (from==to) return;
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition = {r,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,from,to};
    list->ResourceBarrier(1,&barrier);
}

bool DirectCopies::wait() {
    if (!value) return true;
    if (fence->GetCompletedValue() < value && FAILED(fence->SetEventOnCompletion(value,nullptr))) return false;
    return fence->GetCompletedValue() == value;
}
DirectCopies::~DirectCopies() { wait(); }

float DirectCopies::depthSample(const DirectFrame& f) {
    if (!open(f) || !guides.recordDepth(list.Get(),f)) return -1;
    D3D12_RESOURCE_DESC buffer{};
    buffer.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer.Width=256;
    buffer.Height=buffer.DepthOrArraySize=buffer.MipLevels=buffer.SampleDesc.Count=1;
    buffer.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_READBACK};
    Ptr<ID3D12Resource> sample;
    if (FAILED(f.device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&buffer,
        D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&sample)))) return -1;
    D3D12_TEXTURE_COPY_LOCATION src{},dst{};
    src.pResource=guides.depth();
    src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dst.pResource=sample.Get();
    dst.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint={0,{DXGI_FORMAT_R32_FLOAT,1,1,1,256}};
    D3D12_BOX box{0,0,0,1,1,1};
    list->CopyTextureRegion(&dst,0,0,0,&src,&box);
    if (!execute() || !wait()) return -1;
    void* ptr{};
    if (FAILED(sample->Map(0,nullptr,&ptr))) return -1;
    float z=*static_cast<float*>(ptr);
    D3D12_RANGE empty{};
    sample->Unmap(0,&empty);
    return z;
}

void captureDepth(const DirectFrame& f) {
    static const bool trace=GetEnvironmentVariableW(L"RRXX_DEPTH_TRACE",nullptr,0)!=0;
    if (!trace || GetEnvironmentVariableW(L"RRXX_TIMING",nullptr,0) ||
        f.serial%60 || !f.depth.texture || f.depth.stamp.samples!=1) return;
    DirectCopies once;
    once.diagnose(f);
}

bool DirectCopies::prepareGuides(const DirectFrame& f,bool trace) {
    auto deadline=f.start+std::chrono::milliseconds(12);
    bool ready=acceptsDepth(f.depth.stamp,f.serial,f.epoch) &&
        (!value || fence->GetCompletedValue()==value) && open(f);
    if (ready && !guides.recordDepth(list.Get(),f)) { list->Close(); ready=false; }
    MotionStats stats{};
    MotionSource source=MotionSource::Unavailable;
    bool valid=false;
    if (ready) {
        source=motion.recordMotion(list.Get(),f,guides.depth());
        ready=execute();
        while (ready && fence->GetCompletedValue()<value && Clock::now()<deadline) SwitchToThread();
        ready=ready && fence->GetCompletedValue()==value && Clock::now()<=deadline;
        valid=ready && motion.result(f,stats) && source==MotionSource::Estimated;
    }
    if (!ready || (source==MotionSource::Estimated && !valid)) motion.reset();
    if (trace) {
        static std::ofstream log("motion.csv");
        UINT64 hz{};
        f.queue->GetTimestampFrequency(&hz);
        log << f.serial << ',' << f.epoch << ',' << f.depth.stamp.sceneMatch << ',' << ready << ','
            << int(source) << ',' << stats.reliable << ',' << stats.covered << ',' << stats.highCost
            << ',' << stats.moving << ',' << (hz ? (stats.end-stats.begin)*1e6/hz : 0) << ','
            << std::chrono::duration<double,std::micro>(Clock::now()-f.start).count() << ',' << valid << '\n';
        if (!(f.serial%30)) log.flush();
        if (ready && f.serial>=2600 && f.serial<=6500 && f.serial%120<2) {
            DirectCopies once;
            once.diagnose(f,source==MotionSource::Estimated ? motion.vectors() : nullptr);
        }
    }
    return valid;
}

void DirectCopies::diagnose(const DirectFrame& f,ID3D12Resource* vectors) {
    if (!open(f)) return;
    auto depth=f.depth.texture;
    auto desc=depth->GetDesc();
    f.device->GetCopyableFootprints(&desc,0,1,0,&footprint,nullptr,nullptr,&bytes);
    const auto base=(bytes+511)&~UINT64(511);
    auto color=f.color->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT rgb{};
    UINT64 count{};
    f.device->GetCopyableFootprints(&color,0,1,0,&rgb,nullptr,nullptr,&count);
    D3D12_RESOURCE_DESC buffer{};
    buffer.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer.Width=base+count+(vectors ? count : 0);
    buffer.Height=buffer.DepthOrArraySize=buffer.MipLevels=buffer.SampleDesc.Count=1;
    buffer.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_READBACK};
    if (FAILED(f.device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&buffer,
        D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&readback)))) return;
    if (f.depth.state!=D3D12_RESOURCE_STATE_COPY_SOURCE)
        transition(list.Get(),depth,f.depth.state,D3D12_RESOURCE_STATE_COPY_SOURCE);
    capture(depth,0);
    if (f.depth.state!=D3D12_RESOURCE_STATE_COPY_SOURCE)
        transition(list.Get(),depth,D3D12_RESOURCE_STATE_COPY_SOURCE,f.depth.state);
    std::ofstream("depth-layout.txt",std::ios::app) << f.serial << ' ' << f.depth.state << ' '
        << int(footprint.Footprint.Format) << ' ' << footprint.Footprint.RowPitch << ' ' << base << '\n';
    footprint=rgb;
    transition(list.Get(),f.color,D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_COPY_SOURCE);
    capture(f.color,base);
    if (vectors) {
        footprint.Footprint.Format=DXGI_FORMAT_R16G16_FLOAT;
        capture(vectors,base+count);
    }
    transition(list.Get(),f.color,D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
    if (!execute() || !wait()) return;
    void* ptr{};
    if (FAILED(readback->Map(0,nullptr,&ptr))) return;
    std::ofstream("pair-"+std::to_string(f.serial)+".bin",std::ios::binary)
        .write(static_cast<char*>(ptr),buffer.Width);
    D3D12_RANGE empty{};
    readback->Unmap(0,&empty);
}

bool DirectCopies::open(const DirectFrame& f) {
    if (queue) {
        return queue.Get()==f.queue && wait() && SUCCEEDED(allocator->Reset()) &&
               SUCCEEDED(list->Reset(allocator.Get(),nullptr));
    }
    auto dev=f.device;
    if (FAILED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&allocator))) ||
        FAILED(dev->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,allocator.Get(),nullptr,
                                      IID_PPV_ARGS(&list))) ||
        FAILED(dev->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence)))) return false;
    queue=f.queue;
    return true;
}
bool DirectCopies::execute(const std::function<bool()>& accept) {
    if (FAILED(list->Close())) return false;
    ID3D12CommandList* calls[]={list.Get()};
    if (accept && !accept()) return false;
    queue->ExecuteCommandLists(1,calls);
    if (FAILED(queue->Signal(fence.Get(),value+1))) return false;
    ++value;
    return true;
}
void DirectCopies::capture(ID3D12Resource* source, UINT64 offset) {
    D3D12_TEXTURE_COPY_LOCATION src{}, dst{};
    src.pResource=source;
    src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dst.pResource=readback.Get();
    dst.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint=footprint;
    dst.PlacedFootprint.Offset=offset;
    list->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
}

bool DirectCopies::submitInputs(const DirectFrame& f, ID3D12Resource* const* targets,bool transport) {
    if (!open(f)) return false;
    if ((transport || compareFrames()) && !readback) {
        const auto image=f.color->GetDesc();
        f.device->GetCopyableFootprints(&image,0,1,0,&footprint,nullptr,nullptr,&bytes);
        bytes=(bytes+511)&~UINT64(511);
        D3D12_RESOURCE_DESC buffer{};
        buffer.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
        buffer.Width=(transport ? 2 : 4)*bytes;
        buffer.Height=buffer.DepthOrArraySize=buffer.MipLevels=buffer.SampleDesc.Count=1;
        buffer.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_READBACK};
        if (FAILED(f.device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&buffer,
            D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&readback)))) return false;
    }
    auto cmd=list.Get();
    transition(cmd,f.color,D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_COPY_SOURCE);
    transition(cmd,targets[FEED_COLOR],D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_COPY_DEST);
    cmd->CopyResource(targets[FEED_COLOR],f.color);
    transition(cmd,targets[FEED_COLOR],D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_COMMON);
    if (transport) capture(f.color,0);
    else for (auto index : {FEED_DEPTH,FEED_MV}) {
        transition(cmd,targets[index],D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_COPY_DEST);
        cmd->CopyResource(targets[index],index==FEED_DEPTH ? guides.depth() : motion.vectors());
        transition(cmd,targets[index],D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_COMMON);
    }
    transition(cmd,f.color,D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
    return execute();
}

bool DirectCopies::compose(const DirectFrame& f,ID3D12Resource* output,const std::function<bool()>& accept) {
    if (!open(f)) return false;
    auto cmd=list.Get();
    transition(cmd,output,D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_COPY_SOURCE);
    const bool sample=compareFrames() && f.serial>=3300 && f.serial<=7805 && f.serial%300<5;
    if (sample) {
        transition(cmd,f.color,D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_COPY_SOURCE);
        capture(f.color,0);
        capture(output,bytes);
        transition(cmd,f.color,D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
        footprint.Footprint.Format=DXGI_FORMAT_R32_FLOAT;
        capture(guides.depth(),2*bytes);
        footprint.Footprint.Format=DXGI_FORMAT_R16G16_FLOAT;
        capture(motion.vectors(),3*bytes);
        footprint.Footprint.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
    }
    transition(cmd,f.color,D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_COPY_DEST);
    cmd->CopyResource(f.color,output);
    transition(cmd,f.color,D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_RENDER_TARGET);
    transition(cmd,output,D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_COMMON);
    if (!execute(accept)) return false;
    if (sample && wait()) {
        void* data{};
        if (SUCCEEDED(readback->Map(0,nullptr,&data))) {
            std::ofstream("compare-"+std::to_string(f.epoch)+"-"+std::to_string(f.serial)+".bin",std::ios::binary)
                .write(static_cast<char*>(data),4*bytes);
            D3D12_RANGE noWrites{};
            readback->Unmap(0,&noWrites);
        }
    }
    return true;
}

bool DirectCopies::copyOutput(const DirectFrame& f, ID3D12Resource* output) {
    if (!open(f)) return false;
    transition(list.Get(),output,D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_COPY_SOURCE);
    capture(output,bytes);
    transition(list.Get(),output,D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_COMMON);
    if (!execute() || !wait()) return false;
    void* ptr{};
    if (FAILED(readback->Map(0,nullptr,&ptr))) return false;
    auto data=static_cast<const unsigned char*>(ptr);
    const bool match=sameImage(data,data+bytes,f.width,f.height,footprint.Footprint.RowPitch);
    D3D12_RANGE noWrites{};
    readback->Unmap(0,&noWrites);
    return match;
}
}
