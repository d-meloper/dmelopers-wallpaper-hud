#include "native/domains/settings/settings_load_state.hpp"
#include <iostream>

namespace {
int failures{},checks{};
void check(bool condition,const char* message) {
    ++checks;
    if (!condition) { ++failures; std::cerr<<"FAIL: "<<message<<'\n'; }
}
}
int main() {
    using hud::SettingsLoadState;
    SettingsLoadState first;
    check(!first.pending() && !first.finished() && !first.expired(100'000),"idle state has no readiness or deadline");
    check(first.remainingMs(100'000)==0,"idle state has no watchdog delay");
    first.start(1'000);
    check(first.remainingMs(1'000)==SettingsLoadState::timeoutMs && first.remainingMs(60'999)==1,
        "watchdog delay reaches the last millisecond without extending the deadline");
    const auto creationTicket=first.ticket();
    check(first.pending() && !first.finished(),"controller creation starts preparation");
    check(!first.acknowledge(creationTicket),"a document cannot acknowledge before navigation starts");
    check(!first.navigationCompleted(0),"creation does not invent an active navigation ID");
    first.beginNavigation(7,2'000);
    const auto firstTicket=first.ticket();
    check(firstTicket!=creationTicket && first.ownsNavigation(7),"accepted navigation has its own document ticket");
    check(!first.navigationCompleted(6),"wrong navigation completion is rejected");
    check(first.acknowledge(firstTicket),"presentation may arrive before navigation completion");
    check(!first.finished() && first.pending(),"presentation alone never removes loading");
    check(!first.acknowledge(firstTicket),"duplicate presentation is idempotent");
    check(first.navigationCompleted(7),"matching navigation completion is accepted");
    check(first.finished() && !first.pending(),"both signals finish preparation");
    check(!first.navigationCompleted(7) && !first.acknowledge(firstTicket),"duplicate ready events do not re-present the window");
    check(!first.expired(1'000'000),"a completed document cannot time out");
    check(first.remainingMs(1'000'000)==0,"a completed document has no watchdog delay");

    first.beginNavigation(8,100'000);
    const auto secondTicket=first.ticket();
    check(first.pending() && !first.finished() && secondTicket!=firstTicket,"a later navigation starts new preparation");
    check(!first.acknowledge(firstTicket) && !first.navigationCompleted(7),"old document and navigation cannot complete a new load");
    check(first.navigationCompleted(8),"navigation may finish before presentation");
    check(!first.finished() && first.pending(),"navigation alone never removes loading");
    check(!first.expired(159'999),"a later ready-to-loading transition gets a fresh deadline");
    check(first.acknowledge(secondTicket) && first.finished(),"presentation completes navigation-first ordering");

    SettingsLoadState stalled;
    stalled.start(5'000); stalled.beginNavigation(10,6'000);
    const auto oldTicket=stalled.ticket();
    stalled.beginNavigation(11,50'000);
    check(stalled.remainingMs(50'000)==15'000,"re-navigation watchdog uses the original remaining duration");
    check(!stalled.acknowledge(oldTicket) && !stalled.navigationCompleted(10),"superseded document events are rejected");
    check(!stalled.expired(64'999),"the original deadline is not early");
    check(stalled.expired(65'000),"unfinished re-navigation does not extend the original deadline");
    check(stalled.remainingMs(65'000)==0 && stalled.remainingMs(90'000)==0,"expired watchdog delay clamps to zero");
    check(stalled.pending() && !stalled.finished(),"timeout is a failure condition, never success");
    check(stalled.expired(90'000),"visibility changes cannot suspend preparation lifetime");
    const auto failedTicket=stalled.ticket();
    stalled.reset();
    check(!stalled.pending() && !stalled.finished() && !stalled.expired(1'000'000),"failure/reset clears preparation and deadline");
    check(stalled.remainingMs(1'000'000)==0,"reset removes the watchdog delay");
    check(stalled.ticket()!=failedTicket && !stalled.acknowledge(failedTicket) && !stalled.navigationCompleted(11),
        "failure/reset invalidates late callbacks");
    stalled.start(200'000); stalled.beginNavigation(12,201'000);
    const auto retryTicket=stalled.ticket();
    check(!stalled.expired(259'999) && stalled.expired(260'000),"a new controller attempt gets a new deadline");
    check(!stalled.acknowledge(failedTicket) && stalled.navigationCompleted(12) && stalled.acknowledge(retryTicket),
        "only the new controller document can finish retry");

    SettingsLoadState redirected;
    redirected.start(0); redirected.beginNavigation(42,1);
    const auto redirectTicket=redirected.ticket();
    redirected.beginNavigation(42,59'000);
    check(redirected.ticket()!=redirectTicket && !redirected.acknowledge(redirectTicket),"same-ID navigation restarts invalidate document acknowledgements");
    check(redirected.expired(60'000),"same-ID navigation restarts cannot prolong the deadline");
    std::cout<<checks<<" settings loading state checks, "<<failures<<" failures\n";
    return failures?1:0;
}
