#include "kinetic/performance/FixedLatencyHistogram.h"

#include <cassert>

int main() {
    kinetic::performance::FixedLatencyHistogram<8U> histogram(10U);
    histogram.record(3U);
    histogram.record(12U);
    histogram.record(75U);
    assert(histogram.count() == 3U);
    assert(histogram.percentile(0.0) == 0U);
    assert(histogram.percentile(0.5) == 10U);
    assert(histogram.percentile(1.0) == 70U);
    return 0;
}
