#include <qcode/vision/image_fit.h>

#include <qcode/tools/image_tool.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

// Vendored single-header decoders; they are third-party code, so silence the
// warnings project sources are held to rather than patching them.
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wtype-limits"
#pragma GCC diagnostic ignored "-Wmisleading-indentation"
#pragma GCC diagnostic ignored "-Wpedantic"
#endif
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_GIF
#include "stb_image.h"
#define STB_IMAGE_RESIZE_IMPLEMENTATION
#include "stb_image_resize2.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace qcode {
namespace {

// Anything beyond this is not a screenshot; refuse it instead of allocating a
// decode buffer for a malformed or hostile payload.
constexpr std::size_t kMaxBase64Input = 64u * 1024u * 1024u;

// Length of the base64 encoding of `n` raw bytes (with padding).
constexpr std::size_t base64_length(std::size_t n) { return (n + 2) / 3 * 4; }

// Enough bytes to hold a png/gif/webp header or a jpeg frame header that
// follows a realistic EXIF block, without decoding a whole payload just to
// find out that it already fits.
constexpr std::size_t kHeaderProbeBytes = 64 * 1024;

constexpr std::size_t kCacheEntries = 16;

int base64_value(unsigned char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

std::string decode_base64(std::string_view in) {
  std::string out;
  out.reserve(in.size() / 4 * 3 + 3);
  std::uint32_t acc = 0;
  int bits = 0;
  for (unsigned char c : in) {
    if (c == '=') break;
    const int v = base64_value(c);
    if (v < 0) continue;  // whitespace inserted by some encoders
    acc = (acc << 6) | static_cast<std::uint32_t>(v);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<char>((acc >> bits) & 0xFF));
    }
  }
  return out;
}

std::uint64_t fnv1a64(std::string_view bytes, std::uint64_t hash) {
  for (unsigned char c : bytes) {
    hash ^= c;
    hash *= 1099511628211ull;
  }
  return hash;
}

std::optional<ImageSize> probe_dimensions(std::string_view base64_data) {
  const std::size_t take =
      std::min(base64_data.size(), (kHeaderProbeBytes / 3 + 1) * 4);
  const std::string header = decode_base64(base64_data.substr(0, take));
  auto size = ImageTool::dimensions(header);
  if (!size || size->width <= 0 || size->height <= 0) return std::nullopt;
  return size;
}

void append_bytes(void* context, void* data, int size) {
  static_cast<std::string*>(context)->append(static_cast<const char*>(data),
                                            static_cast<std::size_t>(size));
}

// Drop the alpha channel for jpeg output, compositing transparent pixels onto
// white instead of leaving them black. `rgba` holds `pixels` 4-byte texels.
void rgba_to_rgb(const unsigned char* rgba, std::size_t pixels,
                 std::vector<unsigned char>& rgb) {
  const std::size_t bytes = pixels * 4;
  rgb.resize(pixels * 3);
  for (std::size_t src = 0, dst = 0; src + 3 < bytes; src += 4, dst += 3) {
    const unsigned a = rgba[src + 3];
    for (int c = 0; c < 3; ++c) {
      const unsigned v = rgba[src + static_cast<std::size_t>(c)];
      rgb[dst + static_cast<std::size_t>(c)] =
          static_cast<unsigned char>((v * a + 255u * (255u - a)) / 255u);
    }
  }
}

