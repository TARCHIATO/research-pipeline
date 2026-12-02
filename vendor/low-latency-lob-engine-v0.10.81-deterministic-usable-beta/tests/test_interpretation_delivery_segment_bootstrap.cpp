#ifdef NDEBUG
#undef NDEBUG
#endif

#include <cassert>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

#include "core/InterpretationDeliveryFile.h"
#include "core/InterpretationDeliverySegmentAuthority.h"
#include "core/InterpretationDeliverySegmentBootstrap.h"
#include "core/InterpretationDeliverySegmentRotation.h"

namespace {

using namespace core::interpretation;
using namespace lob::domain;

struct Paths final {
    std::string base;
    std::string catalog;
};

Paths paths_for(const char* suffix) {
#ifndef _WIN32
    const auto pid = static_cast<unsigned long long>(::getpid());
#else
    const auto pid = 0ULL;
#endif
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    const auto base =
        (std::filesystem::temp_directory_path() /
         (std::string("lob_delivery_bootstrap_") + suffix + "_" +
          std::to_string(pid) + "_" + std::to_string(nonce))).string();
    return {base, base + ".catalog"};
}

std::string segment_path(const std::string& base, std::uint64_t index) {
    const auto path =
        SegmentedInterpretationDelivery::segment_path(base, index);
    assert(path);
    return *path;
}

void remove_artifacts(const Paths& paths) {
    for (std::uint64_t index = 0; index != 4; ++index)
        std::filesystem::remove(segment_path(paths.base, index));
    std::filesystem::remove(
        paths.base + InterpretationDeliverySegmentRotation::guard_suffix);
    std::filesystem::remove(paths.catalog);
    std::filesystem::remove(paths.catalog + ".tmp");
    for (std::size_t index = 1; index <= 3; ++index)
        std::filesystem::remove(
            paths.catalog + ".bak." + std::to_string(index));
}

SourceIdentity source() {
    const auto session = SessionId::from_text("BOOTSTRP01");
    assert(session);
    return {FeedId{14}, ChannelId{28}, *session, TradingDay{20261005}};
}

InterpretationDeliveryRecord live() {
    InterpretationDeliveryRecord record{};
    record.type = DeliveryRecordType::LiveEvent;
    record.event.kinetic_sequence = 1;
    record.event.record_type = static_cast<std::uint8_t>(
        core::InterpretationRecordType::Quality);
    record.event.event_type = 0xff;
    record.event.flags = static_cast<std::uint32_t>(
        core::InterpretationEventFlag::QualityRecord);
    record.event.feed_id = source().feed_id;
    record.event.channel_id = source().channel_id;
    record.event.session_id = source().session_id;
    record.event.trading_day = source().trading_day;
    record.event.validity = record.event.validity_before =
        record.event.validity_after =
            static_cast<std::uint8_t>(StateValidity::Valid);
    return record;
}

void test_fresh_initialization_is_idempotent_and_usable() {
    const auto paths = paths_for("fresh");
    remove_artifacts(paths);
    const auto initialized =
        InterpretationDeliverySegmentBootstrap::initialize(
            paths.base, paths.catalog);
    assert(initialized);
    assert(initialized.status ==
           DeliverySegmentBootstrapStatus::Initialized);
    assert(initialized.catalog_identity->catalog.generation == 1);
    assert(initialized.catalog_identity->catalog.segments.size() == 1);
    assert(initialized.catalog_identity->catalog.segments[0].record_count == 0);
    assert(initialized.active_path == segment_path(paths.base, 0));

    const auto existing =
        InterpretationDeliverySegmentBootstrap::initialize(
            paths.base, paths.catalog);
    assert(existing);
    assert(existing.status ==
           DeliverySegmentBootstrapStatus::ExistingAuthority);
    assert(existing.catalog_identity == initialized.catalog_identity);

    {
        InterpretationDeliveryFileWriter writer(
            existing.active_path, {}, DeliveryFileSyncMode::Full);
        assert(writer.is_open());
        assert(writer.append(live()));
    }
    const auto selected =
        InterpretationDeliverySegmentAuthority::select_primary(
            paths.base, paths.catalog);
    assert(selected);
    assert(selected.observed_active->record_count == 1);
    assert(selected.observed_active->last_kinetic_sequence == 1);
    const auto rotated = InterpretationDeliverySegmentRotation::rotate(
        paths.base, paths.catalog);
    assert(rotated);
    assert(rotated.published_catalog->catalog.generation == 2);
    remove_artifacts(paths);
}

void test_empty_residue_and_regular_temporary_are_retryable() {
    const auto paths = paths_for("retry");
    remove_artifacts(paths);
    {
        InterpretationDeliveryFileWriter writer(
            segment_path(paths.base, 0), {}, DeliveryFileSyncMode::Full);
        assert(writer.is_open());
    }
    {
        std::ofstream temporary(paths.catalog + ".tmp",
                                std::ios::binary | std::ios::trunc);
        temporary << "interrupted";
        assert(temporary);
    }
    const auto initialized =
        InterpretationDeliverySegmentBootstrap::initialize(
            paths.base, paths.catalog);
    assert(initialized);
    assert(initialized.status ==
           DeliverySegmentBootstrapStatus::Initialized);
    assert(!std::filesystem::exists(paths.catalog + ".tmp"));
    remove_artifacts(paths);
}

void test_ambiguous_artifacts_fail_closed() {
    {
        const auto paths = paths_for("nonempty");
        remove_artifacts(paths);
        {
            InterpretationDeliveryFileWriter writer(
                segment_path(paths.base, 0), {}, DeliveryFileSyncMode::Full);
            assert(writer.is_open());
            assert(writer.append(live()));
        }
        const auto result =
            InterpretationDeliverySegmentBootstrap::initialize(
                paths.base, paths.catalog);
        assert(!result);
        assert(result.status ==
               DeliverySegmentBootstrapStatus::AmbiguousArtifacts);
        remove_artifacts(paths);
    }
    {
        const auto paths = paths_for("later_segment");
        remove_artifacts(paths);
        {
            std::ofstream file(segment_path(paths.base, 2),
                               std::ios::binary | std::ios::trunc);
            assert(file);
        }
        const auto result =
            InterpretationDeliverySegmentBootstrap::initialize(
                paths.base, paths.catalog);
        assert(!result);
        assert(result.status ==
               DeliverySegmentBootstrapStatus::AmbiguousArtifacts);
        remove_artifacts(paths);
    }
    {
        const auto paths = paths_for("backup");
        remove_artifacts(paths);
        {
            std::ofstream backup(paths.catalog + ".bak.1");
            backup << "authority";
            assert(backup);
        }
        const auto result =
            InterpretationDeliverySegmentBootstrap::initialize(
                paths.base, paths.catalog);
        assert(!result);
        assert(result.status ==
               DeliverySegmentBootstrapStatus::AmbiguousArtifacts);
        remove_artifacts(paths);
    }
    {
        const auto paths = paths_for("corrupt_primary");
        remove_artifacts(paths);
        {
            std::ofstream primary(paths.catalog);
            primary << "invalid";
            assert(primary);
        }
        const auto result =
            InterpretationDeliverySegmentBootstrap::initialize(
                paths.base, paths.catalog);
        assert(!result);
        assert(result.status ==
               DeliverySegmentBootstrapStatus::AmbiguousArtifacts);
        remove_artifacts(paths);
    }
}

void test_configuration_and_guard_contention() {
    const auto paths = paths_for("guard");
    remove_artifacts(paths);
    assert(InterpretationDeliverySegmentBootstrap::initialize(
               "", paths.catalog).status ==
           DeliverySegmentBootstrapStatus::InvalidConfiguration);
    assert(InterpretationDeliverySegmentBootstrap::initialize(
               paths.base, paths.base).status ==
           DeliverySegmentBootstrapStatus::InvalidConfiguration);
#ifndef _WIN32
    const auto guard_path = paths.base +
        InterpretationDeliverySegmentRotation::guard_suffix;
    const int guard = ::open(
        guard_path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    assert(guard >= 0);
    assert(::flock(guard, LOCK_EX | LOCK_NB) == 0);
    const auto busy = InterpretationDeliverySegmentBootstrap::initialize(
        paths.base, paths.catalog);
    assert(!busy);
    assert(busy.status ==
           DeliverySegmentBootstrapStatus::OwnershipUnavailable);
    assert(::flock(guard, LOCK_UN) == 0);
    assert(::close(guard) == 0);
#endif
    remove_artifacts(paths);
}

}  // namespace

int main() {
    test_fresh_initialization_is_idempotent_and_usable();
    test_empty_residue_and_regular_temporary_are_retryable();
    test_ambiguous_artifacts_fail_closed();
    test_configuration_and_guard_contention();
    return 0;
}
