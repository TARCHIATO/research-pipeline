#include "kinetic/performance/CpuTopology.h"

#include <cassert>

int main() {
    const auto topology = kinetic::performance::discoverCpuTopology();
    assert(topology.usable());
    assert(topology.logical_cpus > 0U);
#if defined(__linux__)
    assert(topology.affinity_supported);
#else
    assert(!topology.affinity_supported);
    assert(topology.current_cpu == -1);
#endif
    return 0;
}
