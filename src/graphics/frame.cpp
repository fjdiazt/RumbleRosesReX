#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#ifdef RRXX_DIRECT_D3D12
#include "direct.h"
#include <d3d12sdklayers.h>
#else
#include <reshade.hpp>
#endif
#include "frame.h"
#include "bootstrap.h"
#include <atomic>
#include <fstream>
#include <thread>
#include <mutex>
#include <memory>
#include <chrono>
#include <iterator>

#ifndef RRXX_DIRECT_D3D12
using namespace reshade::api;
#endif
using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;
namespace rrxx::graphics {
#ifndef RRXX_DIRECT_D3D12
using U = resource_usage;
struct FrameView {
    command_queue* queue;
    command_list* list;
    resource color, depth, motion;
    uint64_t serial;
};
#endif
static LiveMode live;
struct Session {
    Host host;
    ComPtr<ID3D12Device> dev;
    ComPtr<ID3D12Resource> textures[4];
    ComPtr<ID3D12Fence> in, out;
    uint32_t w,h;
    Request request;
    Timeline timeline;
    HANDLE wake = CreateEventW(nullptr,FALSE,FALSE,nullptr);
    HANDLE done = CreateEventW(nullptr,FALSE,FALSE,nullptr);
    std::atomic_bool ready{}, failed{}, stop{}, neural{}, warm{}, retired{};
    std::atomic_bool verified{};
    std::atomic_uint64_t delivered{}, submitted{}, misses{};
    FeedFrameMsg message{};
    bool rebuilding{};
    std::chrono::steady_clock::time_point sent;
    std::thread worker;
    bool transport{};
    uint64_t since{};
    unsigned strikes{};
    Choice choice{};
    Adapter adapter{};
    std::string modelHash;
#ifdef RRXX_DIRECT_D3D12
    DirectCopies copies;
    uint64_t helperId{},helperStarted{},sessionEpoch=directEpoch();
    uint64_t compared{};
    void reportValidation() {
        ComPtr<ID3D12InfoQueue> messages;
        if (FAILED(dev.As(&messages))) return;
        std::ofstream report(host.session/"validation.log");
        unsigned errors=0;
        for (UINT64 i=0; i<messages->GetNumStoredMessages(); ++i) {
            SIZE_T bytes{};
            if (FAILED(messages->GetMessage(i,nullptr,&bytes))) return;
            std::vector<unsigned char> data(bytes);
            auto msg=reinterpret_cast<D3D12_MESSAGE*>(data.data());
            if (FAILED(messages->GetMessage(i,msg,&bytes))) return;
            if (msg->Severity<=D3D12_MESSAGE_SEVERITY_ERROR) {
                ++errors;
                report << msg->pDescription << '\n';
            }
        }
        report << "errors=" << errors << '\n';
    }
#endif

    Session(fs::path session, ID3D12Device* d, Request req, uint32_t width, uint32_t height)
        : dev(d), w(width), h(height), request(req) {
        host.session = session;
        worker = std::thread([this] {
            try { work(); } catch (...) { failed = true; }
            if (!stop) failed = true;
            SetEvent(done);
            host.stop();
            if (stop) status("Closed");
            retired = true;
        });
    }
    ~Session() {
        stop = true;
        host.cancel();
        SetEvent(wake);
        worker.join();
        CloseHandle(wake);
        CloseHandle(done);
    }

    void status(const char* state) {
        auto path = host.session/"status.json";
        auto temp = host.session/"status.tmp";
        std::ofstream f(temp);
        f << "{\"schema\":1,\"pid\":" << GetCurrentProcessId()
#ifdef RRXX_DIRECT_D3D12
          << ",\"epoch\":" << sessionEpoch << ",\"helper\":" << helperId
#endif
          << ",\"state\":\"" << state << "\",\"width\":" << w << ",\"height\":" << h
          << ",\"device\":" << adapter.device << ",\"requestedNr\":" << request.nr
          << ",\"model\":" << int(choice.model) << ",\"sha256\":\"" << modelHash
          << "\",\"submitted\":" << submitted.load() << ",\"delivered\":" << delivered.load()
          << ",\"timeouts\":" << misses.load() << "}\n";
        f.close();
        if (f) MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING);
    }

