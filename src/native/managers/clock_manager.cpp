#include "clock_manager.hpp"
#include "native/domains/rendering/text_system.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>

namespace hud {
namespace {
unsigned localMinuteOfDay() {
    SYSTEMTIME local{};
    GetLocalTime(&local);
    return unsigned(local.wHour)*60+local.wMinute;
}
}

ClockManager::ClockManager()=default;
ClockManager::~ClockManager()=default;

void ClockManager::beginPresentation() {
    for (auto& [_,entry]:wallClocks_) {
        entry.presented=false;
        entry.sampledThisPresentation=false;
    }
}

void ClockManager::refreshWallMinute(ObjectId target,std::int32_t updateMs) {
    auto& entry=wallClocks_[target];
    const auto now=std::chrono::steady_clock::now();
    const bool policyChanged=entry.sampled && entry.updateMs!=updateMs;
    if (!entry.sampledThisPresentation &&
        (!entry.sampled || policyChanged || (updateMs>0 && now>=entry.nextDue))) {
        entry.minute=localMinuteOfDay();
        entry.updateMs=updateMs;
        entry.sampled=true;
        entry.nextDue=updateMs>0?
            now+driver_.objectInterval(updateMs):
            std::chrono::steady_clock::time_point::max();
    }
    entry.sampledThisPresentation=true;
    wallMinute_=entry.minute;
}

void ClockManager::markPresented(ObjectId target) {
    if (auto found=wallClocks_.find(target);found!=wallClocks_.end()) found->second.presented=true;
}

void ClockManager::endPresentation(bool discardInactive) {
    std::erase_if(wallClocks_,[](const auto& entry) { return !entry.second.presented; });
    if (discardInactive) {
        std::erase_if(textLayouts_,[&](const auto& entry) { return !wallClocks_.contains(entry.first); });
        std::erase_if(clockRasters_,[](const auto& entry) { return entry.second.image.expired(); });
    }
}

void ClockManager::invalidateWallClock() {
    for (auto& [_,entry]:wallClocks_) entry.sampled=false;
}

bool ClockManager::refreshObject(SceneObject& object,std::chrono::steady_clock::time_point now) {
    wallClocks_.erase(object.id);
    textLayouts_.erase(object.id);
    setDirty_=true;
    if (!object.componentEnabled(ComponentType::Image) || !object.basic.image ||
        !object.basic.image->animation || !object.image() ||
        !object.image()->animated()) return false;
    auto& animation=*object.basic.image->animation;
    const bool wasActive=animation.clockActive;
    animation.clockActive=true;
    const bool changed=animation.advanceTo(now,*object.image());
    animation.clockActive=wasActive;
    animation.updated=now;
    return changed;
}

bool ClockManager::sampleDueWallClocks(std::chrono::steady_clock::time_point now) {
    std::optional<unsigned> sampledMinute;
    bool changed=false;
    for (auto& [_,entry]:wallClocks_) {
        if (!entry.presented || entry.updateMs<=0 || !entry.sampled || now<entry.nextDue) continue;
        if (!sampledMinute) sampledMinute=localMinuteOfDay();
        changed=changed || entry.minute!=*sampledMinute;
        entry.minute=*sampledMinute;
        // A delayed wake evaluates once and schedules from this sample. It
        // never replays missed ticks or starts a catch-up loop.
        const auto step=driver_.objectInterval(entry.updateMs);
        entry.nextDue=now+step;
    }
    return changed;
}

std::shared_ptr<const PreparedText> ClockManager::clockTextLayout(ObjectId target,const TextComponent& base,
    bool use24Hour,bool showAmPm,double width,double height,bool fixedSize) {
    const auto cached=textLayouts_.find(target);
    if (cached!=textLayouts_.end() && cached->second.minute==wallMinute_ &&
        cached->second.use24Hour==use24Hour && cached->second.showAmPm==showAmPm &&
        cached->second.width==width && cached->second.height==height &&
        cached->second.fixedSize==fixedSize && cached->second.base==base)
        return cached->second.prepared;
    auto display=base;
    const auto hour=wallMinute_/60;
    const auto twoDigits=[](unsigned value) {
        auto result=std::to_wstring(value);
        if (value<10) result.insert(result.begin(),L'0');
        return result;
    };
    if (use24Hour) display.content=twoDigits(hour);
    else {
        display.content.clear();
        if (showAmPm) display.content=hour<12?L"오전 ":L"오후 ";
        display.content+=twoDigits(hour%12?hour%12:12);
    }
    display.content+=L":";
    display.content+=twoDigits(wallMinute_%60);
    if (fixedSize) { display.sizeMode=TextSizeMode::Fixed;display.width=width;display.height=height; }
    std::shared_ptr<const PreparedText> prepared;
    std::wstring error;
    auto code=TextSystem::prepareText(display,prepared,error);
    if (FAILED(code) && code!=E_OUTOFMEMORY && !display.font.path.empty()) {
        display.font=TextFont{};
        code=TextSystem::prepareText(display,prepared,error);
    }
    if (FAILED(code)) prepared.reset();
    textLayouts_.insert_or_assign(target,ClockTextLayout{base,use24Hour,showAmPm,fixedSize,
        wallMinute_,width,height,prepared});
    return prepared;
}

std::shared_ptr<const DecodedImage> ClockManager::displayRaster(std::shared_ptr<const DecodedImage> source,bool rotating,unsigned gridSize) {
    if (!source || (gridSize!=16 && gridSize!=64) || !source->atlas.empty() || !source->width || !source->height ||
        source->stride<std::size_t(source->width)*4 ||
        source->pixels.size()<std::size_t(source->stride)*source->height) return source;
    std::erase_if(clockRasters_,[](const auto& entry) {
        return entry.second.source.expired() || entry.second.image.expired();
    });
    const auto key=std::tuple{source.get(),rotating,gridSize,rotating?wallMinute_:0u};
    auto& entry=clockRasters_[key];
    const auto cached=entry.image.lock();
    if (cached && (!rotating || entry.minute==wallMinute_)) return cached;
    const auto side=gridSize;
    auto output=std::make_shared<DecodedImage>();
    output->width=side;output->height=side;output->stride=side*4;
    output->pixels.resize(side*side*4);
    const auto angle=rotating?2*std::numbers::pi*double((wallMinute_+720)%1440)/1440.0:0.0;
    const auto cosine=std::cos(angle),sine=std::sin(angle);
    for (unsigned y=0;y<side;++y) for (unsigned x=0;x<side;++x) {
        const auto cx=double(x)+0.5-side/2.0,cy=double(y)+0.5-side/2.0;
        // Inverse-map each fixed output cell; positive angle turns clockwise in screen coordinates.
        const auto sx=cosine*cx+sine*cy+side/2.0;
        const auto sy=-sine*cx+cosine*cy+side/2.0;
        if (sx<0 || sx>=side || sy<0 || sy>=side) continue;
        const auto sourceX=std::min(source->width-1,unsigned(sx*source->width/side));
        const auto sourceY=std::min(source->height-1,unsigned(sy*source->height/side));
        std::memcpy(output->pixels.data()+(y*side+x)*4,
            source->pixels.data()+std::size_t(sourceY)*source->stride+std::size_t(sourceX)*4,4);
    }
    if (cached && cached->pixels==output->pixels) {
        entry.minute=wallMinute_;
        return cached;
    }
    entry.source=source;entry.image=output;entry.minute=wallMinute_;
    return output;
}

bool ClockManager::advanceAnimations(std::span<SceneObject> objects,const ObjectGraph& graph,
    SceneCache& cache,const Screen& screen,bool includeOffscreen,bool changed) {
    const auto now=std::chrono::steady_clock::now();
    const auto& targets=includeOffscreen?cache.animatedActive(objects,graph,screen):running_;
    bool evaluated=false;
    for (auto index:targets) {
        if (!objects[index].componentEnabled(ComponentType::Image) || objects[index].object.updateMs<0) continue;
        auto& visual=*objects[index].basic.image;
        const auto step=driver_.objectInterval(objects[index].object.updateMs);
        if (!includeOffscreen && now<visual.animation->updated+step) continue;
        evaluated=true;
        changed=visual.animation->advanceTo(now,*visual.image) || changed;
    }
    // A later image-install timestamp can move a previously armed GIF deadline
    // forward without changing the visible set. Rebuild once at that old due.
    if (evaluated || (nextGifDue_ && now>=*nextGifDue_)) {
        std::erase_if(running_,[&](auto index) { return !objects[index].componentEnabled(ComponentType::Image) ||
            !objects[index].basic.image || !objects[index].basic.image->playing(); });
        setDirty_=true;
    }
    return changed;
}

void ClockManager::timerFired(WPARAM generation,std::chrono::steady_clock::time_point now) {
    driver_.consumed(generation);
    lastTimerWake_=now;
    if (nextPresentationDue_) *nextPresentationDue_=now+driver_.frameInterval();
}

void ClockManager::configure(unsigned fps,bool active) {
    driver_.setFps(fps);
    if (!active) {
        nextPresentationDue_.reset();
        lastTimerWake_.reset();
        driver_.scheduleAt(std::nullopt);
    }
    setDirty_=true;
}

void ClockManager::synchronizeDriver(bool closing,bool presentationAnimating,
    std::optional<std::chrono::steady_clock::time_point> externalDue,
    std::optional<std::chrono::steady_clock::time_point> presentationStartedAt) {
    if (closing) {
        nextPresentationDue_.reset();lastTimerWake_.reset();driver_.scheduleAt(std::nullopt);return;
    }
    const auto now=std::chrono::steady_clock::now();
    if (presentationAnimating) {
        // Scene preparation can overlap the first sample interval. Existing
        // presentation deadlines and the shared timer budget still take precedence.
        if (!nextPresentationDue_)
            nextPresentationDue_=std::min(presentationStartedAt.value_or(now),now)+driver_.frameInterval();
    } else nextPresentationDue_.reset();
    auto next=nextPresentationDue_;
    const auto consider=[&](std::optional<std::chrono::steady_clock::time_point> due) {
        if (due && (!next || *due<*next)) next=due;
    };
    consider(nextGifDue_);
    consider(externalDue);
    for (const auto& [_,entry]:wallClocks_) if (entry.presented && entry.updateMs>0)
        consider(entry.nextDue);
    // GIF, bar, clock and presentation deadlines share one frame budget.
    // Scheduling may defer a due source until the next frame, but no source
    // can cause a second timer wake inside the previous frame interval.
    if (next && lastTimerWake_) next=std::max(*next,*lastTimerWake_+driver_.frameInterval());
    driver_.scheduleAt(next);
}

}
