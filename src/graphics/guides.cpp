#include "direct.h"
#include "rrxx_depth.h"

namespace rrxx::graphics {
bool Guides::init(ID3D12Device* device) {
    D3D12_DESCRIPTOR_RANGE ranges[]={
        {D3D12_DESCRIPTOR_RANGE_TYPE_SRV,1,0,0,0},
        {D3D12_DESCRIPTOR_RANGE_TYPE_UAV,1,0,0,1}
    };
    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[0].DescriptorTable={2,ranges};
    params[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[1].Constants={0,0,1};
    D3D12_ROOT_SIGNATURE_DESC sig{2,params};
    Ptr<ID3DBlob> blob;
    if (FAILED(D3D12SerializeRootSignature(&sig,D3D_ROOT_SIGNATURE_VERSION_1,&blob,nullptr)) ||
        FAILED(device->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),
                                           IID_PPV_ARGS(&root)))) return false;
    D3D12_COMPUTE_PIPELINE_STATE_DESC pso{};
    pso.pRootSignature=root.Get();
    pso.CS={rrxx_depth,sizeof(rrxx_depth)};
    D3D12_DESCRIPTOR_HEAP_DESC heapDesc{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,2,
                                       D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
    D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC image{D3D12_RESOURCE_DIMENSION_TEXTURE2D,0,2560,1440,1,1,
        DXGI_FORMAT_R32_FLOAT,{1,0},D3D12_TEXTURE_LAYOUT_UNKNOWN,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS};
    return SUCCEEDED(device->CreateComputePipelineState(&pso,IID_PPV_ARGS(&pipeline))) &&
           SUCCEEDED(device->CreateDescriptorHeap(&heapDesc,IID_PPV_ARGS(&views))) &&
           SUCCEEDED(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&image,
               D3D12_RESOURCE_STATE_COPY_SOURCE,nullptr,IID_PPV_ARGS(&converted)));
}

bool Guides::recordDepth(ID3D12GraphicsCommandList* list,const DirectFrame& f) {
    const auto& d=f.depth;
    if (!d.texture || !acceptsDepth(d.stamp,f.serial,f.epoch)) return false;
    auto desc=d.texture->GetDesc();
    if (desc.Format!=DXGI_FORMAT_R24G8_TYPELESS || desc.Width!=2560 || desc.Height!=1440 ||
        desc.SampleDesc.Count!=1 || desc.DepthOrArraySize!=1 || desc.MipLevels!=1 ||
        (desc.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE)) return false;
    if (!converted && !init(f.device)) return false;
    auto handle=views->GetCPUDescriptorHandleForHeapStart();
    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format=DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    srv.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2D.MipLevels=1;
    f.device->CreateShaderResourceView(d.texture,&srv,handle);
    handle.ptr+=f.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    f.device->CreateUnorderedAccessView(converted.Get(),nullptr,nullptr,handle);
    transition(list,d.texture,d.state,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    transition(list,converted.Get(),D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    list->SetDescriptorHeaps(1,views.GetAddressOf());
    list->SetComputeRootSignature(root.Get());
    list->SetComputeRootDescriptorTable(0,views->GetGPUDescriptorHandleForHeapStart());
    list->SetComputeRoot32BitConstant(1,d.reverse,0);
    list->SetPipelineState(pipeline.Get());
    list->Dispatch(320,180,1);
    transition(list,converted.Get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_COPY_SOURCE);
    transition(list,d.texture,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,d.state);
    return true;
}
}
#include "rrxx_Pyramid.h"
#include "rrxx_Match.h"
#include "rrxx_Expand.h"

namespace rrxx::graphics {
static constexpr auto uav=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
static constexpr auto src=D3D12_RESOURCE_STATE_COPY_SOURCE;
bool Motion::init(ID3D12Device* dev) {
    D3D12_DESCRIPTOR_RANGE ranges[]={{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,2,0,0,0},
                                     {D3D12_DESCRIPTOR_RANGE_TYPE_UAV,9,0,0,2}};
    D3D12_ROOT_PARAMETER table{};
    table.ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    table.DescriptorTable={2,ranges};
    D3D12_ROOT_SIGNATURE_DESC sig{1,&table};
    Ptr<ID3DBlob> blob;
    if (FAILED(D3D12SerializeRootSignature(&sig,D3D_ROOT_SIGNATURE_VERSION_1,&blob,nullptr)) ||
        FAILED(dev->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),
                                        IID_PPV_ARGS(&root)))) return false;
    D3D12_SHADER_BYTECODE shaders[]={{rrxx_Pyramid,sizeof(rrxx_Pyramid)},
        {rrxx_Match,sizeof(rrxx_Match)},{rrxx_Expand,sizeof(rrxx_Expand)}};
    for (int i=0;i<3;i++) {
        D3D12_COMPUTE_PIPELINE_STATE_DESC pso{};
        pso.pRootSignature=root.Get();
        pso.CS=shaders[i];
        if (FAILED(dev->CreateComputePipelineState(&pso,IID_PPV_ARGS(&stages[i])))) return false;
    }
    D3D12_DESCRIPTOR_HEAP_DESC heapDesc{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,11,
                                       D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
    D3D12_QUERY_HEAP_DESC query{D3D12_QUERY_HEAP_TYPE_TIMESTAMP,2};
    if (FAILED(dev->CreateDescriptorHeap(&heapDesc,IID_PPV_ARGS(&views))) ||
        FAILED(dev->CreateQueryHeap(&query,IID_PPV_ARGS(&timestamps)))) return false;
    D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
    for(int i=0;i<8;i++) {
        unsigned level=i==7 ? 0 : i==6 ? 3 : i%3;
        D3D12_RESOURCE_DESC image{D3D12_RESOURCE_DIMENSION_TEXTURE2D,0,2560u>>level,1440u>>level,1,1,
            i==7 ? DXGI_FORMAT_R16G16_FLOAT : DXGI_FORMAT_R32_UINT,{1,0},D3D12_TEXTURE_LAYOUT_UNKNOWN,
            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS};
        if (FAILED(dev->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&image,i==7 ? src : uav,
                                                nullptr,IID_PPV_ARGS(&plane[i])))) return false;
    }
    D3D12_RESOURCE_DESC buf{D3D12_RESOURCE_DIMENSION_BUFFER,0,16,1,1,1,DXGI_FORMAT_UNKNOWN,
        {1,0},D3D12_TEXTURE_LAYOUT_ROW_MAJOR,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS};
    if (FAILED(dev->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&buf,uav,nullptr,
                                            IID_PPV_ARGS(&plane[8])))) return false;
    heap.Type=D3D12_HEAP_TYPE_READBACK;
    buf.Width=sizeof(MotionStats);
    buf.Flags=D3D12_RESOURCE_FLAG_NONE;
    return SUCCEEDED(dev->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&buf,
        D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&readback)));
}