    bool open(FeedBuildAck& ack) {
        auto shared = [&](uint64_t val, auto& obj) {
            if (!val) return false;
            HANDLE handle = reinterpret_cast<HANDLE>(val);
            HRESULT hr = dev->OpenSharedHandle(handle,IID_PPV_ARGS(obj.ReleaseAndGetAddressOf()));
            CloseHandle(handle);
            return SUCCEEDED(hr);
        };
        bool ok = shared(ack.fence_in,in);
        ok &= shared(ack.fence_out,out);
        const DXGI_FORMAT formats[] = { DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM,
                                        DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R16G16_FLOAT };
        for (unsigned i=0; i<4; ++i) {
            if (!shared(ack.tex[i],textures[i])) { ok = false; continue; }
            auto desc = textures[i]->GetDesc();
            ok &= desc.Width == w && desc.Height == h && desc.SampleDesc.Count == 1 &&
                  desc.Format == formats[i] && desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        }
        return ok;
    }
    void work() {
        auto deadline = GetTickCount64()+60000;
        Warmup startup;
#ifdef RRXX_DIRECT_D3D12
        ProfileProof proof;
        RRXXTuning first{};
#endif
        auto root = host.session.parent_path().parent_path();
        auto luid = dev->GetAdapterLuid();
        ComPtr<IDXGIFactory4> factory;
        ComPtr<IDXGIAdapter1> gpu;
        DXGI_ADAPTER_DESC1 desc{};
        if (!wake || !done || FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) ||
            FAILED(factory->EnumAdapterByLuid(luid,IID_PPV_ARGS(&gpu))) || FAILED(gpu->GetDesc1(&desc))) return;
        adapter = {desc.VendorId, desc.DeviceId, true};
        auto inventory = inspect(root,clientLayout);
        choice = resolve(request,adapter,inventory);
        if (choice.mode == Mode::Off || !qualified(adapter,choice,w,h)) { status("Unavailable"); return; }
        neural = choice.model != Model::None;
#ifdef RRXX_GRAPHICS_TEST_MODES
        transport = fs::exists(root/"transport.flag");
#endif
        status("Starting");
        if (stop || !host.start(choice,luid,GetCurrentProcessId(),inventory.signedDigest)) { status("HostFailed"); return; }
        auto dir = host.directory;
#ifdef RRXX_DIRECT_D3D12
        helperId=host.pid();
        helperStarted=host.started();
#endif
        if (neural) modelHash = digest(dir/"nvngx_dlssnr.dll");
        FeedBuild b{};
        b.width = w; b.height = h;
        b.transport = transport;
        b.output_fmt = b.color_fmt = DXGI_FORMAT_B8G8R8A8_UNORM;
        b.flags_override = -1;
        b.client_flags = FEED_BUILD_HOST_CREATES;
        b.mv_scale_x = b.mv_scale_y = 1;
        auto ack = host.build(b);
        if (!ack || !open(*ack)) { status("BuildFailed"); return; }
        status("Pending");
        verified = transport;
        ready = true;
        while (!stop && !failed && host.alive()) {
#ifdef RRXX_DIRECT_D3D12
            // A menu may have no depth for minutes. Warmup starts with the first valid pair.
            if (!submitted) deadline=GetTickCount64()+60000;
#endif
            if (!warm && GetTickCount64() >= deadline) { status("WarmupTimeout"); return; }
            if (WaitForSingleObject(wake,100) != WAIT_OBJECT_0) continue;
            if (stop) break;
            const auto frame = message;
#ifdef RRXX_DIRECT_D3D12
            if (frame.n==1) first=frame.tuning;
#endif
            if (rebuilding) {
                warm = false;
                startup = {};
                deadline = GetTickCount64()+60000;
            }
            if (!host.submit(frame)) break;
            submitted = frame.n;
            if (!warm) {
                HANDLE event = CreateEventW(nullptr,FALSE,FALSE,nullptr);
                if (!event) break;
                bool ok = SUCCEEDED(out->SetEventOnCompletion(frame.n,event));
                while (ok && !stop && !failed && GetTickCount64() < deadline &&
                       WaitForSingleObject(event,50) == WAIT_TIMEOUT) ok = host.alive();
                CloseHandle(event);
                if (!ok || !completed(frame.n,out->GetCompletedValue(),host.alive())) break;
                warm = startup.sample(std::chrono::steady_clock::now()-sent,verified);
                SetEvent(done);
            }
            // Only one packet can be outstanding. The render thread checks the GPU fence separately.
            if (frame.n == 2 || frame.n%300 == 0 || (!verified && frame.n%60 == 0)) {
#ifdef RRXX_DIRECT_D3D12
                if (!transport) {
                    std::ifstream file(dir/"OptiScaler.log");
                    std::string log{std::istreambuf_iterator<char>(file),{}};
                    bool ok=proof.check(log,choice.model,first,frame.n>1);
                    if (proof.truncated || (!ok && (verified || frame.n>=1200))) {
                        verified=false;
                        status("Unverified");
                        return;
                    }
                    verified=ok;
                }
#else
                if (!verified) {
                    std::ifstream f(dir/"OptiScaler.log");
                    std::string log{std::istreambuf_iterator<char>(f),{}};
                    verified = proven(log,choice.model);
                    if (!verified && frame.n >= 1200) { status("Unverified"); return; }
                }
#endif
                status(!verified || !delivered ? "Pending" : transport ? "Transport" : neural ? "DLSS5" : "DLAA");
            }
        }
        if (!stop) status("HostLost");
    }

