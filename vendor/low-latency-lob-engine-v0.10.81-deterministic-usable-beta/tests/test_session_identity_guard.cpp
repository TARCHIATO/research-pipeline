#include <cassert>
#include <stdexcept>

#include "net/SessionIdentityGuard.h"

namespace {

void test_first_observation_binds_without_allocation() {
    net::SessionIdentityGuard guard;
    assert(guard.state() == net::SessionIdentityGuard::State::Unbound);
    assert(guard.observe("SESSION001") ==
           net::SessionIdentityGuard::Event::Bound);
    assert(guard.observe("SESSION001") ==
           net::SessionIdentityGuard::Event::Current);
    assert(guard.current_session() == "SESSION001");
    assert(guard.stats().sessions_bound == 1);
    assert(guard.stats().current_packets == 2);
}

void test_active_replacement_is_sticky_and_bounded() {
    net::SessionIdentityGuard guard{"SESSION001"};
    assert(guard.observe("SESSION002") ==
           net::SessionIdentityGuard::Event::ReplacementDetected);
    assert(guard.state() ==
           net::SessionIdentityGuard::State::ReplacementBlocked);
    assert(guard.current_session() == "SESSION001");
    assert(guard.candidate_session() == "SESSION002");
    assert(!guard.replacement_followed_clean_close());

    assert(guard.observe("SESSION002") ==
           net::SessionIdentityGuard::Event::ReplacementBlocked);
    assert(guard.observe("SESSION003") ==
           net::SessionIdentityGuard::Event::ReplacementBlocked);
    assert(guard.observe("SESSION001") ==
           net::SessionIdentityGuard::Event::ReplacementBlocked);
    assert(guard.candidate_session() == "SESSION002");
    assert(guard.stats().replacements_detected == 1);
    assert(guard.stats().replacement_packets_blocked == 4);
    assert(guard.stats().contradictory_candidates == 2);
}

void test_clean_close_still_requires_explicit_rebuild_authority() {
    net::SessionIdentityGuard guard{"SESSION001"};
    assert(guard.mark_closed("SESSION001"));
    assert(guard.state() == net::SessionIdentityGuard::State::Closed);
    assert(guard.observe("SESSION002") ==
           net::SessionIdentityGuard::Event::ReplacementDetected);
    assert(guard.replacement_followed_clean_close());
    assert(guard.stats().replacements_after_clean_close == 1);
    assert(!guard.authorize_after_rebuild("SESSION003"));
    assert(guard.authorize_after_rebuild("SESSION002"));
    assert(guard.current_session() == "SESSION002");
    assert(guard.candidate_session().empty());
    assert(guard.state() == net::SessionIdentityGuard::State::Active);
    assert(guard.stats().replacements_authorized == 1);

    // A late packet from the retired session cannot regain authority.
    assert(guard.observe("SESSION001") ==
           net::SessionIdentityGuard::Event::ReplacementDetected);
    assert(guard.current_session() == "SESSION002");
}

void test_invalid_identity_is_rejected_without_binding() {
    net::SessionIdentityGuard guard;
    assert(guard.observe("") ==
           net::SessionIdentityGuard::Event::InvalidSession);
    assert(guard.observe("SESSION-TOO-LONG") ==
           net::SessionIdentityGuard::Event::InvalidSession);
    assert(guard.state() == net::SessionIdentityGuard::State::Unbound);
    assert(guard.stats().invalid_sessions == 2);

    bool threw = false;
    try {
        net::SessionIdentityGuard invalid{"SESSION-TOO-LONG"};
        (void)invalid;
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    assert(threw);
}

}  // namespace

int main() {
    test_first_observation_binds_without_allocation();
    test_active_replacement_is_sticky_and_bounded();
    test_clean_close_still_requires_explicit_rebuild_authority();
    test_invalid_identity_is_rejected_without_binding();
    return 0;
}
