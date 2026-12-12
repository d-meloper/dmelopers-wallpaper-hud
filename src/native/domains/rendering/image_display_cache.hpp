#pragma once

#include "renderer.hpp"
#include <algorithm>
#include <array>
#include <set>
#include <tuple>
#include <utility>

namespace hud {

// Scene frames choose pixels. The image worker owns preparation, and the
// accepted frame keeps its choice while a transform preview is in progress.
class ImageDisplayCache {
public:
    using ViewKey=std::pair<std::uint64_t,std::uint64_t>; // Logical image object and displayed receiver.
    struct Request {
        std::shared_ptr<const DecodedImage> source;
        unsigned side{};
        bool nearest{};
    };
    struct SizeInputs {
        double width{},height{},objectScale{},imageScale{},dpi{},layoutScale{};
        ImageFit fit{};
        bool viewportFill{};
        bool operator==(const SizeInputs&) const = default;
    };

    void begin(std::uint64_t epoch,bool frozen) {
        if (epoch_!=epoch) {
            epoch_=epoch;
            views_.clear();failed_.clear();waitForSpace_.clear();
        }
        ++frame_;
        frozen_=frozen;
    }

    template<class Inputs,class Basis>
    ImageDisplayRaster project(ViewKey key,const std::shared_ptr<const DecodedImage>& source,bool nearest,
        Inputs getInputs,Basis getBasis) {
        if (!source || source->sourceKey.empty()) return {};
        auto& view=views_[key];
        const auto& previous=view.accepted;
        view.seen=frame_;
        if (frozen_ && previous.source==source && previous.nearest==nearest) {
            view.reuseAccepted=true;
            return {previous.image,previous.basis};
        }

        const bool matches=previous.source==source && previous.nearest==nearest;
        const auto inputs=getInputs();
        const bool sameSize=matches && inputs==previous.inputs;
        if (sameSize && view.revision==revision_) {
            view.reuseAccepted=true;
            return {previous.image,{}};
        }
        const auto basis=sameSize?previous.basis:getBasis();
        const auto side=sameSize?previous.side:imageDisplayTier(*source,basis);
        auto raster=selected(source,side,nearest,matches?previous.image:nullptr);
        view.reuseAccepted=false;
        view.next={source,std::move(raster),basis,side,nearest,inputs};
        view.nextRevision=revision_;
        return {view.next.image,frozen_?std::optional(view.next.basis):std::nullopt};
    }

    void commit() {
        bool changed=false;
        for (auto at=views_.begin();at!=views_.end();) {
            auto& view=at->second;
            if (view.seen!=frame_) {
                at=views_.erase(at);
                changed=true;
                continue;
            }
            if (!view.reuseAccepted) {
                changed|=view.accepted.source!=view.next.source || view.accepted.side!=view.next.side ||
                    view.accepted.nearest!=view.next.nearest;
                view.accepted=std::move(view.next);
                view.revision=view.nextRevision;
            }
            ++at;
        }
        if (changed) {
            waitForSpace_.clear();
            dispatchNeeded_=true;
        }
    }

    void requestAgain() { dispatchNeeded_=true; }
    void discardInactiveVariants() {
        std::set<std::string_view> active;
        for (const auto& [_,view]:views_) if (view.accepted.source) active.insert(view.accepted.source->sourceKey);
        const auto previousBytes=usedBytes_;
        std::erase_if(variants_,[&](const auto& entry) {
            if (active.contains(entry.first)) return false;
            for (const auto& level:entry.second) if (level.image) usedBytes_-=level.image->decodedBytes();
            return true;
        });
        if (usedBytes_!=previousBytes) {
            waitForSpace_.clear();
            dispatchNeeded_=true;
        }
    }
    std::optional<Request> nextRequest() {
        if (frozen_ || !std::exchange(dispatchNeeded_,false)) return {};
        for (const auto& [_,view]:views_) {
            const auto& demand=view.accepted;
            if (!demand.source || !demand.side || satisfies(*demand.source,demand.side,demand.nearest) ||
                (demand.source->displayFallback && satisfies(*demand.source->displayFallback,demand.side,demand.nearest))) continue;
            const auto stored=variants_.find(demand.source->sourceKey);
            const auto index=slot(*demand.source,demand.side,demand.nearest);
            if (stored!=variants_.end() && stored->second[index].image) continue;
            if (waitForSpace_.contains({demand.source->sourceKey,demand.side,demand.nearest})) continue;
            if (!failed_.contains({demand.source->sourceKey,demand.side,demand.nearest}))
                return Request{demand.source,demand.side,demand.nearest};
        }
        return {};
    }