#ifdef RRXX_DIRECT_D3D12
    void invalidate() {
        copies.reset();
        timeline.reset=true;
    }
    void miss() {
        invalidate();
        ++directRow().timeouts;
        ++misses;
        if (++strikes>=3) failed=true;
    }
    void evaluate(const DirectFrame& f,const RRXXTuning& tuning) {
        auto& t=timeline;
        if (t.pending) {
            if (WaitForSingleObject(done,0)!=WAIT_OBJECT_0) {
                if (GetTickCount64()-since>(warm ? 1000u : 60000u)) failed=true;
                return;
            }
            if (!completed(t.sequence,out->GetCompletedValue(),!failed)) { failed=true; return; }
            t.finish(f.serial,t.sequence,t.sequence,true,t.generation);
        }
        const bool valid=copies.prepareGuides(f,false);
        const bool active=warm && verified;
        const auto decision=guideDecision(active,valid,Clock::now()-f.start);
        if (decision==GuideDecision::Timeout) { miss(); return; }
        if (decision==GuideDecision::Reject) { ++directRow().invalid; t.reset=true; return; }
        ID3D12Resource* targets[]={textures[0].Get(),textures[1].Get(),textures[2].Get(),textures[3].Get()};
        const auto timely=[&]{return withinBudget(Clock::now()-f.start);};
        if (!t.begin(f.serial)) { invalidate(); return; }
        since=GetTickCount64();
        sent=f.start;
        if (!copies.submitInputs(f,targets,false) || FAILED(f.queue->Signal(in.Get(),t.sequence)) ||
            (active && FAILED(out->SetEventOnCompletion(t.sequence,done)))) { failed=true; return; }
        message={};
        message.n=t.sequence;
        message.tuning=tuning;
        message.reset=t.reset;
        if (t.reset) ++directRow().resets;
        SetEvent(wake);
        if (!active) return;
        auto remaining=f.start+std::chrono::milliseconds(12)-Clock::now();
        auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(remaining).count();
        if (WaitForSingleObject(done,ms>0 ? DWORD(ms) : 0)!=WAIT_OBJECT_0) { miss(); return; }
        if (!t.finish(f.serial,t.sequence,out->GetCompletedValue(),!failed,f.epoch)) { failed=true; return; }
        auto accept=[&] {
            Request now{};
            RRXXGetGraphicsRequest(2,&now);
            return now.mode==request.mode && now.nr==live.selected.nr &&
                !std::memcmp(&now.tuning,&tuning,sizeof(tuning)) &&
                completed(t.sequence,out->GetCompletedValue(),!failed && !stop) &&
                canCompose(f.serial,t.serial,directEpoch(),t.generation,verified,
                           acceptsDepth(f.depth.stamp,f.serial,f.epoch),timely());
        };
        if (!timely() || !copies.compose(f,textures[FEED_OUTPUT].Get(),accept)) { miss(); return; }
        strikes=0;
        ++delivered;
        RRXXRecordOutput(f.present,neural);
    }
    void process(const DirectFrame& f, const RRXXTuning& tuning) {
        if (!ready || failed) return;
        if (!transport) { evaluate(f,tuning); return; }
        if (compared >= 120) {
            static const bool trace=GetEnvironmentVariableW(L"RRXX_MOTION_TRACE",nullptr,0)!=0;
            if (trace) copies.prepareGuides(f,true);
            return;
        }
        auto& t=timeline;
        if (t.pending) {
            if (WaitForSingleObject(done,0) != WAIT_OBJECT_0) {
                if (GetTickCount64()-since > (warm ? 1000u : 60000u)) failed=true;
                return;
            }
            const auto returned=out->GetCompletedValue();
            const auto serial=t.serial;
            t.finish(f.serial,t.sequence,returned,!failed,t.generation);
            const bool match=completed(t.sequence,returned,!failed) && copies.copyOutput(f,textures[FEED_OUTPUT].Get());
            std::ofstream log(host.session/"transport.csv",std::ios::app);
            log << serial << ',' << t.sequence << ',' << returned << ',' << match << '\n';
            if (!match || !log) { reportValidation(); failed=true; return; }
            if (++compared == 120) { reportValidation(); return; }
        }
        ID3D12Resource* targets[]={textures[0].Get(),textures[1].Get(),textures[2].Get(),textures[3].Get()};
        if (!t.begin(f.serial)) return;
        since=GetTickCount64();
        sent=f.start;
        if (!copies.submitInputs(f,targets,true) || FAILED(f.queue->Signal(in.Get(),t.sequence)) ||
            (warm && FAILED(out->SetEventOnCompletion(t.sequence,done)))) { failed=true; return; }
        message={};
        message.n=t.sequence;
        message.tuning=tuning;
        message.reset=true;
        SetEvent(wake);
    }
