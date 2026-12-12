#pragma once

#include "native/domains/persistence/state_core.hpp"
#include <cmath>
#include <map>

namespace hud {

struct ClockSceneSetupResult {
    HRESULT code{E_INVALIDARG};
    std::wstring message;
    ObjectId root{},content{},panel{};
    bool changed{};
};

// Build the clock in one scene candidate. The original images are retained as
// managed resources; the clock's wall-time angle is presentation-only state.
inline ClockSceneSetupResult setupClockScene(ProbeState& candidate,const Screen& screen,
    const std::wstring& contentPath,const std::wstring& panelPath) {
    ClockSceneSetupResult result;
    try {
        if (contentPath.empty() || panelPath.empty() ||
            !std::filesystem::path(contentPath).is_absolute() ||
            !std::filesystem::path(panelPath).is_absolute() ||
            contentPath.find(L'\0')!=contentPath.npos || panelPath.find(L'\0')!=panelPath.npos) throw E_INVALIDARG;
        auto next=candidate;
        if (const auto code=validateSceneCandidate(next);FAILED(code)) throw code;
        initializeSceneIdentity(next);
        std::map<ObjectId,std::size_t> indices;
        ObjectGraph graph;
        for (std::size_t i=0;i<next.objects.size();++i) {
            const auto& object=next.objects[i];
            indices.emplace(object.id,i);
            if (!graph.add(object.id)) throw E_INVALIDARG;
        }
        for (const auto& link:next.links) if (!graph.connect(link.parent,link.child)) throw E_INVALIDARG;
        const auto named=[&](const wchar_t* name)->std::optional<ObjectId> {
            std::optional<ObjectId> id;
            for (const auto& object:next.objects) if (object.name==name) {
                if (id) throw HRESULT_FROM_WIN32(ERROR_DUP_NAME);
                id=object.id;
            }
            return id;
        };
        const auto root=named(L"시계"),content=named(L"시계 원판"),panel=named(L"시계 패널");
        if (root || content || panel) {
            if (!root || !content || !panel) throw HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
            auto& face=next.objects.at(indices.at(*content));
            auto& cover=next.objects.at(indices.at(*panel));
            const auto supportedGrid=[](unsigned value) { return value==16 || value==64; };
            if (graph.parent(*root) ||
                graph.parent(*content)!=root || graph.parent(*panel)!=root ||
                !face.custom.clock || cover.custom.clock || !face.basic.image || !cover.basic.image ||
                face.basic.image->path!=contentPath || cover.basic.image->path!=panelPath ||
                !supportedGrid(face.basic.image->pixelGrid) || !supportedGrid(cover.basic.image->pixelGrid) ||
                face.transform.sortingLayer!=cover.transform.sortingLayer ||
                face.transform.loadOrder>=cover.transform.loadOrder) throw HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
            result.root=*root;result.content=*content;result.panel=*panel;
            result.changed=face.basic.image->pixelGrid!=16 || cover.basic.image->pixelGrid!=16;
            if (result.changed) {
                face.basic.image->pixelGrid=16;
                cover.basic.image->pixelGrid=16;
                if (const auto code=validateSceneCandidate(next);FAILED(code)) throw code;
                candidate=std::move(next);
            }
            result.code=S_OK;
            result.message=result.changed?L"기존 시계의 원판·패널 표시 격자를 16×16으로 변경했습니다.":
                L"시계가 이미 현재 장면에 있습니다.";
            return result;
        }
        if (next.objects.size()>stateLimits::objects-3 || next.links.size()>stateLimits::links-2)
            throw HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
        requireObjectIdCapacity(next.nextObjectId,3);
        const auto viewport=screen.forMonitor({});
        if (!std::isfinite(viewport.width()) || !std::isfinite(viewport.height()) ||
            viewport.width()<=0 || viewport.height()<=0) throw E_INVALIDARG;
        constexpr double displaySize=64.0;
        const auto create=[&](bool withImage,const wchar_t* name)->ObjectId {
            const auto id=reserveObjectId(next.nextObjectId);
            auto saved=saveObject(withImage?SceneObject::createImage(id):SceneObject::create(id));
            saved.name=name;
            saved.transform.x=0;saved.transform.y=0;saved.transform.scale=1;
            saved.transform.width=displaySize;saved.transform.height=displaySize;
            saved.transform.sizeExplicit=true;
            saved.transform.position=ObjectPosition::Desktop;
            saved.transform.sortingLayer=SortingLayer::Desktop;
            saved.transform.active=true;
            saved.transform.hoverEnabled=false;
            saved.transform.dragEnabled=false;
            next.objects.push_back(std::move(saved));
            return id;
        };
        result.root=create(false,L"시계");
        result.content=create(true,L"시계 원판");
        result.panel=create(true,L"시계 패널");
        auto& rootObject=next.objects[next.objects.size()-3];
        auto& face=next.objects[next.objects.size()-2];
        auto& cover=next.objects[next.objects.size()-1];
        rootObject.transform.x=viewport.width()/2;
        rootObject.transform.y=viewport.height()/2;
        rootObject.transform.monitorId=screen.monitor({})?screen.monitor({})->id:std::wstring{};
        rootObject.transform.dragEnabled=true;
        face.transform.loadOrder=0;
        cover.transform.loadOrder=1;
        face.basic.image=SavedImage{contentPath,displaySize,displaySize,{}};
        cover.basic.image=SavedImage{panelPath,displaySize,displaySize,{}};
        face.basic.image->pixelGrid=16;
        cover.basic.image->pixelGrid=16;
        face.custom.clock.emplace();
        face.transform.updateMs=1000;
        next.links.push_back({result.root,result.content});
        next.links.push_back({result.root,result.panel});
        if (const auto code=validateSceneCandidate(next);FAILED(code)) throw code;
        candidate=std::move(next);
        result.code=S_OK;result.changed=true;
        result.message=L"16×16 픽셀 시계를 현재 장면에 추가했습니다.";
    } catch (HRESULT code) {
        result.code=code;
        if (result.message.empty()) result.message=L"시계 이미지나 현재 장면 구조가 올바르지 않아 변경하지 않았습니다.";
    } catch (...) {
        result.code=E_INVALIDARG;
        result.message=L"시계 후보를 준비하지 못해 현재 장면을 유지했습니다.";
    }
    return result;
}

}
