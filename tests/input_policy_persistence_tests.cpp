#include "native/domains/persistence/state_core.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <array>
using namespace hud;
namespace { int checks{},failures{};
void check(bool ok,const char* message) {++checks;if (!ok) {++failures;std::cerr<<message<<'\n';}}
}
int main() {
    ProbeState state;state.sceneId="paint-order-policy-fixture";state.nextObjectId=3;state.selectedId=1;
    SavedObject slot;slot.id=1;slot.custom.slot.emplace();slot.basic.rectangle.emplace();
    slot.transform.leftClickAllowed=slot.transform.dragAllowed=true;slot.basic.inputGroup.emplace();
    SavedObject item;item.id=2;item.custom.item.emplace();item.basic.rectangle.emplace();
    item.transform.leftClickAllowed=false;item.transform.dragAllowed=false;
    state.objects={slot,item};state.links={{1,2}};
    check(SUCCEEDED(normalizePointerPolicy(state)),"normalize current pointer policy");
    check(state.objects[0].basic.inputGroup.has_value(),"explicit Slot InputGroup stays attached");
    check(uniqueManagedOrders(state),"new placement assigns unique order keys");
    check(state.objects[0].transform.loadOrder<state.objects[1].transform.loadOrder,"Slot and Item retain their authored order");
    const auto normalized=state;
    check(SUCCEEDED(normalizePointerPolicy(state)) && SceneEditTransaction::sameSnapshot(normalized,state),
        "current policy normalization is idempotent");
    state.objects[0].basic.inputGroup.reset();
    check(SUCCEEDED(normalizePointerPolicy(state)) && !state.objects[0].basic.inputGroup,"explicit group removal stays removed");
    check(state.objects[0].transform.transparentClickThrough,"default alpha point input is enabled");
    state.objects[1].transform.transparentClickThrough=false;
    std::vector<unsigned char> bytes;
    check(SUCCEEDED(encodeProbeState(state,bytes)),"new group/policy codec encodes");
    const auto root=std::filesystem::current_path()/L".cache"/L"input-policy-fixture";
    std::filesystem::create_directories(root);const auto path=root/L"scene.bin";
    {std::ofstream file(path,std::ios::binary);file.write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));}
    const auto loaded=loadProbeState(path);
    check(SUCCEEDED(loaded.code) && loaded.found,"new native codec reloads isolated saved data");
    if (loaded.found && SUCCEEDED(loaded.code)) {
        check(loaded.state.objects[0].inputPolicyVersion==1 && !loaded.state.objects[0].basic.inputGroup,"current policy preserves explicit group removal");
        check(sameSavedObject(loaded.state.objects[0],state.objects[0]),"object fields round-trip exactly");
        check(loaded.state.objects[0].transform.transparentClickThrough && !loaded.state.objects[1].transform.transparentClickThrough,
            "default point input stays on and the optional setting reloads off");
    }
    auto retired=state;retired.objects[0].inputPolicyVersion=0;
    std::vector<unsigned char> rejected;
    check(FAILED(encodeProbeState(retired,rejected)),"a retired input policy cannot be encoded");
    auto invalid=state;invalid.objects[0].transform.leftClickAllowed=false;invalid.objects[0].transform.dragAllowed=true;
    check(FAILED(normalizePointerPolicy(invalid)),"new invalid drag-only input is rejected");
    auto disabled=state;disabled.objects[0].transform.leftClickAllowed=false;
    check(SUCCEEDED(finalizePointerPolicy(state,disabled)) && !disabled.objects[0].transform.dragAllowed,"turning left click off clears drag atomically");
    auto clone=state;auto copy=state.objects[0];copy.id=3;clone.objects.push_back(copy);clone.nextObjectId=4;
    check(SUCCEEDED(finalizePointerPolicy(state,clone)) && !clone.objects.back().basic.inputGroup,"cloning a removed group does not re-add it");
    const auto once=clone;
    check(SUCCEEDED(finalizePointerPolicy(state,clone)) && SceneEditTransaction::sameSnapshot(once,clone),"candidate finalization is idempotent before native commit");
    std::cout<<checks<<" checks, "<<failures<<" failures\n";return failures?1:0;
}
