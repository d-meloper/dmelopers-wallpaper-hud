#include "native/indicator_bar_controller.hpp"
#include "native/indicator_bar_presentation.hpp"

#include <cmath>
#include <iostream>
#include <vector>

namespace {
struct CountingSampler {
    int sharedCalls{},diskCalls{};
    hud::SystemResourceSnapshot sampleShared() {
        ++sharedCalls;
        hud::SystemResourceSnapshot result;
        result.cpu.usage=0.2;
        result.gpu.usage=0.3;
        result.ram.usage=0.4;
        result.battery.usage=0.5;
        return result;
    }
    hud::SystemResourceReading sampleDisk(std::wstring_view drive) {
        ++diskCalls;
        return {drive.empty()?0.6:drive==L"C:"?0.7:0.8};
    }
    hud::SystemResourceSnapshot sample(std::wstring_view drive) {
        auto result=sampleShared();
        result.disk=sampleDisk(drive);
        return result;
    }
};
bool same(const hud::SystemResourceSnapshot& a,const hud::SystemResourceSnapshot& b) {
    return a.cpu.usage==b.cpu.usage && a.gpu.usage==b.gpu.usage &&
        a.ram.usage==b.ram.usage && a.disk.usage==b.disk.usage &&
        a.battery.usage==b.battery.usage;
}
}

