#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace qcode {

// Longest side of an image qcode sends to a vision provider.
//
// Anthropic accepts 8000 px for a single image, but drops to 3000 px once a
// request carries many images ("At least one of the image dimensions exceed
// max allowed size for many-image requests"), and every provider shrinks a
// large image internally (Anthropic bills an image at ~1568 px on a side).
// A long conversation resends its whole image history on every turn, so one
// oversized screenshot pasted early would otherwise 400 every later turn.
inline constexpr int kMaxVisionImageSide = 1568;

// Images one request may carry. Anthropic allows 100 per request, but tightens
// its size limits once a request has more than 20; older images rarely matter
// and each one costs ~1.6k tokens on every turn, so keep only the newest.
inline constexpr std::size_t kMaxImagesPerRequest = 20;

// A fitted image should not keep its (often huge) png payload just because its
// dimensions already fit: a 1568 px screenshot is still ~0.75 MB in base64, and
// twenty of them make a request Anthropic can take minutes to start. Anything
// above this base64 size is re-encoded as JPEG (quality ~85).
inline constexpr std::size_t kMaxVisionImageBase64Bytes = 600 * 1024;

// Total base64 image bytes one request may carry. The per-image re-encode above
// keeps normal history far below this; the budget is the hard backstop for
// images the encoder could not shrink.
inline constexpr std::size_t kMaxRequestImageBytes = 4 * 1024 * 1024;

struct FittedImage {
  std::string data;       // base64 of the image after fitting
  std::string mime_type;  // "image/png" or "image/jpeg"
  int width{0};
  int height{0};
};

// Decodes a base64 png/jpeg/gif image and, when a side is longer than
// `max_side`, re-encodes it with that side as the longest one and the aspect
// ratio preserved. Any image whose base64 payload exceeds
// `kMaxVisionImageBase64Bytes` is re-encoded as JPEG even when its dimensions
// already fit; when a downscaled png still exceeds that size it is re-encoded
// as JPEG too. JPEG is only used when it is smaller than the png.
//
// Returns nullopt when the image already fits (dimensions and size), when its
// format cannot be decoded (webp has no decoder here), or when the payload is
// not a usable image: callers keep the original payload in every one of those
// cases.
// Fitted payloads are cached per process, keyed by content, so resending the
// same history on later turns does not decode it again.
std::optional<FittedImage> fit_image_to_provider_limits(
    std::string_view base64_data, std::string_view mime_type,
    int max_side = kMaxVisionImageSide);

}  // namespace qcode
