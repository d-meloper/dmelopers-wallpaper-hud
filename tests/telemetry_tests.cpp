#include "native/telemetry.hpp"

#include <iostream>
#include <limits>

int main() {
    hud::MetricAccumulator metric;
    auto reading = metric.observe(std::nullopt);
    if (reading.current || reading.average || reading.validSamples) return 1;
    reading = metric.observe(0);
    if (reading.current != 0 || reading.average != 0 || reading.validSamples != 1) return 2;
    reading = metric.observe(10);
    if (reading.current != 10 || reading.average != 5 || reading.validSamples != 2) return 3;
    for (auto value : {std::optional<double>{}, std::optional<double>{-1},
                       std::optional<double>{std::numeric_limits<double>::quiet_NaN()},
                       std::optional<double>{std::numeric_limits<double>::infinity()}}) {
        reading = metric.observe(value);
        if (reading.current || reading.average != 5 || reading.validSamples != 2) return 4;
    }
    reading = metric.observe(20);
    if (reading.current != 20 || reading.average != 10 || reading.validSamples != 3) return 5;
    hud::DurationReading duration;
    if (duration.recentMs || duration.averageMs || duration.maximumMs || duration.samples) return 6;
    duration.observe(2); duration.observe(8); duration.observe(-1);
    if (duration.recentMs != 8 || duration.averageMs != 5 || duration.maximumMs != 8 || duration.samples != 2) return 7;
    hud::DiagnosticsStore store;
    const auto initial = store.token();
    store.event(hud::DiagnosticEvent::Present, false, initial);
    store.event(hud::DiagnosticEvent::Present, true, initial);
    store.duration(hud::DiagnosticTime::Decode, 4, initial);
    auto snapshot = store.snapshot();
    const auto present = static_cast<unsigned>(hud::DiagnosticEvent::Present);
    const auto decode = static_cast<unsigned>(hud::DiagnosticTime::Decode);
    if (snapshot.operations[present].calls != 2 || snapshot.operations[present].succeeded != 1) return 8;
    hud::DiagnosticRateTracker rates;
    if (rates.observe(snapshot, 10).calls[present]) return 9;
    store.event(hud::DiagnosticEvent::Present, true, initial);
    store.event(hud::DiagnosticEvent::Present, false, initial);
    const auto measured = rates.observe(store.snapshot(), 12);
    if (measured.calls[present] != 1 || measured.succeeded[present] != 0.5) return 10;
    const auto off = store.configure(false);
    store.event(hud::DiagnosticEvent::Present, true, off);
    store.duration(hud::DiagnosticTime::Decode, 99, initial); // late old-generation worker result
    if (store.snapshot().operations[present].calls != 4 ||
        store.snapshot().times[decode].samples != 1) return 11;
    const auto reset = store.configure(true, true);
    store.event(hud::DiagnosticEvent::Present, true, initial);
    store.duration(hud::DiagnosticTime::Decode, 99, off);
    snapshot = store.snapshot();
    if (snapshot.operations[present].calls || snapshot.times[decode].samples ||
        rates.observe(snapshot, 14).calls[present]) return 12;
    store.duration(hud::DiagnosticTime::Decode, 6, reset);
    if (store.snapshot().times[decode].averageMs != 6) return 13;
    { hud::DiagnosticScope optionalOwner(nullptr, hud::DiagnosticTime::Decode, 3); }
    std::cout << "PASS: valid-only means, event durations, API failure/success, actual elapsed rates, OFF/reset generations\n";
    return 0;
}