#else
    void process(const FrameView& f, const RRXXTuning& tuning) {
        if (!ready || failed) return;
        auto& t = timeline;
        auto finish = [&] {
            return t.finish(f.serial,t.sequence,out->GetCompletedValue(),!failed);
        };
        if (t.pending) {
            if (WaitForSingleObject(done,0) != WAIT_OBJECT_0) {
                if (GetTickCount64()-since > (!warm ? 60000u : 1000u)) failed = true;
                return;
            }
            finish(); // previous frame, always discard
        }
        if (!t.begin(f.serial)) return;
        auto tex = [&](int i) { return resource{reinterpret_cast<uint64_t>(textures[i].Get())}; };
        auto copy = [&](resource source, U before, int i) {
            f.list->barrier(source,before,U::copy_source);
            f.list->copy_resource(source,tex(i));
            f.list->barrier(source,U::copy_source,before);
        };
        since = GetTickCount64();
        auto start = std::chrono::steady_clock::now();
        copy(f.color,U::render_target,FEED_COLOR);
        copy(f.depth,U::shader_resource,FEED_DEPTH);
        copy(f.motion,U::shader_resource,FEED_MV);
        f.queue->flush_immediate_command_list();
        auto queue = reinterpret_cast<ID3D12CommandQueue*>(f.queue->get_native());
        // Rebuilding an NGX profile can take several frames. Discard the transition output.
        rebuilding = rebuildProfile(message.tuning,tuning,neural);
        if (rebuilding) strikes = 0;
        bool warming = rebuilding || !warm;
        if (FAILED(queue->Signal(in.Get(),t.sequence)) ||
            (!warming && FAILED(out->SetEventOnCompletion(t.sequence,done)))) { failed = true; return; }
        sent = start;
        message = {};
        message.tuning = tuning;
        message.n = t.sequence;
        message.reset = t.reset || rebuilding;
        SetEvent(wake);
        if (warming) return;
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now()-start).count();
        if (WaitForSingleObject(done,elapsed < 12 ? DWORD(12-elapsed) : 0) != WAIT_OBJECT_0) {
            ++misses;
            if (++strikes >= 3) failed = true;
            return;
        }
        if (!finish()) { failed = true; return; }
        strikes = 0;
        if (!outputReady(transport,verified)) return;
        f.list->barrier(f.color,U::render_target,U::copy_dest);
        f.list->copy_resource(tex(FEED_OUTPUT),f.color);
        f.list->barrier(f.color,U::copy_dest,U::render_target);
        ++delivered;
#ifdef RRXX_GRAPHICS_TEST_MODES
        static auto record = reinterpret_cast<void(*)(uint64_t,bool)>(
            GetProcAddress(GetModuleHandleW(nullptr),"RRXXRecordOutput"));
        if (record && !transport) record(f.serial,neural);
