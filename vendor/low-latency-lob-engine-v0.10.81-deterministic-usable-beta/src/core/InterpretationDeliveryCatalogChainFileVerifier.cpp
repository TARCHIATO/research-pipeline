#include "core/InterpretationDeliveryCatalogChainFileVerifier.h"

namespace core::interpretation {
namespace {

using FileStatus = DeliveryCatalogChainFileStatus;

DeliveryCatalogChainFileVerification failure(
    FileStatus status, DeliveryCatalogChainVerification graph = {},
    std::size_t catalog_index = std::numeric_limits<std::size_t>::max(),
    std::uint64_t segment_index =
        std::numeric_limits<std::uint64_t>::max(),
    std::uint64_t segments_verified = 0) noexcept {
    DeliveryCatalogChainFileVerification result;
    result.status = status;
    result.graph = std::move(graph);
    result.failed_catalog_index = catalog_index;
    result.failed_segment_index = segment_index;
    result.segments_verified = segments_verified;
    return result;
}

FileStatus map_status(SegmentedDeliveryStatus status) noexcept {
    switch (status) {
    case SegmentedDeliveryStatus::MissingSegment:
        return FileStatus::MissingSegment;
    case SegmentedDeliveryStatus::LimitExceeded:
        return FileStatus::LimitExceeded;
    case SegmentedDeliveryStatus::SegmentInvalid:
    case SegmentedDeliveryStatus::CatalogInvalid:
        return FileStatus::SegmentInvalid;
    case SegmentedDeliveryStatus::DescriptorMismatch:
        return FileStatus::SegmentDescriptorMismatch;
    case SegmentedDeliveryStatus::InvalidPath:
        return FileStatus::InvalidConfiguration;
    case SegmentedDeliveryStatus::IoError:
        return FileStatus::SegmentIoError;
    case SegmentedDeliveryStatus::Complete:
        return FileStatus::Complete;
    }
    return FileStatus::SegmentIoError;
}

}  // namespace

DeliveryCatalogChainFileVerification
InterpretationDeliveryCatalogChainFileVerifier::verify_exact(
    const std::string& delivery_base_path,
    const DeliveryCatalogChain& chain,
    std::span<const DeliverySegmentCatalogIdentity> catalogs,
    const DeliveryCatalogChainVerificationLimits& limits) noexcept {
    try {
        if (delivery_base_path.empty() ||
            delivery_base_path.find('\0') != std::string::npos)
            return failure(FileStatus::InvalidConfiguration);

        auto graph = InterpretationDeliveryCatalogChainVerifier::verify(
            chain, catalogs, limits);
        if (!graph) {
            const auto status = graph.status ==
                        DeliveryCatalogChainVerificationStatus::LimitExceeded
                ? FileStatus::LimitExceeded
                : FileStatus::ArtifactGraphInvalid;
            return failure(status, std::move(graph));
        }

        std::uint64_t verified = 0;
        for (std::size_t catalog_index = 0;
             catalog_index < catalogs.size(); ++catalog_index) {
            for (const auto& expected :
                 catalogs[catalog_index].catalog.segments) {
                const auto path =
                    SegmentedInterpretationDelivery::segment_path(
                        delivery_base_path, expected.segment_index);
                if (!path)
                    return failure(
                        FileStatus::InvalidConfiguration, std::move(graph),
                        catalog_index, expected.segment_index, verified);
                const auto inspected =
                    SegmentedInterpretationDelivery::inspect(
                        *path, expected.segment_index, expected.state,
                        expected.previous_segment_digest,
                        limits.catalog.delivery);
                if (inspected.status != SegmentedDeliveryStatus::Complete ||
                    !inspected.descriptor)
                    return failure(
                        map_status(inspected.status), std::move(graph),
                        catalog_index, expected.segment_index, verified);
                if (*inspected.descriptor != expected)
                    return failure(
                        FileStatus::SegmentDescriptorMismatch,
                        std::move(graph), catalog_index,
                        expected.segment_index, verified);
                ++verified;
            }
        }
        DeliveryCatalogChainFileVerification result;
        result.status = FileStatus::Complete;
        result.graph = std::move(graph);
        result.segments_verified = verified;
        return result;
    } catch (...) {
        return failure(FileStatus::SegmentIoError);
    }
}

}  // namespace core::interpretation
