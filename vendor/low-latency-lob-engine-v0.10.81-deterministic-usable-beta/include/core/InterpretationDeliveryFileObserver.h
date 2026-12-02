#ifndef CORE_INTERPRETATION_DELIVERY_FILE_OBSERVER_H
#define CORE_INTERPRETATION_DELIVERY_FILE_OBSERVER_H

#include <cstdint>

namespace core::interpretation {

// Test-only deterministic seam. Production configuration deliberately has no
// mechanism for installing an observer.
enum class DeliveryFileOperation : std::uint8_t {
    FileCreateSync,
    ParentDirectorySync,
    RecordWrite,
    LiveCommitSync,
    TransactionCommitSync,
    AbortTruncate,
    AbortSync,
    RepairTruncate,
    RepairSync,
    FinalSync,
};

enum class DeliveryFileBoundary : std::uint8_t {
    FileCreated,
    ParentDirectorySynced,
    RecordWritten,
    LiveCommitted,
    TransactionCommitted,
    TransactionTruncated,
    TransactionAborted,
    TailRepairTruncated,
    TailRepaired,
    FinalSynchronized,
};

class IInterpretationDeliveryFileObserver {
public:
    virtual ~IInterpretationDeliveryFileObserver() = default;

    virtual void reached(DeliveryFileBoundary boundary) noexcept = 0;
    [[nodiscard]] virtual bool fail(DeliveryFileOperation operation) noexcept {
        (void)operation;
        return false;
    }
};

}  // namespace core::interpretation

#endif
