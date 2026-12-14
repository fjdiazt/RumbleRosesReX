#pragma once
// Included only by the native renderer under its VideoMutex.
#include "graphics/direct.h"
#include "gpu/frame.h"
#include <plume_d3d12.h>
#include <fstream>

namespace bd::gpu {
struct SceneTrace {
    GuestTexture* color{};
    GuestTexture* depth{};
    GuestTexture* cleared{};
    std::unique_ptr<plume::RenderTexture> saved;
    bool snapshot{};
    unsigned writes{};
    int comparison{};
    bool mixed{};
    uint64_t serial{};
    bool tracing=GetEnvironmentVariableW(L"RRXX_DEPTH_TRACE",nullptr,0)!=0;
    std::ofstream events;

    void sync() {
        const auto now=rrxx::graphics::sceneSerial();
        if (serial==now) return;
        serial=now;
        color=depth=cleared=nullptr;
        snapshot=false;
        writes=0;
        comparison=0;
        mixed=false;
    }
    bool sample() const { return tracing && serial%60==0; }
    void event(const char* name, GuestTexture* rt, GuestTexture* ds, float value=0) {
        sync();
        if (!sample()) return;
        if (!events.is_open()) events.open("depth-events.txt");
        events << serial << ' ' << name << ' ' << rt << ' ' << ds << ' ' << value;
        if (ds && ds->texture) {
            auto* t=static_cast<plume::D3D12Texture*>(ds->texture);
            auto d=t->d3d->GetDesc();
            events << ' ' << t->d3d << ' ' << d.Width << 'x' << d.Height << " fmt=" << int(d.Format)
                   << " view=" << int(ds->format) << " samples=" << d.SampleDesc.Count;
        }
        events << '\n';
    }
    void beforeDraw(VideoState& s) {
        sync();
        if (snapshot || !depth || mixed || !writes || depth!=cleared || depth!=s.bound_fb_ds ||
            color!=s.bound_fb_rt || !s.pipelineState.zEnable || !s.pipelineState.zWriteEnable ||
            s.pipelineState.zFunc!=plume::RenderComparisonFunction::ALWAYS ||
            depth->layout!=plume::RenderTextureLayout::DEPTH_WRITE ||
            depth->sampleCount!=plume::RenderSampleCount::COUNT_1 ||
            depth->format!=plume::RenderFormat::D24_UNORM_S8_UINT ||
            !rrxx::graphics::directRequested()) return;
        auto* fb=GetFramebuffer(s,color,depth);
        if (!fb) return;
        if (!saved) {
            plume::RenderTextureDesc desc{};
            desc.dimension=plume::RenderTextureDimension::TEXTURE_2D;
            desc.width=2560;
            desc.height=1440;
            desc.depth=desc.mipLevels=desc.arraySize=1;
            desc.multisampling.sampleCount=plume::RenderSampleCount::COUNT_1;
            desc.committed=true;
            desc.format=depth->format;
            desc.flags=plume::RenderTextureFlag::DEPTH_TARGET;
            saved=s.device->createTexture(desc);
            if (!saved || !static_cast<plume::D3D12Texture*>(saved.get())->d3d) {
                saved.reset();
                return;
            }
        }
        // The first unconditional depth write paints HUD rectangles over scene geometry.
        using namespace plume;
        auto* list=s.command_list;
        list->setFramebuffer(nullptr);
        RenderTextureBarrier pre[]={{depth->texture,RenderTextureLayout::COPY_SOURCE},
                                    {saved.get(),RenderTextureLayout::COPY_DEST}};
        list->barriers(RenderBarrierStage::COPY,pre,2);
        list->copyTexture(saved.get(),depth->texture);
        RenderTextureBarrier post[]={{depth->texture,RenderTextureLayout::DEPTH_WRITE},
                                     {saved.get(),RenderTextureLayout::COPY_SOURCE}};
        list->barriers(RenderBarrierStage::GRAPHICS,post,2);
        list->setFramebuffer(fb);
        snapshot=true;
        event("snapshot",color,depth);
    }
    void draw(VideoState& s) {
        sync();
        auto* ds=s.bound_fb_ds;
        auto* rt=s.bound_fb_rt;
        if (!ds || !rt || !s.pipelineState.zEnable || !s.pipelineState.zWriteEnable) return;
        const auto func=int(s.pipelineState.zFunc);
        if (sample() && (depth!=ds || color!=rt || comparison!=func)) {
            event("write",rt,ds,float(func));
            events << serial << " viewport " << s.viewport.x << ' ' << s.viewport.y << ' '
                   << s.viewport.width << ' ' << s.viewport.height << '\n';
        }
        if (rt->width!=2560 || rt->height!=1440 || ds->width!=2560 || ds->height!=1440) return;
        if (snapshot && depth==ds && color==rt && s.pipelineState.zFunc==plume::RenderComparisonFunction::ALWAYS) return;
        if (snapshot) mixed=true;
        if (depth && (depth!=ds || color!=rt)) mixed=true;
        if (s.viewport.x!=0 || s.viewport.y!=0 || s.viewport.width!=2560 || s.viewport.height!=1440 ||
            s.pipelineState.zFunc!=plume::RenderComparisonFunction::LESS_EQUAL) mixed=true;
        depth=ds;
        color=rt;
        comparison=func;
        ++writes;
    }
    void clear(GuestTexture* rt,GuestTexture* ds,float z,bool full) {
        event("clear",rt,ds,z);
        if (ds->width==2560 && ds->height==1440) {
            cleared=full && z==1.0f ? ds : nullptr;
            snapshot=false;
            mixed=false;
        }
        if (ds==depth) { depth=nullptr; writes=0; }
    }
    void detach(GuestTexture* dead) {
        sync();
        if (dead==cleared) cleared=nullptr;
        if (dead==depth || dead==color) {
            event("destroy",color,depth);
            color=depth=nullptr;
            writes=0;
        }
    }
    rrxx::graphics::DepthCandidate present(VideoState& s,GuestTexture* rt) {
        event("present",rt,s.scene_depth,float(writes));
        if (sample()) {
            event("candidate",color,depth,float(comparison));
            events.flush();
        }
        if (!depth || !depth->texture || !writes) return {};
        auto* tex=static_cast<plume::D3D12Texture*>(snapshot ? saved.get() : depth->texture);
        auto d=tex->d3d->GetDesc();
        return {tex->d3d,snapshot ? D3D12_RESOURCE_STATE_COPY_SOURCE : D3D12_RESOURCE_STATE_DEPTH_WRITE,d.Format,
                {serial,rrxx::graphics::directEpoch(),UINT(d.Width),d.Height,d.SampleDesc.Count,
                 !mixed && color==rt && cleared==depth && depth==s.scene_depth,
                 d.Format==DXGI_FORMAT_R24G8_TYPELESS && depth->format==plume::RenderFormat::D24_UNORM_S8_UINT,
                 false},false};
    }
};
inline SceneTrace sceneTrace;
}
