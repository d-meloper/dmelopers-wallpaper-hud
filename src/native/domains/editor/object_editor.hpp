#pragma once
#include "native/domains/scene/scene_object.hpp"
#include "project_property.hpp"
#include "native/field_edit.hpp"
namespace hud {
struct ObjectEdit {
    double width{64},height{64};
    bool dynamic{},leftClickAllowed{false},dragAllowed{false},rightClickAllowed{false},hover{true};
    std::vector<ObjectId> parents,children;
    bool active{true};
    ObjectPosition position{ObjectPosition::Normal};
    std::int64_t loadOrder{};
    bool dragEnabled{true};
    SortingLayer sortingLayer{SortingLayer::Desktop};
};
}
