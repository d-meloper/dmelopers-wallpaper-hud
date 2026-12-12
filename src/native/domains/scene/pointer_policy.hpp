#pragma once
#include "native/domains/persistence/probe_state.hpp"
#include "managed_object_order.hpp"
#include <map>

namespace hud {
inline bool defaultInputGroupOwner(const SavedObject& object) {
    return object.custom.slot.has_value() ||
        (object.custom.indicatorBar && object.custom.indicatorBar->kind==IndicatorBarKind::Air);
}
inline HRESULT normalizePointerPolicy(ProbeState& state) {
    try {
        for (const auto& object:state.objects)
            if (object.inputPolicyVersion!=1 ||
                (object.transform.dragAllowed && !object.transform.leftClickAllowed)) return E_INVALIDARG;
        normalizeManagedOrders(state);
        return S_OK;
    } catch (HRESULT code) { return code; } catch (const std::bad_alloc&) { return E_OUTOFMEMORY; }
      catch (...) { return E_INVALIDARG; }
}
inline HRESULT finalizePointerPolicy(const ProbeState& before,ProbeState& candidate) {
    try {
        std::map<ObjectId,const SavedObject*> previous;
        for (const auto& object:before.objects) previous.emplace(object.id,&object);
        for (auto& object:candidate.objects) {
            const auto found=previous.find(object.id);
            const SavedObject* prior=found==previous.end()?nullptr:found->second;
            if (prior && prior->transform.leftClickAllowed && !object.transform.leftClickAllowed)
                object.transform.dragAllowed=false;
            if (defaultInputGroupOwner(object) && !object.basic.inputGroup &&
                (prior && !defaultInputGroupOwner(*prior))) object.basic.inputGroup.emplace();
        }
        if (const auto code=normalizePointerPolicy(candidate);FAILED(code)) return code;
        finalizeManagedOrders(before,candidate);
        return S_OK;
    } catch (HRESULT code) { return code; } catch (const std::bad_alloc&) { return E_OUTOFMEMORY; }
      catch (...) { return E_INVALIDARG; }
}
}
