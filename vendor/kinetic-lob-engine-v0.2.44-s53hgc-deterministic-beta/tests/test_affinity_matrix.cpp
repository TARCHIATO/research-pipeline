#include "kinetic/performance/AffinityMatrix.h"

#include <cassert>

int main() {
    using namespace kinetic::performance;
    AffinityMatrix<5U> matrix;
    assert(matrix.validate().status == AffinityMatrixStatus::Empty);

    assert(matrix.add({ThreadRole::Consumer, 2, true}).valid());
    assert(matrix.add({ThreadRole::Math, 3, true}).valid());
    assert(matrix.add({ThreadRole::Replay, 4, false}).valid());
    assert(matrix.size() == 3U);
    assert(matrix.find(ThreadRole::Math) != nullptr);
    assert(matrix.find(ThreadRole::Control) == nullptr);
    assert(matrix.validate().valid());

    const auto duplicate_role = matrix.add({ThreadRole::Math, 5, true});
    assert(duplicate_role.status == AffinityMatrixStatus::DuplicateRole);
    const auto duplicate_cpu = matrix.add({ThreadRole::Control, 5, true});
    assert(duplicate_cpu.valid());
    const auto invalid_cpu = matrix.add({ThreadRole::Control, -1, true});
    assert(invalid_cpu.status == AffinityMatrixStatus::InvalidCpu);

    const auto missing = matrix.applyCurrentThread(ThreadRole::Control);
    assert(missing.configured);
    assert(missing.matrix_status == AffinityMatrixStatus::Valid);
    return 0;
}