MotionSource Motion::recordMotion(ID3D12GraphicsCommandList* cmd,const DirectFrame& f,ID3D12Resource* depth) {
    if (!depth || f.width!=2560 || f.height!=1440 || !f.color ||
        (f.color->GetDesc().Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) ||
        (!readback && !init(f.device))) return MotionSource::Unavailable;
    auto h=views->GetCPUDescriptorHandleForHeapStart();
    auto inc=f.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    for (auto* r : {f.color,depth}) {
        f.device->CreateShaderResourceView(r,nullptr,h);
        h.ptr+=inc;
        transition(cmd,r,r==depth ? src : D3D12_RESOURCE_STATE_RENDER_TARGET,
                   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    }
    for (int i=0;i<8;i++) {
        auto* r=plane[swap && i<6 ? (i+3)%6 : i].Get();
        f.device->CreateUnorderedAccessView(r,nullptr,nullptr,h);
        h.ptr+=inc;
    }
    D3D12_UNORDERED_ACCESS_VIEW_DESC raw{DXGI_FORMAT_R32_TYPELESS,D3D12_UAV_DIMENSION_BUFFER};
    raw.Buffer.NumElements=4;
    raw.Buffer.Flags=D3D12_BUFFER_UAV_FLAG_RAW;
    f.device->CreateUnorderedAccessView(plane[8].Get(),nullptr,&raw,h);
    cmd->SetDescriptorHeaps(1,views.GetAddressOf());
    cmd->SetComputeRootSignature(root.Get());
    cmd->SetComputeRootDescriptorTable(0,views->GetGPUDescriptorHandleForHeapStart());
    bool pair=consecutive(serial,f.serial,epoch==f.epoch,false);
    cmd->EndQuery(timestamps.Get(),D3D12_QUERY_TYPE_TIMESTAMP,0);
    transition(cmd,vectors(),src,uav);
    for (int i=0;i<(pair ? 3 : 1);++i) {
        cmd->SetPipelineState(stages[i].Get());
        cmd->Dispatch(i==0 ? 80 : i==1 ? 40 : 320,i==2 ? 180 : 45,1);
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;
        cmd->ResourceBarrier(1,&barrier);
    }
    transition(cmd,vectors(),uav,src);
    cmd->EndQuery(timestamps.Get(),D3D12_QUERY_TYPE_TIMESTAMP,1);
    cmd->ResolveQueryData(timestamps.Get(),D3D12_QUERY_TYPE_TIMESTAMP,0,2,readback.Get(),16);
    transition(cmd,plane[8].Get(),uav,src);
    cmd->CopyBufferRegion(readback.Get(),0,plane[8].Get(),0,16);
    transition(cmd,plane[8].Get(),src,uav);
    transition(cmd,depth,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,src);
    transition(cmd,f.color,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
    swap=!swap;
    epoch=f.epoch;
    serial=f.serial;
    return pair ? MotionSource::Estimated : MotionSource::Unavailable;
}

bool Motion::result(const DirectFrame& f,MotionStats& stats) {
    void* data{};
    if (!serial || serial!=f.serial || epoch!=f.epoch || !readback ||
        FAILED(readback->Map(0,nullptr,&data))) return false;
    std::memcpy(&stats,data,sizeof(stats));
    D3D12_RANGE empty{};
    readback->Unmap(0,&empty);
    return stats.valid();
}
}
