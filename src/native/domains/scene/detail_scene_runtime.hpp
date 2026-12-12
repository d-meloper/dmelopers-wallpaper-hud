#pragma once

#include "detail_scene_state.hpp"

namespace hud::detail_scene {

enum class TransitionSource { CanvasClick, EditModeMenu, AppSettings };

struct TransitionInput {
    TransitionSource source;
    std::string scene;
    std::uint64_t epoch{},generation{},detailRevision{},canvasRevision{};
    std::optional<ObjectId> active;
    bool editMode{};

    bool operator==(const TransitionInput&) const = default;
};

struct CanvasTarget {
    ObjectId target{},surface{},owner{};

    bool operator==(const CanvasTarget&) const = default;
};

struct CanvasPress {
    TransitionInput input;
    CanvasTarget target;
};

inline std::optional<TransitionInput> completeCanvasClick(const CanvasPress& press,CanvasTarget released,
    const TransitionInput& current,bool ownsCapture) {
    if (!ownsCapture || press.input.source!=TransitionSource::CanvasClick || press.input!=current ||
        press.target!=released) return {};
    return press.input;
}

struct Activation {
    std::string scene;
    std::uint64_t epoch{};
    ObjectId id{};
};

// These values refer to the current live candidate, including the interval
// before a composition succeeds and becomes the accepted snapshot.
struct LiveRegistry {
    std::string scene;
    std::uint64_t epoch{},generation{},graphRevision{};
    Registry registry;
};

}