std::optional<FittedImage> fit_now(std::string_view base64_data,
                                   std::string_view mime_type, int max_side) {
  if (base64_data.size() > kMaxBase64Input) return std::nullopt;

  const std::string raw = decode_base64(base64_data);
  if (raw.empty()) return std::nullopt;
  const auto size = ImageTool::dimensions(raw);
  if (!size || size->width <= 0 || size->height <= 0) return std::nullopt;

  const bool needs_resize = std::max(size->width, size->height) > max_side;
  // Already small enough in both dimensions and bytes: leave it untouched.
  if (!needs_resize && base64_data.size() <= kMaxVisionImageBase64Bytes) {
    return std::nullopt;
  }

  int width = 0, height = 0, channels = 0;
  stbi_uc* pixels = stbi_load_from_memory(
      reinterpret_cast<const stbi_uc*>(raw.data()),
      static_cast<int>(raw.size()), &width, &height, &channels, 4);
  if (!pixels) return std::nullopt;  // e.g. webp: no decoder here

  int out_width = width;
  int out_height = height;
  std::vector<unsigned char> scaled;
  const unsigned char* rgba = pixels;
  if (needs_resize) {
    const int longest = std::max(width, height);
    out_width = std::max(
        1, static_cast<int>(std::lround(static_cast<double>(width) * max_side / longest)));
    out_height = std::max(
        1, static_cast<int>(std::lround(static_cast<double>(height) * max_side / longest)));
    scaled.resize(static_cast<std::size_t>(out_width) * out_height * 4);
    if (!stbir_resize_uint8_srgb(pixels, width, height, 0, scaled.data(),
                                 out_width, out_height, 0, STBIR_RGBA)) {
      stbi_image_free(pixels);
      return std::nullopt;
    }
    rgba = scaled.data();
  }

  const bool from_jpeg = mime_type == "image/jpeg";
  std::string encoded;
  std::string out_mime;
  if (from_jpeg) {
    // A re-encode of an already-fitting image only exists to shrink it, so use
    // the smaller quality; a downscale can afford the sharper quality.
    stbi_write_jpg_to_func(append_bytes, &encoded, out_width, out_height, 4,
                           rgba, needs_resize ? 92 : 85);
    out_mime = "image/jpeg";
    // Re-encoding a jpeg rarely shrinks it; keep the original when it does not.
    if (encoded.empty() || encoded.size() >= raw.size()) {
      stbi_image_free(pixels);
      return std::nullopt;
    }
  } else {
    stbi_write_png_to_func(append_bytes, &encoded, out_width, out_height, 4,
                           rgba, out_width * 4);
    out_mime = "image/png";
    if (base64_length(encoded.size()) > kMaxVisionImageBase64Bytes) {
      // A png of a screenshot or photo can be far larger than a jpeg of the
      // same pixels. Keep the jpeg only when it actually shrinks the payload.
      std::vector<unsigned char> rgb;
      rgba_to_rgb(rgba, static_cast<std::size_t>(out_width) * out_height, rgb);
      std::string jpeg;
      stbi_write_jpg_to_func(append_bytes, &jpeg, out_width, out_height, 3,
                             rgb.data(), 85);
      if (!jpeg.empty() && jpeg.size() < encoded.size()) {
        encoded = std::move(jpeg);
        out_mime = "image/jpeg";
      }
    }
  }
  stbi_image_free(pixels);
  if (encoded.empty()) return std::nullopt;
  // Never hand back a larger payload than the caller already has: stb's png
  // encoder compresses worse than most encoders, and the jpeg fallback may not
  // win for a particular image. Keeping the original is always safe.
  if (!needs_resize && encoded.size() >= raw.size()) return std::nullopt;

  return FittedImage{ImageTool::base64_encode(encoded), std::move(out_mime),
                     out_width, out_height};
}

struct FitCache {
  std::mutex mutex;
  std::unordered_map<std::uint64_t, std::optional<FittedImage>> entries;
  std::deque<std::uint64_t> order;
};

FitCache& cache() {
  static FitCache instance;
  return instance;
}

std::uint64_t cache_key(std::string_view mime_type,
                        std::string_view base64_data, int max_side) {
  std::uint64_t hash = fnv1a64(mime_type, 1469598103934665603ull);
  hash = fnv1a64(base64_data, hash);
  hash ^= static_cast<std::uint64_t>(max_side) * 1099511628211ull;
  return hash;
}

}  // namespace

std::optional<FittedImage> fit_image_to_provider_limits(
    std::string_view base64_data, std::string_view mime_type, int max_side) {
  if (max_side <= 0 || base64_data.empty()) return std::nullopt;

  // Fast path: the header says the dimensions already fit and the payload is
  // below the re-encode threshold, so neither the rest of the payload nor the
  // cache is needed.
  if (auto size = probe_dimensions(base64_data)) {
    if (std::max(size->width, size->height) <= max_side &&
        base64_data.size() <= kMaxVisionImageBase64Bytes) {
      return std::nullopt;
    }
  }

  const std::uint64_t key = cache_key(mime_type, base64_data, max_side);
  {
    std::lock_guard<std::mutex> lock(cache().mutex);
    const auto it = cache().entries.find(key);
    if (it != cache().entries.end()) return it->second;
  }

  std::optional<FittedImage> fitted = fit_now(base64_data, mime_type, max_side);
  {
    std::lock_guard<std::mutex> lock(cache().mutex);
    auto& entries = cache().entries;
    auto& order = cache().order;
    if (entries.size() >= kCacheEntries && !order.empty()) {
      entries.erase(order.front());
      order.pop_front();
    }
    entries.emplace(key, fitted);
    order.push_back(key);
  }
  return fitted;
}

}  // namespace qcode
