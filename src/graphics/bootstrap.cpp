#include "bootstrap.h"
#ifdef RRXX_DIRECT_D3D12
#include "direct.h"
#include <d3d12sdklayers.h>
#endif
#include "qualified.h"
#include <windows.h>
#include <fstream>
#include <mutex>

namespace rrxx::graphics {
namespace fs = std::filesystem;
static std::mutex mutex;
static PresentInfoV1 info{};
static Request settings;
static bool loadedClient{};

#ifndef RRXX_DIRECT_D3D12
void beforeOverlay(uint32_t width, uint32_t height, bool (*submitScene)()) {
    if (!loadedClient) return;
    uint64_t frame;
    {
        std::lock_guard guard(mutex);
        static uint64_t lastOverlay{};
        if (settings.mode == Mode::Off || !eligible(info,width,height,lastOverlay)) return;
        lastOverlay = frame = info.frame;
    }
    auto addon = GetModuleHandleW(L"rrxx_graphics.addon64");
    auto render = addon ? reinterpret_cast<void(*)(uint64_t,bool)>(
        GetProcAddress(addon,"RRXXBeforeOverlay")) : nullptr;
    if (render) render(frame,submitScene());
}
#else
extern "C" __declspec(dllexport) const char RRXX_DIRECT_D3D12_V1[] = "1";
// Renderer mutex serializes draws, present and abandonment.
static uint64_t scene=1;
static std::atomic_bool requested{};
struct DirectLog {
    uint64_t magic,pid,started,luid,width,height,hz,count;
    DirectRow rows[16384];
};
static DirectLog* directLog;
static DirectRow* row;
DirectRow& directRow() noexcept {
    static DirectRow sink{};
    return row ? *row : sink;
}
bool directRequested() noexcept { return requested.load(std::memory_order_relaxed); }
uint64_t sceneSerial() noexcept { return scene; }
void abandonScene() noexcept { ++scene; skipDirect(); }
bool beginDirect(DirectFrame& f, bool aligned) noexcept {
    if (row) {
        auto luid=f.device->GetAdapterLuid();
        std::memcpy(&directLog->luid,&luid,sizeof(luid));
        directLog->width=f.width;
        directLog->height=f.height;
        row->epoch=directEpoch();
    }
    static uint64_t last{};
    Request req;
    PresentInfoV1 p;
    {
        std::lock_guard guard(mutex);
        req = settings;
        p = info;
    }
    const bool fits = aligned && shouldSplit(p,f.width,f.height,last,loadedClient);
    reconcileDirect(req,fits);
    if (!fits || req.mode == Mode::Off || !req.tuning.valid()) return false;
    f.present = last = p.frame;
    f.serial = scene-1;
    f.epoch = directEpoch();
    f.start = Clock::now();
    return true;
}
#endif

void updateRequest(Request request) {
    std::lock_guard guard(mutex);
    settings = request;
#ifdef RRXX_DIRECT_D3D12
    requested = request.mode!=Mode::Off;
#endif
}

#ifdef RRXX_GRAPHICS_TEST_MODES
// One renderer thread. A mapped file survives the game's hard exit without per-frame I/O.
struct Capture {
    int64_t count, hz, pid;
    struct { int64_t tick, output; } frames[16384];
};
static Capture* capture;
template<class T> static T* mapCapture(const wchar_t* name) {
    HANDLE file = CreateFileW(name,GENERIC_READ|GENERIC_WRITE,0,nullptr,
                              CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (file==INVALID_HANDLE_VALUE) return nullptr;
    HANDLE map = CreateFileMappingW(file,nullptr,PAGE_READWRITE,0,sizeof(T),nullptr);
    CloseHandle(file);
    if (!map) return nullptr;
    auto data = static_cast<T*>(MapViewOfFile(map,FILE_MAP_WRITE,0,0,0));
    CloseHandle(map);
    return data;
}
static Capture* openCapture() {
    wchar_t enabled[2]{};
    if (GetEnvironmentVariableW(L"RRXX_TIMING",enabled,2)!=1 || enabled[0]!=L'1') return nullptr;
    auto data=mapCapture<Capture>(L"rrxx-intervals.bin");
    if (data) {
        LARGE_INTEGER hz;
        QueryPerformanceFrequency(&hz);
        data->hz = hz.QuadPart;
        data->pid = GetCurrentProcessId();
#ifdef RRXX_DIRECT_D3D12
        static_assert(sizeof(DirectRow)==96);
        directLog=mapCapture<DirectLog>(L"rrxx-direct.bin");
        if (directLog) {
            FILETIME start{},exit{},kernel{},user{};
            GetProcessTimes(GetCurrentProcess(),&start,&exit,&kernel,&user);
            directLog->magic=0x5252585844495231;
            directLog->pid=data->pid;
            directLog->hz=data->hz;
            std::memcpy(&directLog->started,&start,sizeof(start));
        }
#endif
    }
    return data;
}
extern "C" __declspec(dllexport) void RRXXRecordOutput(uint64_t frame, bool nr) {
#ifdef RRXX_DIRECT_D3D12
    if (row && frame==directLog->count) {
        row->provider=1;
        row->motion=2;
        ++row->delivered;
    }
#endif
    if (capture && frame && frame <= std::size(capture->frames))
        capture->frames[frame-1].output = nr ? 2 : 1;
}
#endif

extern "C" void RRXXRecordPresent(unsigned w, unsigned h, unsigned fw, unsigned fh, bool fsr) {
#ifdef RRXX_GRAPHICS_TEST_MODES
    static const auto data = capture = openCapture();
#ifdef RRXX_DIRECT_D3D12
    row=nullptr;
#endif
    if (data && data->count < std::size(data->frames)) {
        LARGE_INTEGER tick;
        QueryPerformanceCounter(&tick);
        data->frames[data->count++].tick = tick.QuadPart;
#ifdef RRXX_DIRECT_D3D12
        if (directLog) {
            row=&directLog->rows[directLog->count++];
            if (directLog->count>1) *row=row[-1];
            row->tick=tick.QuadPart;
            row->serial=scene;
            row->helper=row->started=row->provider=row->motion=0;
        }
#endif
    }
#endif
#ifdef RRXX_DIRECT_D3D12
    ++scene;
#else
    if (!loadedClient) return;
#endif
    std::lock_guard guard(mutex);
    info = {info.frame + 1, w,h,fw,fh,fsr};
}
extern "C" __declspec(dllexport) bool RRXXGetPresentInfo(PresentInfoV1* out) {
    if (!out) return false;
    std::lock_guard guard(mutex);
    *out = info;
    return info.frame != 0;
}
extern "C" __declspec(dllexport) bool RRXXGetGraphicsRequest(uint32_t version, Request* out) {
    if (version != 2 || !out) return false;
    std::lock_guard guard(mutex);
    *out = settings;
    return true;
}

extern "C" __declspec(dllexport) const char RRXX_GRAPHICS_V1[] = "1";
#ifdef RRXX_GRAPHICS_TEST_MODES
extern "C" __declspec(dllexport) const char RRXX_GRAPHICS_TEST_ONLY[] = "test";
#endif

bool startClient(const fs::path& root, Request request, bool native) noexcept try {
    if (!allowClient || !native || !root.is_absolute()) return false;
    auto game = root.parent_path() / "game";
    for (auto name : {"ReShade.ini","ReShade64.dll","dxgi.dll","d3d12.dll"})
        if (fs::exists(game / name)) return false;
    constexpr auto key = L"RESHADE_BASE_PATH_OVERRIDE";
    if (GetEnvironmentVariableW(key,nullptr,0) || GetModuleHandleW(L"ReShade64.dll")) return false;
    // Hold until process exit so setup cannot change files during host startup.
    auto lock = CreateFileW((root/".lock").c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
    if (lock == INVALID_HANDLE_VALUE) return false;
    std::string expected;
    std::ifstream(root/"game.sha256") >> expected;
    if (expected.size()!=64 || expected!=digest(game/"rumble_roses_xx.exe") || !inspect(root,clientLayout).base) {
        CloseHandle(lock);
        return false;
    }
    auto src = root / "client";
    auto session = root / "sessions" / (std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()));
    fs::create_directories(session);
#ifdef RRXX_DIRECT_D3D12
    if (fs::exists(root/"validation.flag")) {
        Microsoft::WRL::ComPtr<ID3D12Debug> debug;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) debug->EnableDebugLayer();
    }
    configureDirect(session);
    updateRequest(request);
    loadedClient = true;
    return true;
#else
    auto dir = session / "client";
    fs::copy(src,dir,fs::copy_options::recursive);
    std::ifstream in(dir/"ReShade.ini");
    std::string ini{std::istreambuf_iterator<char>(in),{}};
    in.close();
    auto path = dir.u8string();
    std::string base(path.begin(), path.end());
    for (size_t pos = 0; (pos = ini.find("@DLSS5@",pos)) != std::string::npos; pos += base.size())
        ini.replace(pos,7,base);
    if (!(std::ofstream(dir/"ReShade.ini",std::ios::binary) << ini)) return false;
    updateRequest(request);
    const auto dll = dir / "ReShade64.dll";
    if (!SetEnvironmentVariableW(key,dir.c_str())) return false;
    auto loaded = LoadLibraryExW(dll.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    SetEnvironmentVariableW(key,nullptr);
    if (!loaded) { updateRequest({}); CloseHandle(lock); }
    loadedClient = loaded != nullptr;
    return loadedClient;
#endif
} catch (...) { return false; }
}
