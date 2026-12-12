#pragma once
#include <cstdint>

namespace hud {
struct InteractiveEditMetrics {
    std::uint64_t wholeSceneEncodes{},packageReads{},fullSceneRestores{},workspaceSnapshots{},bindingCompiles{};
    std::uint64_t imageVisualProjectionComparisons{};
    std::uint64_t sceneSynchronizations{},sceneMetadataParses{};
};
inline thread_local InteractiveEditMetrics* activeInteractiveEditMetrics{};
inline void observeInteractiveEdit(std::uint64_t InteractiveEditMetrics::* field) {
    if (activeInteractiveEditMetrics) ++(activeInteractiveEditMetrics->*field);
}
#if defined(HUD_NATIVE_EDIT_METRICS) && HUD_NATIVE_EDIT_METRICS
class InteractiveEditMetricScope {
public:
    explicit InteractiveEditMetricScope(InteractiveEditMetrics& metrics)
        : previous_(activeInteractiveEditMetrics) { activeInteractiveEditMetrics=&metrics; }
    ~InteractiveEditMetricScope() { activeInteractiveEditMetrics=previous_; }
private:
    InteractiveEditMetrics* previous_{};
};
#endif
} // namespace hud
