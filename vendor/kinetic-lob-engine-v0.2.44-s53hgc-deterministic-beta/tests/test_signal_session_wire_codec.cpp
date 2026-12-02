#include "kinetic/signal/SignalSessionWireCodec.h"

#include <array>
#include <cassert>
#include <cstddef>
#include <span>

namespace {

void refreshPayloadChecksum(
    kinetic::signal::SignalSessionWireFrame &frame) noexcept {
  std::uint32_t hash = 2'166'136'261U;
  for (std::size_t index = kinetic::signal::kSignalSessionWireHeaderBytes;
       index < frame.size(); ++index) {
    hash ^= std::to_integer<std::uint8_t>(frame[index]);
    hash *= 16'777'619U;
  }
  for (std::size_t index = 0U; index < 4U; ++index) {
    frame[12U + index] = static_cast<std::byte>((hash >> (index * 8U)) & 0xFFU);
  }
}

} // namespace

int main() {
  using namespace kinetic::signal;
  static_assert(kSignalSessionWireFrameBytes == 64U);

  SignalSessionSender sender{};
  SignalSessionReceiver receiver{};
  const auto offered = sender.prepareOffer(9U, 11U, 3U, 101U, 202U);
  assert(offered.status == SignalSessionStatus::OfferPrepared);

  SignalSessionWireFrame offer_frame{};
  assert(encodeSignalSessionWire(offered.offer, offer_frame).valid());
  SignalSessionOffer decoded_offer{};
  assert(decodeSignalSessionWire(offer_frame, decoded_offer).valid());
  assert(decoded_offer.session_id == 9U);
  assert(decoded_offer.transport_generation == 11U);
  assert(decoded_offer.output_epoch == 3U);
  assert(decoded_offer.last_publication_sequence == 101U);
  assert(decoded_offer.last_kinetic_sequence == 202U);

  const auto acknowledged = receiver.acceptOffer(decoded_offer, 11U);
  assert(acknowledged.status == SignalSessionStatus::AckPrepared);
  SignalSessionWireFrame ack_frame{};
  assert(encodeSignalSessionWire(acknowledged.ack, ack_frame).valid());
  SignalSessionAck decoded_ack{};
  assert(decodeSignalSessionWire(ack_frame, decoded_ack).valid());
  const auto committed = sender.acceptAck(decoded_ack);
  assert(committed.status == SignalSessionStatus::CommitPrepared);

  SignalSessionWireFrame commit_frame{};
  assert(encodeSignalSessionWire(committed.commit, commit_frame).valid());
  SignalSessionCommit decoded_commit{};
  assert(decodeSignalSessionWire(commit_frame, decoded_commit).valid());
  assert(receiver.acceptCommit(decoded_commit).active());
  assert(sender.confirmCommitDelivered().active());

  SignalSessionWireFrame untouched{};
  untouched.fill(std::byte{0xA5});
  const auto expected_untouched = untouched;
  auto invalid_offer = offered.offer;
  invalid_offer.checksum ^= 1U;
  assert(encodeSignalSessionWire(invalid_offer, untouched).status ==
         SignalSessionWireCodecStatus::InvalidNativeMessage);
  assert(untouched == expected_untouched);

  SignalSessionOffer offer_sentinel = decoded_offer;
  offer_sentinel.session_id = 999U;
  assert(decodeSignalSessionWire(
             std::span<const std::byte>(offer_frame.data(), 8U), offer_sentinel)
             .status == SignalSessionWireCodecStatus::BufferTooSmall);
  assert(offer_sentinel.session_id == 999U);
  std::array<std::byte, kSignalSessionWireFrameBytes + 1U> oversized{};
  assert(decodeSignalSessionWire(oversized, offer_sentinel).status ==
         SignalSessionWireCodecStatus::SizeMismatch);

  auto malformed = offer_frame;
  malformed[0] ^= std::byte{1U};
  assert(decodeSignalSessionWire(malformed, offer_sentinel).status ==
         SignalSessionWireCodecStatus::InvalidMagic);
  malformed = offer_frame;
  malformed[6] = static_cast<std::byte>(SignalSessionWireType::Ack);
  assert(decodeSignalSessionWire(malformed, offer_sentinel).status ==
         SignalSessionWireCodecStatus::UnexpectedMessageType);
  malformed = offer_frame;
  malformed[7] = std::byte{1U};
  assert(decodeSignalSessionWire(malformed, offer_sentinel).status ==
         SignalSessionWireCodecStatus::UnsupportedFlags);
  malformed = offer_frame;
  malformed.back() ^= std::byte{1U};
  assert(decodeSignalSessionWire(malformed, offer_sentinel).status ==
         SignalSessionWireCodecStatus::PayloadChecksumMismatch);
  malformed = offer_frame;
  malformed[60U] ^= std::byte{1U};
  refreshPayloadChecksum(malformed);
  assert(decodeSignalSessionWire(malformed, offer_sentinel).status ==
         SignalSessionWireCodecStatus::SemanticChecksumMismatch);

  auto malformed_ack = ack_frame;
  malformed_ack[40U] = std::byte{1U};
  refreshPayloadChecksum(malformed_ack);
  assert(decodeSignalSessionWire(malformed_ack, decoded_ack).status ==
         SignalSessionWireCodecStatus::NonZeroReserved);
  assert(decodeSignalSessionWire(offer_frame, decoded_ack).status ==
         SignalSessionWireCodecStatus::UnexpectedMessageType);
  return 0;
}
