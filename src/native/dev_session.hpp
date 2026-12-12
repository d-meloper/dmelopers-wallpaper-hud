#pragma once
#include <windows.h>
#include "core/object_graph.hpp"
#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>
namespace hud {
constexpr UINT devProtocolQuery=WM_APP+32,devReadyQuery=WM_APP+33;
constexpr ULONG_PTR devProtocol=0x44485631;
constexpr UINT devShutdownRequest=WM_APP+46;
constexpr ULONG_PTR devControlProtocol=0x44485632;
struct DevAnimation {
    ObjectId id{};
    std::wstring asset;
    double position{};
    std::uint64_t loops{};
    bool finished{};
};
struct DevSlotGridDraft {
    ObjectId group{};
    std::array<std::wstring,4> fields;
};
struct DevVisibilityDraft {
    ObjectId object{};
    unsigned ease{};
    std::wstring duration;
};
struct DevSlotHighlightDraft {
    ObjectId object{};
    std::array<std::wstring,6> fields;
    unsigned position{},ease{};
    bool active{},outline{};
};
struct DevSession {
    POINT position{};
    bool minimized{},measurement{true};
    int detail{-1};
    ObjectId selected{};
    std::array<std::wstring,6> drafts;
    std::vector<DevAnimation> animations;
    std::vector<ObjectId> selection;
    std::optional<std::wstring> loadOrderDraft;
    std::optional<std::wstring> objectNameDraft;
    std::optional<unsigned> settingsTab;
    std::optional<std::array<std::wstring,2>> outlineDrafts;
    std::optional<DevSlotGridDraft> slotGridDraft;
    std::optional<DevVisibilityDraft> visibilityDraft;
    std::optional<DevSlotHighlightDraft> slotHighlightDraft;
    std::optional<std::wstring> settingsWindowState;
    std::optional<std::wstring> particleStudioState;
};
bool saveDevSession(const std::filesystem::path& path,const DevSession& session);
std::optional<DevSession> loadDevSession(const std::filesystem::path& path);
}
