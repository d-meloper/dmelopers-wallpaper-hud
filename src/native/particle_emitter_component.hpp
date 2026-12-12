#pragma once
#include "core/object.hpp"
#include "particle_clip_tuning.hpp"
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>

namespace hud {
// Saved emission settings only. Live particles belong to the effect runtime.
struct ParticleEmitterComponent {
    std::wstring imagePath;
    std::uint32_t count{100},emissionMs{260},lifeMinMs{650},lifeMaxMs{1050};
    double sizeMinDip{48},sizeMaxDip{192};
    ParticleClipTuning tuning;
    SortingLayer sortingLayer{SortingLayer::InventoryHighlight};
    std::int64_t orderInLayer{(std::numeric_limits<std::int64_t>::max)()};
    bool valid() const {
        return imagePath.size()<=32767 && imagePath.find(L'\0')==std::wstring::npos &&
            lifeMinMs<=lifeMaxMs &&
            std::isfinite(sizeMinDip) && std::isfinite(sizeMaxDip) &&
            sizeMinDip>=0 && sizeMinDip<=sizeMaxDip && tuning.valid() && validSortingLayer(sortingLayer);
    }
    bool operator==(const ParticleEmitterComponent&) const = default;
};
}
