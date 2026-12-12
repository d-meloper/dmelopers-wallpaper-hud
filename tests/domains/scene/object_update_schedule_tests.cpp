#include "native/playback_driver.hpp"
#include "native/domains/scene/scene_object.hpp"
#include <chrono>

int main() {
    using namespace std::chrono_literals;
    hud::PlaybackDriver driver;
    driver.setFps(50);
    if (driver.frameInterval()!=20ms) return 1;
    if (driver.objectInterval(0)!=20ms || driver.objectInterval(1)!=20ms ||
        driver.objectInterval(5)!=20ms) return 2;
    if (driver.objectInterval(500)!=500ms || driver.objectInterval(1000)!=1000ms ||
        driver.objectInterval(1500)!=1500ms) return 3;
    using hud::IndicatorBarSource;
    using hud::validUpdateMsCombination;
    if (!validUpdateMsCombination(-1,false,false,false,IndicatorBarSource::Manual) ||
        !validUpdateMsCombination(0,true,false,false,IndicatorBarSource::Manual) ||
        validUpdateMsCombination(0,false,false,false,IndicatorBarSource::Manual) ||
        !validUpdateMsCombination(500,false,true,false,IndicatorBarSource::Manual) ||
        validUpdateMsCombination(0,false,true,false,IndicatorBarSource::Manual) ||
        validUpdateMsCombination(500,false,false,false,IndicatorBarSource::Cpu) ||
        !validUpdateMsCombination(1000,false,false,false,IndicatorBarSource::Cpu)) return 4;
    driver.scheduleAt(std::nullopt);
    if (driver.active()) return 5;
    return 0;
}
