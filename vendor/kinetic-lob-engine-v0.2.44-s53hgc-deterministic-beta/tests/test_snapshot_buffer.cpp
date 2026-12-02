#include "kinetic/snapshot/SnapshotBuffer.h"

#include <cassert>

int main() {
    kinetic::snapshot::DoubleSnapshotBuffer snapshots{};
    kinetic::snapshot::SnapshotData source{};
    source.session_id = 7U;
    source.snapshot_sequence = 100U;
    source.source_commit_sequence = 100U;
    source.origin_tick = -4;
    source.metadata_generation = 3U;
    source.lut_generation = 2U;
    source.rho[0U] = 1.25F;
    source.rho[255U] = 9.0F;

    assert(snapshots.publish(source));
    kinetic::snapshot::SnapshotEnvelope result{};
    assert(snapshots.consume(result));
    assert(result.data.session_id == 7U);
    assert(result.data.snapshot_sequence == 100U);
    assert(result.data.rho[0U] == 1.25F);
    assert(result.digest == kinetic::snapshot::checksum(result.data));
    assert(!snapshots.consume(result));

    source.snapshot_sequence = 101U;
    assert(snapshots.publish(source));
    source.snapshot_sequence = 102U;
    assert(snapshots.publish(source));
    assert(snapshots.consume(result));
    assert(result.data.snapshot_sequence == 101U);
    assert(snapshots.consume(result));
    assert(result.data.snapshot_sequence == 102U);
    return 0;
}
