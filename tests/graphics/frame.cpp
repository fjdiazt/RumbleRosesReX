#include "frame.h"
#include <cassert>
#include <cstdlib>
using namespace rrxx::graphics;
static void test_return_identity() {
    assert(canCompose(20,20,2,2,true,true,true));
    assert(!canCompose(20,19,2,2,true,true,true));
    assert(!canCompose(20,20,2,1,true,true,true));
    assert(!canCompose(20,20,2,2,false,true,true));
    assert(!canCompose(20,20,2,2,true,false,true));
    assert(!canCompose(20,20,2,2,true,true,false));
    using namespace std::chrono_literals;
    assert(withinBudget(12ms) && !withinBudget(12ms + 1ns));
    assert(guideDecision(true,true,12ms)==GuideDecision::Send);
    assert(guideDecision(true,false,11ms)==GuideDecision::Reject);
    assert(guideDecision(false,true,13ms)==GuideDecision::Reject);
    assert(guideDecision(true,true,13ms)==GuideDecision::Timeout);
    assert(guideDecision(true,false,13ms)==GuideDecision::Timeout);
    LiveMode live;
    live.select({Mode::Dlaa,true,{}});
    live.fail(true); assert(!live.effective().nr && live.effective().mode==Mode::Dlaa);
    live.fail(false); assert(live.effective().mode==Mode::Off);
}
int main() {
    _set_abort_behavior(0,_WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    _set_error_mode(_OUT_TO_STDERR);
    test_return_identity();
    LiveMode live;
    Request aa{Mode::Dlaa,false}, nr{Mode::Dlaa,true};
    assert(!live.select({}) && live.effective().mode == Mode::Off);
    assert(live.select(aa) && !live.select(aa) && !live.effective().nr);
    assert(live.select(nr) && live.effective().nr);
    assert(nr.tuning.valid());
    nr.tuning.strength = 0;
    assert(!rebuildProfile({},nr.tuning,true));
    nr.tuning.scale = 75;
    assert(rebuildProfile({},nr.tuning,true) && !rebuildProfile({},nr.tuning,false));
    assert(!live.select(nr) && live.effective().tuning.scale == 75);
    assert(live.effective().tuning.strength == 0);
    auto bad = nr.tuning;
    bad.scale = 0;
    assert(!bad.valid());
    bad = nr.tuning;
    bad.preset = 9;
    assert(!bad.valid());
    bad = nr.tuning;
    bad.skin = 201;
    assert(!bad.valid());
    live.fail(true);
    assert(!live.select(nr) && !live.effective().nr && live.effective().mode == Mode::Dlaa);
    live.fail(false);
    assert(live.effective().mode == Mode::Off);
    assert(live.select({}) && live.select(nr) && live.effective().nr);
    assert(live.select(aa) && !live.effective().nr);
    assert(live.select({}) && live.effective().mode == Mode::Off);
    Warmup warm;
    for (int i=0; i<100; ++i) assert(!warm.sample(4,false));
    assert(!warm.sample(4,true));
    for (int ms : {2200, 61, 38, 28, 13, 8, 9}) assert(!warm.sample(ms));
    for (int i=0; i<10; ++i) if (warm.sample(10)) return 1;
    assert(!warm.sample(13));
    for (int i=0; i<29; ++i) assert(!warm.sample(10));
    assert(warm.sample(10));
    assert(warm.sample(24)); // timeouts now count towards the failure budget
    Timeline t;
    assert(t.begin(1) && t.reset);
    assert(!t.begin(2));
    assert(!t.finish(1,1,1,true)); // warmup
    assert(t.begin(3) && t.reset);
    assert(t.finish(3,2,2,true));
    assert(t.begin(4) && !t.reset);
    assert(!t.finish(5,3,3,true)); // late
    assert(t.begin(6) && t.reset);
    assert(!t.finish(6,4,UINT64_MAX,true));
    assert(!t.finish(6,4,4,false));
    assert(!t.finish(6,4,4,true));
    assert(t.begin(9) && t.reset);
    assert(!t.finish(9,5,5,true,2));
    assert(!t.delivered || t.delivered==1);
    assert(!proven("",Model::Fp16));
    const auto started = std::string("DLSSFeatureDx12::InitDLSS _CreateFeature result: NVSDK_NGX_Result_Success\n") +
        fp16Hash + "\nNR compatibility: CreateFeature(18) result=0x00000001\n";
    assert(!proven(started + "DLSS-NR GPU window: 25 samples,",Model::Fp16));
    assert(proven(started + "DLSS-NR GPU window: 256 samples,",Model::Fp16));
    const std::string log=started+tuningLine({})+"\nDLSS-NR GPU window: 256 samples,";
    ProfileProof original;
    assert(original.check(log,Model::Fp16,{},true));
    RRXXTuning changed;
    changed.style=1;
    ProfileProof rebuilt;
    assert(!rebuilt.check(log,Model::Fp16,changed,true));
    assert(!rebuilt.check(log+tuningLine(changed),Model::Fp16,changed,true));
    assert(!rebuilt.check(log+tuningLine(changed)+"\n"+log,Model::Fp16,changed,false));
    ProfileProof fresh;
    assert(fresh.check(started+tuningLine(changed)+"\nDLSS-NR GPU window: 256 samples,",Model::Fp16,changed,true));
    assert(!fresh.check("",Model::Fp16,changed,true));
    assert(!fresh.check(log,Model::Fp16,{},true)); // Truncation invalidates the session.
    ProfileProof preset;
    changed.preset=10;
    const auto oldCreation=started+tuningLine(changed)+"\nDLSS-NR GPU window: 256 samples,";
    assert(!preset.check(oldCreation,Model::Fp16,changed,true));
    if (preset.check(oldCreation+started,Model::Fp16,changed,true)) return 8;
    assert(preset.check(oldCreation+started+"DLSS-NR GPU window: 256 samples,",Model::Fp16,changed,true));
    Warmup samples;
    using namespace std::chrono_literals;
    for(int i=0;i<29;++i) assert(!samples.sample(12ms,true));
    assert(!samples.sample(12ms+1ns,true));
    for(int i=0;i<29;++i) assert(!samples.sample(12ms,true));
    assert(samples.sample(12ms,true));
    assert(!proven(started + "DLSS-NR GPU window: 256 samples,",Model::Signed));
    if (outputReady(false,false) || !outputReady(false,true) || !outputReady(true,false)) return 1;
    assert(!proven("DLSSFeatureDx12::InitDLSS _CreateFeature result: NVSDK_NGX_Result_Success",Model::Signed));
}
