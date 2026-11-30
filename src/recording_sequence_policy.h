#pragma once

#include <cstdint>

namespace etcap {

// UVC sequence numbers may wrap at UINT32_MAX. A zero or backward jump of at least half the
// sequence space is instead treated as a stream restart, which makes recording-frame identities
// ambiguous inside one session.
inline bool recordingSequenceContinues(std::uint32_t previous, std::uint32_t current) noexcept {
  const std::uint32_t delta = current - previous;
  return delta != 0U && delta < 0x80000000U;
}

} // namespace etcap
