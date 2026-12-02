#include "kinetic_hjb/engine.hpp"

#include <cstdint>

namespace {

using Rk4Engine = kinetic_hjb::HJBExecutionEngine<64>;
using ExactEngine =
    kinetic_hjb::HJBExecutionEngine<64, kinetic_hjb::SolverMethod::exact_frozen_coefficients>;
using CountedEngine = kinetic_hjb::HJBExecutionEngine<64, kinetic_hjb::SolverMethod::rk4,
                                                      kinetic_hjb::UpdateCounterPolicy::enabled>;

} // namespace

#if defined(__clang__) || defined(__GNUC__)
#define KINETIC_HJB_NOINLINE __attribute__((noinline))
#else
#define KINETIC_HJB_NOINLINE
#endif

extern "C" KINETIC_HJB_NOINLINE double
kinetic_hjb_probe_rate(const Rk4Engine* engine, double inventory, double current_time) noexcept {
    return engine->get_optimal_rate(inventory, current_time);
}

extern "C" KINETIC_HJB_NOINLINE void
kinetic_hjb_probe_evaluation(const Rk4Engine* engine, double inventory, double current_time,
                             kinetic_hjb::RateEvaluation* output) noexcept {
    *output = engine->evaluate_optimal_rate(inventory, current_time);
}

extern "C" KINETIC_HJB_NOINLINE kinetic_hjb::UpdateResult
kinetic_hjb_probe_rk4_update(Rk4Engine* engine, const kinetic_hjb::KineticState* state) noexcept {
    return engine->try_update_friction(*state);
}

extern "C" KINETIC_HJB_NOINLINE kinetic_hjb::UpdateResult
kinetic_hjb_probe_exact_update(ExactEngine* engine,
                               const kinetic_hjb::KineticState* state) noexcept {
    return engine->try_update_friction(*state);
}

extern "C" KINETIC_HJB_NOINLINE kinetic_hjb::UpdateResult
kinetic_hjb_probe_counted_update(CountedEngine* engine,
                                 const kinetic_hjb::KineticState* state) noexcept {
    return engine->try_update_friction(*state);
}

extern "C" KINETIC_HJB_NOINLINE void
kinetic_hjb_probe_counter_snapshot(const CountedEngine* engine,
                                   kinetic_hjb::UpdateCountersSnapshot* output) noexcept {
    *output = engine->update_counters();
}

#undef KINETIC_HJB_NOINLINE
