#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>

namespace qcode {
namespace providers {

// Payload-sized first-event timeout for streaming requests.
//
// Providers do not send response headers until they have ingested the prompt.
// A request carrying many images can be 10+ MB and sit in an upstream queue
// long enough to trip the ordinary inter-event idle timeout, even though the
// request is healthy. Give the wait for the first headers/byte a budget that
// scales with the body size, while later gaps between events keep the plain
// per-event timeout enforced by the stream implementation.
inline constexpr std::size_t kTimeoutBytesPerMegabyte = 1024 * 1024;
inline constexpr std::chrono::seconds kFirstEventTimeoutPerMegabyte{30};
inline constexpr std::chrono::seconds kMaxFirstEventTimeout{300};

// `base` is the configured per-event timeout (default or
// QCODE_STREAM_EVENT_TIMEOUT_SEC). Returns base + 30 s per whole/partial MB of
// `request_bytes`, capped at 300 s; an explicitly configured base above the
// cap is returned unchanged rather than shortened.
inline std::chrono::seconds first_event_timeout_for_payload(
    std::chrono::seconds base, std::size_t request_bytes) {
  if (base <= std::chrono::seconds::zero()) return base;
  // One extra megabyte's worth of patience if the body is not MB-aligned.
  const std::size_t megabytes =
      (request_bytes + kTimeoutBytesPerMegabyte - 1) / kTimeoutBytesPerMegabyte;
  const auto scaled = base + kFirstEventTimeoutPerMegabyte *
                                 static_cast<std::chrono::seconds::rep>(megabytes);
  if (scaled > kMaxFirstEventTimeout) {
    return base > kMaxFirstEventTimeout ? base : kMaxFirstEventTimeout;
  }
  return scaled;
}

// Read timeout for the streaming socket, derived from the consumer's idle limit.
//
// The transport must notice a dead connection before the consumer gives up on
// the stream: otherwise the transport's retry (which runs only while no content
// has been pushed) lands after the consumer has already abandoned the step.
// Returns min(`read_cap`, idle_limit - 15 s), never below 30 s. `read_cap` is
// the ordinary socket read timeout (120 s for Anthropic streams).
inline std::chrono::seconds stream_read_timeout_for_idle_limit(
    std::chrono::seconds idle_limit,
    std::chrono::seconds read_cap = std::chrono::seconds(120)) {
  constexpr std::chrono::seconds kMargin{15};
  constexpr std::chrono::seconds kFloor{30};
  const auto from_idle = idle_limit - kMargin;
  return std::max(kFloor, std::min(read_cap, from_idle));
}

}  // namespace providers
}  // namespace qcode