#endif
    }
#endif
};

#ifndef RRXX_DIRECT_D3D12
static effect_runtime* active{};
#endif
static Session* current{};
static uint64_t last{};
static std::atomic<const char*> state{"Stock"};
extern "C" __declspec(dllexport) const char* RRXXTemporalStatus() {
    return state.load();
}
#ifdef RRXX_DIRECT_D3D12
static fs::path directSession;
static std::recursive_mutex directLock;
static std::atomic_uint64_t epoch{1};
uint64_t directEpoch() noexcept { return epoch; }

void configureDirect(fs::path session) { directSession=std::move(session); }

void retireDirect() noexcept {
    std::lock_guard guard(directLock);
    state="Stock";
    if (!current) return;
    if (!current->stop.exchange(true)) {
        ++epoch;
        current->invalidate();
        current->host.cancel();
        SetEvent(current->wake);
    }
    if (current->retired) {
        delete current;
        current=nullptr;
    }
}
void shutdownDirect() noexcept {
    Session* retiring{};
    {
        std::lock_guard guard(directLock);
        directSession.clear();
        retireDirect();
        retiring=current;
        current=nullptr;
    }
    delete retiring;
}
void reconcileDirect(const Request& request, bool sceneEligible) noexcept {
    std::lock_guard guard(directLock);
    state="Stock";
    const auto previous=live.effective();
    const bool changed=live.select(request) || rebuildProfile(previous.tuning,request.tuning,previous.nr);
    if (current && (changed || current->stop || current->failed || !sceneEligible)) {
        if (!changed && !current->stop && current->failed) {
            live.fail(current->neural);
            ++directRow().fallbacks;
        }
        retireDirect();
    }
}
void skipDirect() noexcept {
    std::lock_guard guard(directLock);
    Request request{};
    RRXXGetGraphicsRequest(2,&request);
    reconcileDirect(request,true);
    if (current) current->invalidate();
}
void processDirect(const DirectFrame& f) noexcept try {
    std::lock_guard guard(directLock);
    captureDepth(f);
    const auto request=live.effective();
    if (request.mode==Mode::Off || directSession.empty() || f.epoch!=epoch) return;
    if (current && (current->stop || current->dev.Get()!=f.device)) { retireDirect(); return; }
    if (!current) {
        current=new Session(directSession,f.device,request,f.width,f.height);
        current->timeline.generation=epoch;
    }
    const auto prior=current->delivered.load();
    current->process(f,request.tuning);
    if (current->ready) {
        directRow().helper=current->helperId;
        directRow().started=current->helperStarted;
    }
    if (current->delivered!=prior)
        state=current->neural ? "DLAA + DLSS 5 active" :
              live.selected.nr ? "DLAA only. DLSS 5 unavailable." : "DLAA active";
    else if (!current->ready) state="Stock | Starting helper. Changes queued.";
    else if (current->transport) state="Transport test";
    else if (!current->verified) state="Stock | Verifying output. Keep Temporal selected and wait for LIVE.";
    else if (!current->warm) state="Stock | Warming up. Wait for LIVE to compare.";
    else state="Stock (frame skipped)";
} catch (...) {
    retireDirect();
}
#else
// render_effects synchronously calls onEffects on this thread.
static std::recursive_mutex mutex;
extern "C" __declspec(dllexport) void RRXXBeforeOverlay(uint64_t frame, bool submitted) {
    std::lock_guard lock(mutex);
    if (frame <= last) return;
    if (submitted && active) {
        auto dev = active->get_device();
        auto back = active->get_current_back_buffer();
        resource_view view{};
        if (dev->create_resource_view(back,U::render_target,
                {format::b8g8r8a8_unorm,0,1,0,1},&view)) {
            auto queue = active->get_command_queue();
            active->render_effects(queue->get_immediate_command_list(),view,{});
            queue->flush_immediate_command_list();
            dev->destroy_resource_view(view);
        }
    }
    // Never feed the late, UI-bearing image, even if the scene split or effects failed.
    last = frame;
}
static fs::path sessionPath() {
    HMODULE self{};
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&active),&self);
    wchar_t path[32768]{};
    GetModuleFileNameW(self,path,32768);
    return fs::path(path).parent_path().parent_path();
}
void onEffects(effect_runtime* rt, command_list* list, resource_view rtv, resource_view) {
    std::unique_lock lock(mutex,std::try_to_lock);
    if (!lock || !rtv.handle || (active && rt != active)) return;
    auto dev = rt->get_device();
    if (dev->get_api() != device_api::d3d12) return;
    static auto read = reinterpret_cast<bool(*)(PresentInfoV1*)>(
        GetProcAddress(GetModuleHandleW(nullptr),"RRXXGetPresentInfo"));
    static auto settings = reinterpret_cast<bool(*)(uint32_t,Request*)>(
        GetProcAddress(GetModuleHandleW(nullptr),"RRXXGetGraphicsRequest"));
    PresentInfoV1 p{};
    auto back = dev->get_resource_from_view(rtv);
    auto desc = dev->get_resource_desc(back);
    Request req{};
    if (!read || !settings || !read(&p) || !settings(2,&req) || !req.tuning.valid() ||
        desc.texture.format != format::b8g8r8a8_unorm) return;
    // A dialog can already be open when a resized runtime first presents.
    const bool fits = eligible(p,desc.texture.width,desc.texture.height,0);
    if (!active) {
        if (!fits) {
            state = req.mode != Mode::Off ? "Match render size to output for DLAA." : "Stock";
            return;
        }
        reshade::log::message(reshade::log::level::info,"RRXX native D3D12 frame eligible");
        active = rt;
    }
    if (p.frame <= last) return;
    const bool changed = live.select(req);
    last = p.frame;
    // Retire before checking guides. Off and a switch to FSR must also stop the helper.
    if (current && (changed || current->stop || current->failed || !fits ||
                    current->w != p.width || current->h != p.height)) {
        if (!current->stop.exchange(true)) {
            if (!changed && current->failed) live.fail(current->neural);
            current->host.cancel();
            SetEvent(current->wake);
        }
        state = "Stock (switching)";
        if (!current->retired) return;
        rt->get_command_queue()->wait_idle();
        delete current;
        current = nullptr;
    }
    const auto requested = live.effective();
    if (requested.mode == Mode::Off) {
        state = live.disabled ? "Stock (helper unavailable)" : "Stock";
        return;
    }
    if (!fits) { state = "Match render size to output for DLAA."; return; }
    auto guide = [&](const char* name, format fmt) -> resource {
        auto var = rt->find_texture_variable("DLSS5_Feed.fx",name);
        resource_view view{},srgb{};
        if (var.handle) rt->get_texture_binding(var,&view,&srgb);
        if (!view.handle) return {};
        auto r = dev->get_resource_from_view(view);
        auto d = dev->get_resource_desc(r);
        if (d.texture.width != p.width || d.texture.height != p.height || d.texture.format != fmt) return {};
        return r;
    };
    auto depth = guide("DLSS5_Depth",format::r32_float);
    auto motion = guide("DLSS5_MV",format::r16g16_float);
    if (!depth.handle || !motion.handle) { state = "Stock (waiting for shaders)"; return; }
    try {
        if (!current) {
            auto device = reinterpret_cast<ID3D12Device*>(dev->get_native());
            current = new Session(sessionPath(),device,requested,p.width,p.height);
        }
        auto prior = current->delivered.load();
        current->process({rt->get_command_queue(),list,back,depth,motion,p.frame},requested.tuning);
        if (current->delivered != prior) {
            state = current->transport ? "Transport test" : current->neural ? "DLAA + DLSS 5 active" :
                    req.nr ? "DLAA only. DLSS 5 unavailable." : "DLAA active";
        } else if (!current->ready) {
            state = "Stock | Starting helper. Changes queued.";
        } else if (!current->verified) {
            state = "Stock | Verifying output. Keep Temporal selected and wait for LIVE.";
        } else if (!current->warm || !prior) {
            state = "Stock | Warming up. Wait for LIVE to compare.";
        } else {
            state = "Stock (frame skipped)";
        }
    } catch (...) {
        if (current) current->failed = true;
        live.disabled = true;
        state = "Stock (helper unavailable)";
    }
}

void destroy(effect_runtime* rt) {
    std::lock_guard lock(mutex);
    if (active != rt) return;
    if (current) rt->get_command_queue()->wait_idle();
    delete current;
    current = nullptr;
    active = nullptr;
    state = "Stock";
    live = {};
    last = 0;
}
#endif
}
