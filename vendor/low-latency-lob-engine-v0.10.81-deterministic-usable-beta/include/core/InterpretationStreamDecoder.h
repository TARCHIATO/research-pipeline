#ifndef CORE_INTERPRETATION_STREAM_DECODER_H
#define CORE_INTERPRETATION_STREAM_DECODER_H

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/InterpretationConsumer.h"
#include "core/InterpretationDelivery.h"

namespace core::interpretation {

enum class StreamError : std::uint8_t {
    None,
    BufferLimitExceeded,
    MalformedFrame,
    ConsumerRejected,
    DeliveryRejected,
    Closed,
};

struct StreamConsumeResult final {
    std::size_t bytes_buffered = 0;
    std::size_t frames_decoded = 0;
    std::size_t frames_accepted = 0;
    std::size_t frames_rejected = 0;
    StreamError error = StreamError::None;
    bool resync_required = false;
    bool fatal = false;
};

// Converts arbitrary byte chunks from a stream transport into complete
// protocol frames. The decoder owns no authoritative book state; it delegates
// semantic validation to InterpretationConsumer and never waits for I/O.
class InterpretationStreamDecoder final {
public:
    struct Config final {
        InterpretationConsumer::Config consumer{};
        InterpretationDeliverySink* delivery_sink = nullptr;
        std::size_t maximum_buffer_bytes =
            ProtocolCodec::maximum_frame_size * 2u;
    };

    InterpretationStreamDecoder();
    explicit InterpretationStreamDecoder(Config config);

    [[nodiscard]] StreamConsumeResult push(
        std::span<const std::uint8_t> bytes);

    // Clears transport bytes and starts a fresh consumer generation. This is
    // intended for a new authenticated session, not for hiding a gap.
    void reset();
    void close() noexcept;

    [[nodiscard]] bool closed() const noexcept { return closed_; }
    [[nodiscard]] bool failed() const noexcept { return failed_; }
    [[nodiscard]] std::size_t buffered_bytes() const noexcept {
        return buffer_.size();
    }
    [[nodiscard]] const InterpretationConsumer& consumer() const noexcept {
        return consumer_;
    }
    [[nodiscard]] InterpretationConsumer& consumer() noexcept {
        return consumer_;
    }
    [[nodiscard]] const InterpretationDeliveryCoordinator& delivery()
        const noexcept {
        return delivery_;
    }
    [[nodiscard]] InterpretationDeliveryCoordinator& delivery() noexcept {
        return delivery_;
    }

private:
    Config config_;
    InterpretationConsumer consumer_;
    InterpretationDeliveryCoordinator delivery_;
    std::vector<std::uint8_t> buffer_;
    bool closed_ = false;
    bool failed_ = false;
};

}  // namespace core::interpretation

#endif
