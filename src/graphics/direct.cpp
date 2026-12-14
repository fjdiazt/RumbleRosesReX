#include "direct.h"
#include "frame.h"

namespace rrxx::graphics {
static void transition(ID3D12GraphicsCommandList* list, ID3D12Resource* r,
                       D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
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
bool DirectCopies::execute() {
    if (FAILED(list->Close())) return false;
    ID3D12CommandList* calls[]={list.Get()};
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

bool DirectCopies::submitInputs(const DirectFrame& f, ID3D12Resource* const* targets) {
    if (!open(f)) return false;
    if (!readback) {
        const auto image=f.color->GetDesc();
        f.device->GetCopyableFootprints(&image,0,1,0,&footprint,nullptr,nullptr,&bytes);
        bytes=(bytes+511)&~UINT64(511);
        D3D12_RESOURCE_DESC buffer{};
        buffer.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
        buffer.Width=2*bytes;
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
    capture(f.color,0);
    transition(cmd,f.color,D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
    return execute();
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