int main() {
    const std::set<std::wstring> drives{L"",L"C:",L"D:"};
    CountingSampler before;
    std::map<std::wstring,hud::SystemResourceSnapshot> old;
    for (const auto& drive:drives) old.emplace(drive,before.sample(drive));
    CountingSampler after;
    const hud::IndicatorBarSampleRequest all{true,drives,drives};
    const auto current=hud::sampleIndicatorBarResources(after,all);
    if (before.sharedCalls!=3 || before.diskCalls!=3 ||
        after.sharedCalls!=1 || after.diskCalls!=3 || current.size()!=old.size()) return 1;
    for (const auto& [drive,snapshot]:old) if (!same(snapshot,current.at(drive))) return 2;
    const auto empty=hud::sampleIndicatorBarResources(after,{});
    if (!empty.empty() || after.sharedCalls!=1 || after.diskCalls!=3) return 3;
    CountingSampler diskOnly;
    const hud::IndicatorBarSampleRequest disks{false,{L"C:",L"D:"},{L"C:",L"D:"}};
    const auto diskValues=hud::sampleIndicatorBarResources(diskOnly,disks);
    if (diskOnly.sharedCalls!=0 || diskOnly.diskCalls!=2 || diskValues.size()!=2 ||
        diskValues.at(L"C:").disk.usage!=0.7 || diskValues.at(L"D:").disk.usage!=0.8 ||
        diskValues.at(L"C:").cpu.usage!=-1) return 16;
    CountingSampler sharedOnly;
    const hud::IndicatorBarSampleRequest shared{true,{L"",L"C:"},{}};
    const auto sharedValues=hud::sampleIndicatorBarResources(sharedOnly,shared);
    if (sharedOnly.sharedCalls!=1 || sharedOnly.diskCalls!=0 || sharedValues.size()!=2 ||
        sharedValues.at(L"").cpu.usage!=0.2 || sharedValues.at(L"C:").gpu.usage!=0.3 ||
        sharedValues.at(L"").disk.usage!=-1) return 17;
    CountingSampler mixed;
    const hud::IndicatorBarSampleRequest mixedRequest{true,{L"",L"C:"},{L"C:"}};
    const auto mixedValues=hud::sampleIndicatorBarResources(mixed,mixedRequest);
    if (mixed.sharedCalls!=1 || mixed.diskCalls!=1 || mixedValues.size()!=2 ||
        mixedValues.at(L"").cpu.usage!=mixedValues.at(L"C:").cpu.usage ||
        mixedValues.at(L"").disk.usage!=-1 || mixedValues.at(L"C:").disk.usage!=0.7) return 18;
    using Display=hud::IndicatorBarDisplay;
    const Display::Clock::time_point start{};
    const hud::TransitionProfile transition{hud::Ease::Smoothstep,0,1000.0};
    std::map<hud::ObjectId,Display> displays;
    if (hud::presentedIndicatorBarFraction(displays,2,-1,true,start,transition)!=0 || displays.contains(2)) return 14;
    if (hud::presentedIndicatorBarFraction(displays,2,0.6,true,start,transition)!=0.6 || displays.at(2).transitioning()) return 15;
    if (hud::presentedIndicatorBarFraction(displays,1,0.8,true,start,transition)!=0.8 || displays.at(1).transitioning()) return 4;
    if (hud::presentedIndicatorBarFraction(displays,1,0.2,true,start,transition)!=0.8 || !displays.at(1).transitioning()) return 5;
    const auto halfway=start+std::chrono::milliseconds(500);
    if (std::abs(hud::presentedIndicatorBarFraction(displays,1,0.2,true,halfway,transition)-0.5)>1e-12) return 6;
    if (hud::presentedIndicatorBarFraction(displays,1,-1,true,halfway,transition)!=0 || displays.at(1).transitioning()) return 7;
    if (hud::presentedIndicatorBarFraction(displays,1,0.4,true,halfway,transition)!=0 || !displays.at(1).transitioning()) return 8;
    if (hud::presentedIndicatorBarFraction(displays,1,0.4,false,halfway,transition)!=0 || displays.contains(1)) return 9;
    if (hud::presentedIndicatorBarFraction(displays,1,0.4,true,halfway,transition)!=0.4 || displays.at(1).transitioning()) return 10;

    std::vector<hud::SceneObject> objects(16);
    std::map<hud::ObjectId,std::size_t> indices;
    for (std::size_t i=0;i<objects.size();++i) {
        objects[i].id=i+1;
        indices.emplace(objects[i].id,i);
    }
    std::vector<std::size_t> barIndices{0,4};
    objects[0].custom.indicatorBar.emplace();objects[0].custom.indicatorBar->source=hud::IndicatorBarSource::Cpu;
    objects[0].custom.indicatorBar->cells.push_back({2,3,4});
    objects[4].custom.indicatorBar.emplace();objects[4].custom.indicatorBar->source=hud::IndicatorBarSource::Gpu;
    objects[4].custom.indicatorBar->drive=L"C:";objects[4].custom.indicatorBar->cells.push_back({6,7,8});
    const auto presented=[&](std::set<hud::ObjectId> images) {
        return hud::indicatorBarPresentationTargets(objects,barIndices,indices,images);
    };
    const auto hidden=presented({});
    CountingSampler hiddenSampler;
    if (!hidden.bars.empty() || !hidden.sample.empty() ||
        !hud::sampleIndicatorBarResources(hiddenSampler,hidden.sample).empty() || hiddenSampler.sharedCalls) return 11;
    const auto oneVisible=presented({4});
    if (oneVisible.bars!=std::set<hud::ObjectId>{1} ||
        oneVisible.sample.snapshotDrives!=std::set<std::wstring>{L""} ||
        !oneVisible.sample.shared || !oneVisible.sample.diskDrives.empty()) return 12;
    const auto bothVisible=presented({4,8});
    if (bothVisible.bars.size()!=2 || bothVisible.sample.snapshotDrives.size()!=2 ||
        !bothVisible.sample.shared || !bothVisible.sample.diskDrives.empty()) return 13;
    barIndices.insert(barIndices.end(),{8,12});
    objects[8].custom.indicatorBar.emplace();objects[8].custom.indicatorBar->source=hud::IndicatorBarSource::Disk;
    objects[8].custom.indicatorBar->drive=L"D:";objects[8].custom.indicatorBar->cells.push_back({10,11,12});
    objects[12].custom.indicatorBar.emplace();objects[12].custom.indicatorBar->cells.push_back({14,15,16});
    const auto diskPresented=presented({12,16});
    if (diskPresented.sample.shared || diskPresented.sample.snapshotDrives!=std::set<std::wstring>{L"D:"} ||
        diskPresented.sample.diskDrives!=std::set<std::wstring>{L"D:"}) return 19;
    const auto mixedPresented=presented({4,12});
    if (!mixedPresented.sample.shared || mixedPresented.sample.snapshotDrives!=std::set<std::wstring>{L"",L"D:"} ||
        mixedPresented.sample.diskDrives!=std::set<std::wstring>{L"D:"}) return 20;
    std::cout << "PASS: three-drive tick shared collections 3 -> 1, disk collections 3 -> 3; values unchanged\n";
    std::cout << "PASS: disk-only 0 shared/2 disk, shared-only 1 shared/0 disk, mixed 1 shared/1 disk\n";
    std::cout << "PASS: unavailable snaps empty, hidden transition releases frame work, first visible value snaps\n";
    std::cout << "PASS: two hidden system bars request 0 shared samples per tick versus 1 before gating\n";
    return 0;
}
