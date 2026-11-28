#pragma once

#include <qcode/core/message.h>
#include <qcode/vision/image_fit.h>
#include <qcode/core/tool.h>

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace qcode {

// Pixel size read from a file header, never from a decoded pixel buffer.
struct ImageSize {
  int width{0};
  int height{0};
  long long pixels() const {
    return static_cast<long long>(width) * static_cast<long long>(height);
  }
};

// `image` tool: loads a local png/jpeg/webp/gif so a vision model can see it.
//
// Success result (stored and persisted as-is): {path, mime_type, size_bytes,
// data (base64)}. It never reaches a provider in that form:
// ProviderTransform::lift_tool_result_images turns it into a short text tool
// result plus a typed user ImageContentPart, which every request builder
// already serializes. Failures throw, so they surface as is_error results.
//
// A single image keeps that flat shape. Loading several at once returns
// {images: [<one image object each>], errors: [...]}: one round trip instead
// of N, and a batch where one bad path does not throw away the rest. Callers
// that must handle both read entries() rather than poking fields directly.
class ImageTool {
 public:
  // Base64 of this stays under Anthropic's 5 MB per-image limit.
  static constexpr size_t kMaxBytes = 3'750'000;

  // Longest side any vision provider accepts. Anthropic rejects an image
  // wider or taller than this outright, so the tool refuses it here instead
  // of letting the turn die on a provider 400.
  static constexpr int kMaxDimension = 8000;

  // Longest side Anthropic's docs recommend; above this a model is billed for
  // pixels it does not need and small text turns to mush. Requests are fitted
  // to this before they are sent (see qcode/vision/image_fit.h).
  static constexpr int kRecommendedDimension = kMaxVisionImageSide;

  // Images one call may load. Every image in the history is resent on every
  // later turn, so an unbounded batch is a request the provider will reject
  // and a context bill nobody agreed to.
  static constexpr std::size_t kMaxImagesPerCall = 8;

  static Tool definition();
  static JsonValue execute(const JsonValue& args,
                           const ToolExecutionContext& context);

  // Loads exactly one file and throws ToolError on any problem. `execute`
  // wraps this so one bad path in a batch does not discard the good ones.
  static JsonValue load_one(const std::string& path,
                            const ToolExecutionContext& context);

  // True for a successful image tool result (either shape `execute` returns).
  static bool is_image_result(const ToolResultContentPart& part);
  // The per-image objects inside a result: the result itself for the flat
  // single-image shape, or each element of "images" for the batch shape.
  // Pointers stay valid as long as `result` does.
  static std::vector<const JsonValue*> entries(const JsonValue& result);
  // Same, over a result the caller owns: lets the lift move each payload
  // into the outgoing message instead of copying megabytes.
  static std::vector<JsonValue*> mutable_entries(JsonValue& result);
  // "Loaded image a.png (image/png, 1024 bytes, 800x600)" for an image
  // result. The dimensions are omitted for results stored by an older build.
  static std::string summary(const JsonValue& result);

  // MIME type from magic bytes; empty unless png/jpeg/webp/gif.
  static std::string detect_mime_type(std::string_view data);
  // Pixel size from the header alone (png/gif/jpeg/webp), no decode and no
  // image library. Unset unless detect_mime_type(data) returned a type.
  static std::optional<ImageSize> dimensions(std::string_view data);
  // png/jpeg/webp/gif: the formats every vision provider accepts.
  static bool is_supported_mime_type(std::string_view mime_type);
  static std::string base64_encode(std::string_view in);
};

}  // namespace qcode