    bool complete(std::uint64_t epoch,const Request& request,std::shared_ptr<const DecodedImage> image) {
        dispatchNeeded_=true;
        if (epoch_!=epoch || !std::ranges::any_of(views_,[&](const auto& entry) {
            const auto& view=entry.second.accepted;
            return view.source && view.source->sourceKey==request.source->sourceKey &&
                view.side==request.side && view.nearest==request.nearest;
        })) return false;
        if (!image) {
            failed_.insert({request.source->sourceKey,request.side,request.nearest});
            return false;
        }
        const auto bytes=image->decodedBytes();
        while (usedBytes_+bytes>budget) {
            Stored* oldest=nullptr;
            for (auto& [_,levels]:variants_) for (auto& stored:levels) {
                if (stored.image && stored.image.use_count()==1 && (!oldest || stored.used<oldest->used)) oldest=&stored;
            }
            if (!oldest) {
                waitForSpace_.emplace(request.source->sourceKey,request.side,request.nearest);
                return false;
            }
            usedBytes_-=oldest->image->decodedBytes();
            *oldest={};
        }
        std::erase_if(variants_,[](const auto& entry) {
            return std::ranges::none_of(entry.second,[](const auto& level){return bool(level.image);});
        });
        auto& record=variants_[request.source->sourceKey][slot(*request.source,request.side,request.nearest)];
        if (record.image) usedBytes_-=record.image->decodedBytes();
        record={std::move(image),++clock_};
        usedBytes_+=bytes;
        ++revision_;
        return !frozen_;
    }

private:
    static constexpr std::size_t budget=128u*1024u*1024u;
    struct Choice {
        std::shared_ptr<const DecodedImage> source,image;
        ImageRasterBasis basis;
        unsigned side{};
        bool nearest{};
        SizeInputs inputs;
    };
    struct View {
        Choice accepted,next;
        std::uint64_t seen{},revision{},nextRevision{};
        bool reuseAccepted{};
    };
    struct Stored { std::shared_ptr<const DecodedImage> image; std::uint64_t used{}; };
    using Levels=std::array<Stored,6>;

    static unsigned slot(const DecodedImage& source,unsigned side,bool nearest) {
        const auto original=std::max(source.originalWidth(),source.originalHeight());
        const auto level=side==std::min(original,128u)?0u:side==std::min(original,256u)?1u:2u;
        return level+(nearest?3u:0u);
    }
    static bool satisfies(const DecodedImage& source,unsigned side,bool nearest) {
        return std::max(source.width,source.height)==side && (!nearest ||
            (source.width==source.originalWidth() && source.height==source.originalHeight()));
    }
    std::shared_ptr<const DecodedImage> selected(const std::shared_ptr<const DecodedImage>& source,unsigned side,bool nearest,
        const std::shared_ptr<const DecodedImage>& previous) {
        const auto& initial=source->displayFallback?source->displayFallback:source;
        if (!side) return initial;
        if (satisfies(*source,side,nearest)) return source;
        if (source->displayFallback && satisfies(*source->displayFallback,side,nearest)) return initial;
        const auto found=variants_.find(source->sourceKey);
        if (found==variants_.end()) return previous?previous:initial;
        auto& levels=found->second;
        const auto index=slot(*source,side,nearest);
        if (auto& wanted=levels[index];wanted.image) {
            wanted.used=++clock_;
            return wanted.image;
        }
        if (previous) return previous;
        const auto first=nearest?3u:0u;
        for (auto level=index;level>first;) {
            auto& fallback=levels[--level];
            if (!fallback.image) continue;
            fallback.used=++clock_;
            return fallback.image;
        }
        return initial;
    }

    std::map<ViewKey,View> views_;
    std::map<std::string,Levels,std::less<>> variants_;
    std::set<std::tuple<std::string,unsigned,bool>> failed_;
    std::set<std::tuple<std::string,unsigned,bool>> waitForSpace_;
    std::size_t usedBytes_{};
    std::uint64_t epoch_{},frame_{},revision_{},clock_{};
    bool frozen_{},dispatchNeeded_{};
};
} // namespace hud
