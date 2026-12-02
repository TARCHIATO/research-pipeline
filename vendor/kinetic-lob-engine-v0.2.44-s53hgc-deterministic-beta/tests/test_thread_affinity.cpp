#include "kinetic/performance/ThreadAffinity.h"

#include <cassert>

int main() {
    const auto invalid = kinetic::performance::pinCurrentThread(-1);
    assert(invalid.status == kinetic::performance::AffinityStatus::InvalidCpu);

    const auto requested = kinetic::performance::pinCurrentThread(0);
#if defined(__linux__)
    assert(requested.status == kinetic::performance::AffinityStatus::Applied ||
           requested.status == kinetic::performance::AffinityStatus::SystemError);
    if (requested.applied()) {
        assert(kinetic::performance::currentCpu() >= 0);
    }
#else
    assert(requested.status == kinetic::performance::AffinityStatus::Unsupported);
    assert(kinetic::performance::currentCpu() == -1);
#endif
    return 0;
}
