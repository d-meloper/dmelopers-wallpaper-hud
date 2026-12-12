#pragma once
#include <cstdint>
#include <compare>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <vector>
#include <atomic>

namespace hud {
using ObjectId=std::uint64_t;
struct ObjectLink {
    ObjectId parent{},child{};
    auto operator<=>(const ObjectLink&) const = default;
};
// A transform tree with stable IDs. Links do not own object lifetimes.
class ObjectGraph {
public:
    bool add(ObjectId id) {
        const bool added=nodes_.insert(id).second;
        if (added) changed();
        return added;
    }
    std::uint64_t revision() const { return revision_; }
    bool contains(ObjectId id) const { return nodes_.contains(id); }
    void remove(ObjectId id) {
        if (!nodes_.erase(id)) return;
        std::erase_if(links_,[=](const auto& edge) { return edge.parent==id || edge.child==id; });
        changed();
    }
    bool connect(ObjectId parent,ObjectId child) {
        if (!contains(parent) || !contains(child) || parent==child || reachable(child,parent)) return false;
        if (links_.contains({parent,child})) return true;
        if (this->parent(child)) return false;
        links_.insert({parent,child}); changed(); return true;
    }
    // Replace a complete validated set without invalidating the index for each link.
    // Live mutations continue to use connect/disconnect.
    bool assignLinks(std::span<const ObjectLink> edges) {
        std::set<ObjectLink> links;
        std::map<ObjectId,ObjectId> parents;
        for (const auto& edge:edges) {
            if (edge.parent==edge.child || !contains(edge.parent) || !contains(edge.child)) return false;
            const auto [owner,added]=parents.emplace(edge.child,edge.parent);
            if (!added && owner->second!=edge.parent) return false;
            if (added) links.insert(edge);
        }
        if (links==links_) return true;

        std::map<ObjectId,std::vector<ObjectId>> children;
        for (const auto& edge:links) children[edge.parent].push_back(edge.child);
        std::vector<ObjectId> pending;
        for (const auto& [parent,_]:children)
            if (!parents.contains(parent)) pending.push_back(parent);
        std::size_t reached=0;
        while (!pending.empty()) {
            const auto parent=pending.back();
            pending.pop_back();
            const auto found=children.find(parent);
            if (found==children.end()) continue;
            reached+=found->second.size();
            pending.insert(pending.end(),found->second.begin(),found->second.end());
        }
        if (reached!=links.size()) return false;

        links_.swap(links);
        parentIndex_.swap(parents);
        childrenIndex_.swap(children);
        changed(); indexRevision_=revision_;
        return true;
    }
    void disconnect(ObjectId parent,ObjectId child) { if (links_.erase({parent,child})) changed(); }
    std::vector<ObjectId> parents(ObjectId child) const {
        std::vector<ObjectId> result;
        if (const auto value=parent(child)) result.push_back(*value);
        return result;
    }
    std::optional<ObjectId> parent(ObjectId child) const {
        indexLinks();
        const auto found=parentIndex_.find(child);
        return found!=parentIndex_.end()?std::optional(found->second):std::nullopt;
    }
    std::vector<ObjectId> children(ObjectId parent) const {
        indexLinks();
        const auto found=childrenIndex_.find(parent);
        return found!=childrenIndex_.end()?found->second:std::vector<ObjectId>{};
    }
    const std::set<ObjectLink>& links() const { return links_; }
private:
    void changed() {
        // Unique stamps also distinguish copied graphs that are edited along
        // different branches and later assigned back during rollback.
        revision_=nextRevision_.fetch_add(1,std::memory_order_relaxed);
    }
    void indexLinks() const {
        if (indexRevision_==revision_) return;
        parentIndex_.clear(); childrenIndex_.clear();
        for (const auto& edge:links_) {
            parentIndex_.emplace(edge.child,edge.parent);
            childrenIndex_[edge.parent].push_back(edge.child);
        }
        indexRevision_=revision_;
    }
    bool reachable(ObjectId start,ObjectId target) const {
        std::set<ObjectId> visited;
        std::vector<ObjectId> pending{start};
        while (!pending.empty()) {
            const auto id=pending.back(); pending.pop_back();
            if (id==target) return true;
            if (!visited.insert(id).second) continue;
            for (auto next:children(id)) pending.push_back(next);
        }
        return false;
    }
    std::set<ObjectId> nodes_;
    std::set<ObjectLink> links_;
    inline static std::atomic<std::uint64_t> nextRevision_{1};
    std::uint64_t revision_{};
    mutable std::uint64_t indexRevision_{};
    mutable std::map<ObjectId,ObjectId> parentIndex_;
    mutable std::map<ObjectId,std::vector<ObjectId>> childrenIndex_;
};

enum class ObjectEventType { Click, HoverEnter, HoverLeave };
struct ObjectEvent { ObjectId id{}; ObjectEventType type{}; };
class HoverTracker {
public:
    std::optional<ObjectId> current() const { return current_; }
    template<class Sink> void update(std::optional<ObjectId> hit,Sink&& sink) {
        if (current_!=hit) {
            if (current_) sink(ObjectEvent{*current_,ObjectEventType::HoverLeave});
            current_=hit;
            if (current_) sink(ObjectEvent{*current_,ObjectEventType::HoverEnter});
        }
    }
    void forget(ObjectId id) { if (current_==id) current_.reset(); }
private:
    std::optional<ObjectId> current_;
};
}
