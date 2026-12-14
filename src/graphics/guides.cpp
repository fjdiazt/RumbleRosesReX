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
