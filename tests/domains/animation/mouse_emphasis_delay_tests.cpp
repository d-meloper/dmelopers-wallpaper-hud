#include "native/domains/animation/object_animation_effect.hpp"
#include "native/hover_feedback_json.hpp"
#include <chrono>
#include <cmath>
#include <iostream>

namespace {
using namespace hud;
using Clock=ObjectAnimationEffect::Clock;
int checks{},failures{};
Clock::time_point at(double ms) {
    return Clock::time_point{}+std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double,std::milli>(ms));
}
void check(bool ok,const char* message) {++checks;if (!ok) {++failures;std::cerr<<message<<'\n';}}
bool close(double a,double b) {return std::abs(a-b)<1e-8;}
struct Fixture {
    HoverFeedbackComponent feedback;
    ObjectAnimationEffect effect;
    Object base;
    Fixture() {
        feedback.scaleEnabled=false;feedback.outlineEnabled=false;
        effect.reset(1);effect.configure(0,nullptr,1,at(0),&feedback);effect.setBase(0,base);
    }
    double scale(double ms) {
        effect.advance(0,at(ms));return effect.transform(0,base,ObjectAnimationEffect::SampleMode::Current).scale;
    }
};
void delayedHold() {
    Fixture f;f.effect.pointerDown(0,at(0));
    check(close(f.scale(0),1),"Down initially keeps the current size");
    check(close(f.scale(99),1),"Down remains unchanged throughout the 100ms entry delay");
    check(close(f.scale(100),1),"Down starts from the current size at the delay boundary");
    const auto middle=f.scale(140);
    check(middle>.85 && middle<1,"Down animates during the existing 80ms duration after the delay");
    check(close(f.scale(180),.85),"Down reaches 0.85 after 100ms delay plus 80ms animation");
    check(close(f.scale(1000),.85),"held Down stays pressed without a repeat");
}
void shortClick() {
    Fixture f;f.effect.pointerDown(0,at(0));
    check(close(f.scale(49),1),"short click never enters the Down scale");
    f.effect.pointerUp(0,at(50),true);
    check(close(f.scale(50),1),"Up starts from the unchanged size during delayed Down");
    const auto releaseMiddle=f.scale(80);
    check(releaseMiddle>1 && releaseMiddle<1.1,"short-click Up runs its own expansion immediately");
    check(close(f.scale(110),1.1),"Up still reaches 1.1 in 60ms");
    check(close(f.scale(310),1),"Up still returns to identity in 200ms");
    check(close(f.scale(1000),1) && !f.effect.running(0),"no delayed Down fires after Up has finished");
}
void cancelDuringDelay() {
    Fixture f;f.effect.pointerDown(0,at(0));f.effect.pointerUp(0,at(50),false);
    check(close(f.scale(50),1),"cancelled pending Down returns immediately from identity");
    check(!f.effect.mouseFeedbackActive(0),"cancel retires the pending Down channel");
    check(close(f.scale(180),1) && close(f.scale(1000),1) && !f.effect.running(0),"cancelled delayed Down never resumes later");
    Fixture closed;closed.effect.pointerDown(0,at(0));closed.effect.close(0,false,at(50));
    check(close(closed.scale(180),1) && !closed.effect.mouseFeedbackActive(0),"closing the object cancels its pending Down");
    Fixture frozen;frozen.effect.pointerDown(0,at(0));frozen.effect.freeze(0,false,at(50));
    check(close(frozen.scale(180),1) && !frozen.effect.mouseFeedbackActive(0),"freezing the object cancels its pending Down");
}
void unchangedSynchronization() {
    Fixture f;f.effect.pointerDown(0,at(0));
    f.effect.configure(0,nullptr,1,at(75),&f.feedback);
    check(close(f.scale(99),1) && close(f.scale(180),.85),"unchanged configuration does not restart the entry delay");
    f.effect.pointerUp(0,at(180),true);
    check(close(f.scale(240),1.1) && close(f.scale(440),1),"a held click preserves the existing Up peak and return timing");
}
void explicitDelayAndCodec() {
    auto custom=readHoverFeedbackJson({{"press",{{"delayMs",0}}}},HoverFeedbackComponent{});
    check(custom.press.delayMs==0,"an explicit custom zero delay remains valid");
    bool missingFieldsRejected=false;
    try { (void)readHoverFeedbackJson({{"scaleEnabled",true}}); }
    catch (HRESULT code) { missingFieldsRejected=code==E_INVALIDARG; }
    check(missingFieldsRejected,"stored feedback requires the current press and click fields");
    const auto decoded=readHoverFeedbackJson(hoverFeedbackJson(HoverFeedbackComponent{}));
    check(decoded.press.delayMs==100 && decoded.press.durationMs==80 && decoded.pressScale==.85,
        "the native mouse-emphasis JSON adapter preserves the new delay and existing Down settings");
}
}
int main() {
    delayedHold();shortClick();cancelDuringDelay();unchangedSynchronization();explicitDelayAndCodec();
    std::cout<<checks<<" checks, "<<failures<<" failures\n";return failures?1:0;
}
