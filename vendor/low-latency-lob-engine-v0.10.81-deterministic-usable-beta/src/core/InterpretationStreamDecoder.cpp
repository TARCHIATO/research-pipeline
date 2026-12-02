// Implementation intentionally lives in a separate translation unit so the
// stream transport does not duplicate framing or consumer state logic.
#include "core/InterpretationStreamDecoder.h"

#include <limits>
#include <new>
#include <stdexcept>

namespace core::interpretation {

InterpretationStreamDecoder::InterpretationStreamDecoder()
    : InterpretationStreamDecoder(Config{}) {}

InterpretationStreamDecoder::InterpretationStreamDecoder(Config config)
    : config_(config), consumer_(config.consumer),
      delivery_(config.delivery_sink) {
    if (config_.maximum_buffer_bytes < ProtocolCodec::frame_header_size ||
        config_.maximum_buffer_bytes >
            static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max())) {
        throw std::invalid_argument("invalid interpretation stream buffer limit");
    }
    buffer_.reserve(config_.maximum_buffer_bytes);
}

StreamConsumeResult InterpretationStreamDecoder::push(
    std::span<const std::uint8_t> bytes) {
    StreamConsumeResult result{};
    result.bytes_buffered = buffer_.size();
    if (closed_ || failed_) {
        result.error = StreamError::Closed;
        result.fatal = true;
        return result;
    }
    if (bytes.size() > config_.maximum_buffer_bytes - buffer_.size()) {
        failed_ = true;
        consumer_.request_resynchronization();
        delivery_.fail_generation();
        result.error = StreamError::BufferLimitExceeded;
        result.resync_required = true;
        result.fatal = true;
        return result;
    }
    try {
        buffer_.insert(buffer_.end(), bytes.begin(), bytes.end());
    } catch (const std::bad_alloc&) {
        failed_ = true;
        consumer_.request_resynchronization();
        delivery_.fail_generation();
        result.error = StreamError::BufferLimitExceeded;
        result.resync_required = true;
        result.fatal = true;
        return result;
    }

    while (!buffer_.empty()) {
        const auto decoded = ProtocolCodec::decode_one(buffer_);
        if (decoded.error == DecodeError::Truncated) break;
        ++result.frames_decoded;
        if (!decoded) {
            failed_ = true;
            consumer_.request_resynchronization();
            delivery_.fail_generation();
            result.error = StreamError::MalformedFrame;
            result.resync_required = true;
            result.fatal = true;
            break;
        }

        const auto consumed = consumer_.consume(buffer_);
        if (consumed.consumed == 0 || consumed.consumed > buffer_.size()) {
            failed_ = true;
            consumer_.request_resynchronization();
            delivery_.fail_generation();
            result.error = StreamError::ConsumerRejected;
            result.resync_required = true;
            result.fatal = true;
            break;
        }
        buffer_.erase(buffer_.begin(), buffer_.begin() +
                      static_cast<std::ptrdiff_t>(consumed.consumed));
        if (consumed.accepted) {
            ++result.frames_accepted;
            if (!delivery_.deliver_stream(decoded.type, *decoded.payload)) {
                failed_ = true;
                consumer_.request_resynchronization();
                result.error = StreamError::DeliveryRejected;
                result.resync_required = true;
                result.fatal = true;
                break;
            }
        } else {
            ++result.frames_rejected;
            if (delivery_.status().state == DeliveryState::Snapshot)
                delivery_.fail_generation();
        }
        result.resync_required = result.resync_required ||
                                 consumed.resync_required;
    }
    result.bytes_buffered = buffer_.size();
    return result;
}

void InterpretationStreamDecoder::reset() {
    if (closed_) return;
    consumer_ = InterpretationConsumer(config_.consumer);
    delivery_.reset();
    buffer_.clear();
    failed_ = false;
}

void InterpretationStreamDecoder::close() noexcept {
    closed_ = true;
    buffer_.clear();
    consumer_.close();
    delivery_.close();
}

}  // namespace core::interpretation
