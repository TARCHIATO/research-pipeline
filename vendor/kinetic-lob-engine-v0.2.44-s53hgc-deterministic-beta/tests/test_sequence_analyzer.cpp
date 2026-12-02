#include "kinetic/sequencing/SequenceAnalyzer.h"

#include <cassert>

int main() {
    kinetic::sequencing::SequenceAnalyzer analyzer{};
    using kinetic::sequencing::Disposition;

    auto observation = analyzer.observe(11U, 100U);
    assert(observation.disposition == Disposition::First);
    observation = analyzer.observe(11U, 101U);
    assert(observation.disposition == Disposition::Contiguous);
    observation = analyzer.observe(11U, 103U);
    assert(observation.disposition == Disposition::Gap);
    assert(observation.missing_first == 102U);
    assert(observation.missing_last == 102U);
    observation = analyzer.observe(11U, 103U);
    assert(observation.disposition == Disposition::Duplicate);
    observation = analyzer.observe(11U, 102U);
    assert(observation.disposition == Disposition::Reorder);
    observation = analyzer.observe(12U, 1U);
    assert(observation.disposition == Disposition::SessionChanged);
    assert(analyzer.expected() == 2U);

    analyzer.reset();
    observation = analyzer.observe(22U, 7U);
    assert(observation.disposition == Disposition::First);
    observation = analyzer.observe(22U, ~0ULL);
    assert(observation.disposition == Disposition::Invalid);
    return 0;
}
