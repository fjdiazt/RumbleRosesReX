#include "direct.h"
#include "frame.h"
#include <cassert>
#include <vector>
#include <fstream>
#include <iostream>
#include <thread>
using namespace rrxx::graphics;
static void test_delayed_return() {
    using namespace std::chrono_literals;
    Timeline slot;
    slot.cold=false;
    assert(slot.begin(20));
    unsigned copies=0;
    bool marker=false;
    auto finish=[&](auto elapsed) {
        if (!slot.finish(20,1,1,true)) return;
        if (!canCompose(20,slot.serial,directEpoch(),slot.generation,true,true,withinBudget(elapsed))) return;
        ++copies;
        marker=true;
    };
    finish(12ms+1ns);
    assert(!copies && !marker && !slot.pending);
    assert(slot.begin(21));
    reconcileDirect({},false);
    assert(!slot.finish(21,2,2,true,slot.generation+1));
    assert(!copies && !marker);
}

static void test_scene_eligibility() {
    PresentInfoV1 p{9,2560,1440,2560,1440,0};
    assert(shouldSplit(p,2560,1440,8,true));
    assert(!shouldSplit(p,2560,1440,9,true));
    assert(!shouldSplit({9,1280,720,1280,720,0},1280,720,8,true));
    assert(!shouldSplit({9,2560,1440,2400,1350,0},2560,1440,8,true));
    assert(!shouldSplit(p,2560,1440,8,false));
    assert(!shouldSplit(p,1920,1080,8,true));
    p.fsr=1;
    assert(!shouldSplit(p,2560,1440,8,true));
}

static void test_transport() {
    std::vector<unsigned char> row{1,2,3,4,5,6,7,8,0,0};
    auto copy=row;
    copy[9]=1;
    assert(sameImage(row.data(),copy.data(),2,1,10));
    copy[7]=0;
    assert(!sameImage(row.data(),copy.data(),2,1,10));
}

// Optional isolated end-to-end test. The old helper leaves the green half untouched.
static int fixture(std::filesystem::path root, bool fsr) {
    using Microsoft::WRL::ComPtr;
    using namespace std::chrono_literals;
    if (!std::filesystem::exists(root/"transport.flag")) return 2;
    ComPtr<ID3D12Device> dev;
    ComPtr<ID3D12CommandQueue> q;
    ComPtr<ID3D12CommandAllocator> alloc;
    ComPtr<ID3D12GraphicsCommandList> cmd;
    ComPtr<ID3D12Resource> tex;
    ComPtr<ID3D12DescriptorHeap> views;
    D3D12_COMMAND_QUEUE_DESC desc{};
    D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC image{D3D12_RESOURCE_DIMENSION_TEXTURE2D,0,2560,1440,1,1,
        DXGI_FORMAT_B8G8R8A8_UNORM,{1,0},D3D12_TEXTURE_LAYOUT_UNKNOWN,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET};
    D3D12_DESCRIPTOR_HEAP_DESC rtv{D3D12_DESCRIPTOR_HEAP_TYPE_RTV,1};
    if (FAILED(D3D12CreateDevice(nullptr,D3D_FEATURE_LEVEL_12_0,IID_PPV_ARGS(&dev))) ||
        FAILED(dev->CreateCommandQueue(&desc,IID_PPV_ARGS(&q))) ||
        FAILED(dev->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&image,
               D3D12_RESOURCE_STATE_RENDER_TARGET,nullptr,IID_PPV_ARGS(&tex))) ||
        FAILED(dev->CreateDescriptorHeap(&rtv,IID_PPV_ARGS(&views))) ||
        FAILED(dev->CreateCommandAllocator(desc.Type,IID_PPV_ARGS(&alloc))) ||
        FAILED(dev->CreateCommandList(0,desc.Type,alloc.Get(),nullptr,IID_PPV_ARGS(&cmd)))) return 3;
    auto handle=views->GetCPUDescriptorHandleForHeapStart();
    dev->CreateRenderTargetView(tex.Get(),nullptr,handle);
    const float red[]={1,0,0,1}, green[]={0,1,0,1};
    D3D12_RECT right{1280,0,2560,1440};
    cmd->ClearRenderTargetView(handle,red,0,nullptr);
    cmd->ClearRenderTargetView(handle,green,1,&right);
    if (FAILED(cmd->Close())) return 4;
    ID3D12CommandList* lists[]={cmd.Get()};
    q->ExecuteCommandLists(1,lists);
    auto session=root/"sessions"/(std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));
    configureDirect(session);
    const Request request{Mode::Dlaa,false};
    DirectFrame f{dev.Get(),q.Get(),tex.Get(),2560,1440};
    f.epoch=directEpoch();
    auto until=Clock::now()+65s;
    std::string line;
    while (Clock::now()<until && line.empty()) {
        f.start=Clock::now();
        ++f.serial;
        reconcileDirect(request,true);
        processDirect(f);
        std::this_thread::sleep_for(16ms);
        std::getline(std::ifstream(session/"transport.csv"),line);
    }
    if (line.empty()) return 5;
    std::cout << "first return " << line << std::endl;
    until=Clock::now()+5s;
    while (Clock::now()<until) {
        reconcileDirect(fsr ? request : Request{},!fsr);
        std::string status;
        std::getline(std::ifstream(session/"status.json"),status);
        if (status.contains("Closed")) {
            retireDirect();
            std::cout << (fsr ? "FSR" : "Off") << " retired" << std::endl;
            return line.ends_with(",1") ? 0 : 6;
        }
        std::this_thread::sleep_for(10ms);
    }
    return 7;
}

int main(int argc, char** argv) {
    if (argc==2 && std::string_view(argv[1])=="timing") {
        assert(sceneSerial()==1);
        RRXXRecordPresent(2560,1440,2560,1440,false);
        abandonScene();
        assert(sceneSerial()==3);
        RRXXRecordPresent(2560,1440,2560,1440,false);
        PresentInfoV1 p{};
        assert(RRXXGetPresentInfo(&p) && p.frame==2);
        RRXXRecordOutput(p.frame,true);
        return 0;
    }
    if (argc==3) return fixture(argv[1],std::string_view(argv[2])=="fsr");
    bool restored=false;
    assert(!splitScene([]{return false;},[&]{restored=true;}));
    assert(restored);
    test_scene_eligibility();
    test_transport();
    test_delayed_return();
}
