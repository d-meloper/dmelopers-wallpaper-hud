#include "dev_session.hpp"
#include "core/object.hpp"
#include <fstream>
#include <cmath>
#include <stdexcept>
namespace hud {
namespace {
constexpr std::uint64_t signature=0x3256454455444844;
template<class T> void put(std::ostream& out,T value) { out.write(reinterpret_cast<const char*>(&value),sizeof(value)); }
template<class T> T get(std::istream& in) {
    T value{}; if (!in.read(reinterpret_cast<char*>(&value),sizeof(value))) throw std::runtime_error("dev session read"); return value;
}
void string(std::ostream& out,const std::wstring& value) {
    if (value.size()>32767) throw std::runtime_error("dev session text");
    put(out,static_cast<unsigned>(value.size())); out.write(reinterpret_cast<const char*>(value.data()),value.size()*sizeof(wchar_t));
}
std::wstring string(std::istream& in) {
    const auto size=get<unsigned>(in); if (size>32767) throw std::runtime_error("dev session text");
    std::wstring value(size,L'\0');
    if (!in.read(reinterpret_cast<char*>(value.data()),size*sizeof(wchar_t))) throw std::runtime_error("dev session text");
    return value;
}
}
bool saveDevSession(const std::filesystem::path& path,const DevSession& session) {
    auto temporary=path; temporary+=L".tmp";
    try {
        std::filesystem::create_directories(path.parent_path());
        {
            std::ofstream out(temporary,std::ios::binary|std::ios::trunc);
            put(out,signature); put(out,session.position.x); put(out,session.position.y);
            put<unsigned>(out,session.minimized?1:0); put<unsigned>(out,session.measurement?1:0); put(out,session.detail); put(out,session.selected);
            for (const auto& draft:session.drafts) string(out,draft);
            put(out,static_cast<unsigned>(session.animations.size()));
            for (const auto& animation:session.animations) {
                put(out,animation.id); string(out,animation.asset); put(out,animation.position); put(out,animation.loops); put<unsigned>(out,animation.finished?1:0);
            }
            put(out,static_cast<unsigned>(session.selection.size()));
            for (auto id:session.selection) put(out,id);
            put<unsigned>(out,session.loadOrderDraft?1:0);
            if (session.loadOrderDraft) string(out,*session.loadOrderDraft);
            put<unsigned>(out,session.objectNameDraft?1:0);
            if (session.objectNameDraft) string(out,*session.objectNameDraft);
            put<unsigned>(out,0); // Reserved.
            put<unsigned>(out,session.settingsTab?1:0);
            if (session.settingsTab) put(out,*session.settingsTab);
            put<unsigned>(out,session.outlineDrafts?1:0);
            if (session.outlineDrafts) for (const auto& field:*session.outlineDrafts) string(out,field);
            put<unsigned>(out,session.slotGridDraft?1:0);
            if (session.slotGridDraft) {
                put(out,session.slotGridDraft->group);
                for (const auto& field:session.slotGridDraft->fields) string(out,field);
            }
            put<unsigned>(out,0); // Reserved.
            put<unsigned>(out,session.visibilityDraft?1:0);
            if (session.visibilityDraft) {
                put(out,session.visibilityDraft->object);
                put(out,session.visibilityDraft->ease); string(out,session.visibilityDraft->duration);
            }
            put<unsigned>(out,session.slotHighlightDraft?1:0);
            if (session.slotHighlightDraft) {
                const auto& draft=*session.slotHighlightDraft; put(out,draft.object);
                for (const auto& field:draft.fields) string(out,field);
                put(out,draft.position); put(out,draft.ease);
                put<unsigned>(out,draft.active?1:0); put<unsigned>(out,draft.outline?1:0);
            }
            put<unsigned>(out,session.settingsWindowState?1:0);
            if (session.settingsWindowState) string(out,*session.settingsWindowState);
            put<unsigned>(out,session.particleStudioState?1:0);
            if (session.particleStudioState) string(out,*session.particleStudioState);
            out.flush(); if (!out) throw std::runtime_error("dev session write");
        }
        if (!MoveFileExW(temporary.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) throw std::runtime_error("dev session publish");
        return true;
    } catch (...) { DeleteFileW(temporary.c_str()); return false; }
}
std::optional<DevSession> loadDevSession(const std::filesystem::path& path) {
    try {
        if (std::filesystem::file_size(path)>16*1024*1024) return {};
        std::ifstream in(path,std::ios::binary);
        if (get<std::uint64_t>(in)!=signature) return {};
        const auto present=[&] {
            const auto value=get<unsigned>(in);
            if (value>1) throw std::runtime_error("dev session flag");
            return value==1;
        };
        DevSession result;
        result.position={get<LONG>(in),get<LONG>(in)};
        const auto minimized=get<unsigned>(in),measurement=get<unsigned>(in); if (minimized>1 || measurement>1) return {};
        result.minimized=minimized!=0; result.measurement=measurement!=0;
        result.detail=get<int>(in); result.selected=get<ObjectId>(in);
        for (auto& draft:result.drafts) draft=string(in);
        const auto count=get<unsigned>(in); if (count>4096) return {};
        for (unsigned index=0;index<count;++index) {
            DevAnimation animation;
            animation.id=get<ObjectId>(in); animation.asset=string(in); animation.position=get<double>(in); animation.loops=get<std::uint64_t>(in);
            const auto finished=get<unsigned>(in); if (finished>1 || !std::isfinite(animation.position) || animation.position<0) return {};
            animation.finished=finished!=0; result.animations.push_back(std::move(animation));
        }
        const auto selections=get<unsigned>(in); if (selections>4096) return {};
        for (unsigned index=0;index<selections;++index) result.selection.push_back(get<ObjectId>(in));
        if (present()) result.loadOrderDraft=string(in);
        if (present()) result.objectNameDraft=string(in);
        if (get<unsigned>(in)!=0) return {};
        if (present()) { const auto tab=get<unsigned>(in); if (tab>4) return {}; result.settingsTab=tab; }
        if (present()) {
            std::array<std::wstring,2> drafts;
            for (auto& field:drafts) field=string(in);
            result.outlineDrafts=std::move(drafts);
        }
        if (present()) {
            DevSlotGridDraft draft; draft.group=get<ObjectId>(in);
            for (auto& field:draft.fields) field=string(in);
            result.slotGridDraft=std::move(draft);
        }
        if (get<unsigned>(in)!=0) return {};
        if (present()) {
            DevVisibilityDraft draft; draft.object=get<ObjectId>(in);
            draft.ease=get<unsigned>(in); if (draft.ease>static_cast<unsigned>(Ease::InOut)) return {};
            draft.duration=string(in);
            result.visibilityDraft=std::move(draft);
        }
        if (present()) {
            DevSlotHighlightDraft draft; draft.object=get<ObjectId>(in);
            for (auto& field:draft.fields) field=string(in);
            draft.position=get<unsigned>(in); draft.ease=get<unsigned>(in);
            const auto active=get<unsigned>(in),outline=get<unsigned>(in);
            if (draft.position>static_cast<unsigned>(ObjectPosition::Topmost) || draft.ease>static_cast<unsigned>(Ease::InOut) || active>1 || outline>1) return {};
            draft.active=active!=0; draft.outline=outline!=0; result.slotHighlightDraft=std::move(draft);
        }
        if (present()) result.settingsWindowState=string(in);
        if (present()) result.particleStudioState=string(in);
        if (in.peek()!=std::char_traits<char>::eof()) return {};
        return result;
    } catch (...) { return {}; }
}
}
