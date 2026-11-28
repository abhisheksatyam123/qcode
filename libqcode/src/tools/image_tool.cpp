#include <qcode/tools/image_tool.h>

#include <qcode/core/logger.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>

namespace qcode {

std::string ImageTool::base64_encode(std::string_view in) {
  static const char* kAlphabet =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve(((in.size() + 2) / 3) * 4);
  int val = 0;
  int valb = -6;
  for (unsigned char c : in) {
    val = (val << 8) + c;
    valb += 8;
    while (valb >= 0) {
      out.push_back(kAlphabet[(val >> valb) & 0x3F]);
      valb -= 6;
    }
  }
  if (valb > -6) {
    out.push_back(kAlphabet[((val << 8) >> (valb + 8)) & 0x3F]);
  }
  while (out.size() % 4) {
    out.push_back('=');
  }
  return out;
}

// Only formats every vision provider accepts. Anything else (svg, bmp, ...)
// would be persisted in the session and 400 every later request.
std::string ImageTool::detect_mime_type(std::string_view data) {
  if (data.starts_with("\x89PNG\r\n\x1a\n")) return "image/png";
  if (data.starts_with("\xFF\xD8\xFF")) return "image/jpeg";
  if (data.starts_with("GIF87a") || data.starts_with("GIF89a")) return "image/gif";
  if (data.size() >= 12 && data.starts_with("RIFF") &&
      data.substr(8, 4) == "WEBP") {
    return "image/webp";
  }
  return {};
}

namespace {

// Big/little endian readers over a byte range. The buffers are untrusted
// file bytes, so every read is bounds checked by the caller's size test.
uint32_t be16(const std::string_view d, std::size_t off) {
  return (static_cast<uint32_t>(static_cast<unsigned char>(d[off])) << 8) |
         static_cast<uint32_t>(static_cast<unsigned char>(d[off + 1]));
}

uint32_t be32(const std::string_view d, std::size_t off) {
  return (static_cast<uint32_t>(static_cast<unsigned char>(d[off])) << 24) |
         (static_cast<uint32_t>(static_cast<unsigned char>(d[off + 1])) << 16) |
         (static_cast<uint32_t>(static_cast<unsigned char>(d[off + 2])) << 8) |
         static_cast<uint32_t>(static_cast<unsigned char>(d[off + 3]));
}

uint32_t le16(const std::string_view d, std::size_t off) {
  return static_cast<uint32_t>(static_cast<unsigned char>(d[off])) |
         (static_cast<uint32_t>(static_cast<unsigned char>(d[off + 1])) << 8);
}

// Container headers are attacker-controlled: a crafted 32-bit png field can
// exceed int range, and the narrowing would wrap negative and slip past the
// limit check below. Every value this large is refused anyway, so clamp into a
// range the comparison can actually see.
int dim_from_bits(uint32_t v) {
  return v > 100'000u ? 100'000 : static_cast<int>(v);
}

uint32_t le24(const std::string_view d, std::size_t off) {
  return static_cast<uint32_t>(static_cast<unsigned char>(d[off])) |
         (static_cast<uint32_t>(static_cast<unsigned char>(d[off + 1])) << 8) |
         (static_cast<uint32_t>(static_cast<unsigned char>(d[off + 2])) << 16);
}


// Animated gif: walk the block structure and count image descriptors. A
// single-frame gif has exactly one. Providers decode frame 1 only, so an
// animation is bytes nobody will see.
bool gif_is_animated(std::string_view d) {
  // header(6) + logical screen descriptor(7), then an optional global colour
  // table, then a chain of blocks.
  if (d.size() < 13) return false;
  std::size_t i = 13;
  const unsigned char packed = static_cast<unsigned char>(d[10]);
  if (packed & 0x80) {  // global colour table present
    i += 3u << ((packed & 0x07) + 1);  // 3 bytes per entry
    if (i > d.size()) return false;
  }
  int frames = 0;
  while (i < d.size()) {
    // 0xFF is legal padding before a block introducer.
    while (i < d.size() && static_cast<unsigned char>(d[i]) == 0xFF) ++i;
    if (i >= d.size()) break;
    const unsigned char introducer = static_cast<unsigned char>(d[i]);
    if (introducer == 0x3B) break;  // trailer
    if (introducer == 0x21) {       // extension: label + sub-blocks
      if (i + 2 > d.size()) break;
      i += 2;
    } else if (introducer == 0x2C) {  // image descriptor
      if (++frames > 1) return true;
      // introducer(1) + descriptor(9). The descriptor's packed byte may
      // announce a per-frame local colour table, which sits before the LZW
      // minimum code size byte and the image data.
      if (i + 10 > d.size()) break;
      const unsigned char packed = static_cast<unsigned char>(d[i + 9]);
      std::size_t next = i + 10;
      if (packed & 0x80) next += 3u << ((packed & 0x07) + 1);
      if (next + 1 > d.size()) break;
      i = next + 1;  // skip the LZW minimum code size byte
    } else {
      return false;  // not a block chain we understand; assume not animated
    }
    // Sub-blocks: a length byte then that many bytes, until a zero length.
    while (i < d.size()) {
      const std::size_t len = static_cast<unsigned char>(d[i]);
      if (len == 0) {
        ++i;
        break;
      }
      i += len + 1;
      if (i > d.size()) return frames > 1;
    }
  }
  return frames > 1;
}

// EXIF orientation from a jpeg APP1 segment. Phone photos are stored in the
// sensor's orientation with a tag saying how to turn them upright; a provider
// ignores that tag and sees the raw pixels, so a portrait shot arrives on its
// side. 1 means upright; everything else is worth telling the model about.
int jpeg_exif_orientation(std::string_view d) {
  std::size_t i = 2;
  while (i + 4 <= d.size()) {
    if (static_cast<unsigned char>(d[i]) != 0xFF) {
      ++i;
      continue;
    }
    std::size_t m = i + 1;
    while (m < d.size() && static_cast<unsigned char>(d[m]) == 0xFF) ++m;
    if (m >= d.size()) return 1;
    const unsigned marker = static_cast<unsigned char>(d[m]);
    if (marker == 0xD9 || marker == 0xDA) return 1;  // no more metadata
    if (marker == 0x01 || marker == 0xD8 ||
        (marker >= 0xD0 && marker <= 0xD7)) {
      i = m + 1;
      continue;
    }
    if (m + 3 > d.size()) return 1;
    const std::size_t seg_len = be16(d, m + 1);
    if (seg_len < 2) return 1;
    // APP1 "Exif\0\0" then a TIFF header.
    // APP1 payload starts with the 6-byte identifier "Exif\0\0". Compared
    // byte by byte: as a C literal that string is only 4 bytes long.
    const bool is_exif = m + 17 <= d.size() && d[m + 3] == 'E' &&
                         d[m + 4] == 'x' && d[m + 5] == 'i' && d[m + 6] == 'f' &&
                         d[m + 7] == '\0' && d[m + 8] == '\0';
    if (marker == 0xE1 && is_exif) {
      const std::size_t tiff = m + 9;
      const bool little = d[tiff] == 'I' && d[tiff + 1] == 'I';
      const bool big = d[tiff] == 'M' && d[tiff + 1] == 'M';
      if (!little && !big) return 1;
      const auto u16 = [&](std::size_t off) {
        return little ? le16(d, off) : (be16(d, off));
      };
      const auto u32 = [&](std::size_t off) {
        return little ? (static_cast<uint32_t>(le16(d, off)) |
                         (static_cast<uint32_t>(le16(d, off + 2)) << 16))
                      : be32(d, off);
      };
      if (u16(tiff + 2) != 42) return 1;
      const std::size_t ifd = tiff + u32(tiff + 4);
      if (ifd + 2 > d.size()) return 1;
      const std::size_t entries = u16(ifd);
      for (std::size_t e = 0; e < entries; ++e) {
        const std::size_t entry = ifd + 2 + e * 12;
        if (entry + 12 > d.size()) return 1;
        if (u16(entry) != 0x0112) continue;  // Orientation
        const int value = static_cast<int>(u16(entry + 8));
        return value >= 1 && value <= 8 ? value : 1;
      }
      return 1;
    }
    i = m + 1 + seg_len;
  }
  return 1;
}

// How the stored pixels must be turned to display upright.
std::string_view orientation_note(int orientation) {
  switch (orientation) {
    case 2: return "mirrored left-right";
    case 3: return "rotated 180 degrees";
    case 4: return "mirrored top-bottom";
    case 5: return "mirrored and rotated";
    case 6: return "rotated 90 degrees";
    case 7: return "mirrored and rotated";
    case 8: return "rotated 270 degrees";
    default: return {};
  }
}

}  // namespace

// Pixel size straight out of the container header: png IHDR, gif logical
// screen descriptor, the first jpeg SOFn frame header, or the webp VP8X /
// VP8 / VP8L chunk. Costs a few byte comparisons and never decodes pixels,
// which is all the tool needs to tell the model what it is looking at and to
// refuse an image a provider would reject.
std::optional<ImageSize> ImageTool::dimensions(std::string_view data) {
  // png: 8-byte signature, then an IHDR chunk whose data starts at 16.
  if (data.size() >= 24 && data.starts_with("\x89PNG\r\n\x1a\n")) {
    return ImageSize{dim_from_bits(be32(data, 16)),
                     dim_from_bits(be32(data, 20))};
  }

  // gif: width/height follow the 6-byte header, little endian.
  if (data.size() >= 10 &&
      (data.starts_with("GIF87a") || data.starts_with("GIF89a"))) {
    return ImageSize{static_cast<int>(le16(data, 6)),
                     static_cast<int>(le16(data, 8))};
  }

  // webp: RIFF container, then a VP8X / VP8 / VP8L chunk.
  if (data.size() >= 16 && data.starts_with("RIFF") &&
      data.substr(8, 4) == "WEBP") {
    const std::string_view chunk = data.substr(12, 4);
    if (chunk == "VP8X") {  // 24-bit canvas size, stored as value - 1
      if (data.size() < 30) return std::nullopt;
      return ImageSize{static_cast<int>(le24(data, 24) + 1),
                       static_cast<int>(le24(data, 27) + 1)};
    }
    if (chunk == "VP8 ") {  // lossy: 14-bit dimensions after the frame tag
      if (data.size() < 30) return std::nullopt;
      return ImageSize{static_cast<int>(le16(data, 26) & 0x3FFF),
                       static_cast<int>(le16(data, 28) & 0x3FFF)};
    }
    if (chunk == "VP8L") {  // lossless: 14-bit width/minus-one, 14-bit height
      if (data.size() < 25) return std::nullopt;
      const unsigned b1 = static_cast<unsigned char>(data[21]);
      const unsigned b2 = static_cast<unsigned char>(data[22]);
      const unsigned b3 = static_cast<unsigned char>(data[23]);
      const unsigned b4 = static_cast<unsigned char>(data[24]);
      return ImageSize{static_cast<int>((b1 | ((b2 & 0x3F) << 8)) + 1),
                       static_cast<int>(((b2 >> 6) | (b3 << 2) |
                                         ((b4 & 0x0F) << 10)) + 1)};
    }
    return std::nullopt;
  }

  // jpeg: walk the marker segments to the first SOFn (frame header), which
  // carries the size. SOI, TEM and restart markers have no length; DHT (C4),
  // JPG (C8) and DAC (CC) share the SOF number range but are not frame
  // headers. EOI (D9) and SOS (DA) mean no frame header follows.
  if (data.size() >= 4 && data.starts_with("\xFF\xD8\xFF")) {
    std::size_t i = 2;
    while (i + 1 < data.size()) {
      if (static_cast<unsigned char>(data[i]) != 0xFF) {
        ++i;
        continue;
      }
      // 0xFF may be repeated as fill before the marker byte.
      std::size_t m = i + 1;
      while (m < data.size() && static_cast<unsigned char>(data[m]) == 0xFF) ++m;
      if (m >= data.size()) break;
      const unsigned marker = static_cast<unsigned char>(data[m]);
      if (marker == 0xD9 || marker == 0xDA) break;
      if (marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7) ||
          marker == 0xD8) {
        i = m + 1;
        continue;
      }
      if (m + 3 > data.size()) break;
      const std::size_t seg_len = be16(data, m + 1);
      if (seg_len < 2) break;
      if (marker >= 0xC0 && marker <= 0xCF && marker != 0xC4 &&
          marker != 0xC8 && marker != 0xCC) {
        // marker(1) length(2) precision(1) height(2) width(2)
        if (m + 8 > data.size()) break;
        return ImageSize{static_cast<int>(be16(data, m + 6)),
                         static_cast<int>(be16(data, m + 4))};
      }
      i = m + 1 + seg_len;
    }
  }

  return std::nullopt;
}

bool ImageTool::is_supported_mime_type(std::string_view mime_type) {
  return mime_type == "image/png" || mime_type == "image/jpeg" ||
         mime_type == "image/webp" || mime_type == "image/gif";
}

bool ImageTool::is_image_result(const ToolResultContentPart& part) {
  const auto& r = part.result;
  if (part.is_error || !r.is_object()) return false;
  if (!entries(r).empty()) return true;
  // A batch where every path failed still counts as an image result: it
  // holds the errors the model has to read.
  const auto images = r.find("images");
  return images != r.end() && images->is_array();
}

std::vector<JsonValue*> ImageTool::mutable_entries(JsonValue& result) {
  std::vector<JsonValue*> out;
  const auto images = result.find("images");
  if (images != result.end() && images->is_array()) {
    for (auto& image : *images) {
      if (image.is_object()) out.push_back(&image);
    }
    return out;
  }
  const auto data = result.find("data");
  const auto mime = result.find("mime_type");
  if (data != result.end() && data->is_string() && mime != result.end() &&
      mime->is_string()) {
    out.push_back(&result);
  }
  return out;
}

std::vector<const JsonValue*> ImageTool::entries(const JsonValue& result) {
  std::vector<const JsonValue*> out;
  if (!result.is_object()) return out;
  const auto images = result.find("images");
  if (images != result.end() && images->is_array()) {
    for (const auto& image : *images) {
      if (image.is_object()) out.push_back(&image);
    }
    return out;
  }
  // The flat single-image shape: the result is its own one entry.
  const auto data = result.find("data");
  const auto mime = result.find("mime_type");
  if (data != result.end() && data->is_string() && mime != result.end() &&
      mime->is_string()) {
    out.push_back(&result);
  }
  return out;
}

namespace {

// Tolerant accessors: a result written by an older build, or a partial one,
// must still render instead of throwing.
std::string one_path(const JsonValue& image) {
  return image.value("path", std::string("image"));
}
std::string one_mime(const JsonValue& image) {
  return image.value("mime_type", std::string());
}
std::uint64_t one_size(const JsonValue& image) {
  return image.value("size_bytes", std::uint64_t{0});
}

// One image's worth of text, shared by both result shapes.
std::string describe_one(const JsonValue& image) {
  std::string out = one_path(image) + " (" + one_mime(image) + ", " +
                    std::to_string(one_size(image)) + " bytes";
  // Width/height are absent from results written by an older build, and from
  // a container whose header did not yield them; the size is still useful.
  const int width = image.value("width", 0);
  const int height = image.value("height", 0);
  if (width > 0 && height > 0) {
    out += ", " + std::to_string(width) + "x" + std::to_string(height);
    // Stored at the size sent, so say what the original was: the model can
    // tell small text went missing, and the dimensions it reads about are the
    // ones in the pixels it is actually shown.
    const int original_width = image.value("original_width", 0);
    const int original_height = image.value("original_height", 0);
    if (original_width > 0 && original_height > 0 &&
        (original_width != width || original_height != height)) {
      out += ", downscaled from " + std::to_string(original_width) + "x" +
             std::to_string(original_height);
    }
  }
  out += ")";
  // An animation is billed and uploaded in full but decoded as frame 1, and a
  // jpeg's EXIF orientation tag is not applied by the provider, so say both
  // rather than let the model draw a wrong conclusion from sideways pixels.
  if (image.value("animated", false)) {
    out +=
        " [animated gif: only the first frame is visible, the rest of the "
        "file is not shown]";
  }
  const int orientation = image.value("orientation", 1);
  if (const std::string_view note = orientation_note(orientation);
      !note.empty()) {
    out += " [stored " + std::string(note) +
           ": shown as saved, so it may look sideways]";
  }
  return out;
}

}  // namespace

std::string ImageTool::summary(const JsonValue& result) {
  const std::vector<const JsonValue*> images = entries(result);
  const auto errors = result.find("errors");
  const bool has_errors = errors != result.end() && errors->is_array() &&
                          !errors->empty();

  std::string out = images.empty() ? "No image loaded" : "Loaded image";
  if (images.size() > 1) {
    out = "Loaded " + std::to_string(images.size()) + " images";
  }
  for (size_t i = 0; i < images.size(); ++i) {
    out += (i == 0 ? " " : ", ") + describe_one(*images[i]);
  }
  if (has_errors) {
    out += "; " + std::to_string(errors->size()) + " failed: ";
    for (size_t i = 0; i < errors->size(); ++i) {
      if (i > 0) out += "; ";
      out += (*errors)[i].is_string() ? (*errors)[i].get<std::string>()
                                     : (*errors)[i].dump();
    }
  }
  return out;
}

namespace {

// Everything the caller asked for, in order, de-duplicated.
std::vector<std::string> requested_paths(const JsonValue& args) {
  std::vector<std::string> paths;
  const auto take = [&paths](const std::string& p) {
    if (p.empty()) return;
    if (std::find(paths.begin(), paths.end(), p) == paths.end()) paths.push_back(p);
  };
  if (args.is_object()) {
    const auto one = args.find("path");
    if (one != args.end() && one->is_string()) take(one->get<std::string>());
    const auto many = args.find("paths");
    if (many != args.end() && many->is_array()) {
      for (const auto& item : *many) {
        if (item.is_string()) {
          take(item.get<std::string>());
        } else if (!item.is_null()) {
          throw ToolError("Every entry of 'paths' must be a string");
        }
      }
    }
  }
  return paths;
}

}  // namespace

// Loads one file into one result object. Throws ToolError with text the model
// can act on; the batch wrapper turns that into a per-path error line.
JsonValue ImageTool::load_one(const std::string& path,
                              const ToolExecutionContext& context) {
  namespace fs = std::filesystem;
  fs::path target(path);
  if (target.is_relative() && !context.workspace.empty()) {
    target = fs::path(context.workspace) / target;
  }

  std::error_code ec;
  // A directory is not a missing file. Telling the model "File not found"
  // sends it looking for a file that is already there, so name the real
  // problem instead.
  if (fs::is_directory(target, ec)) {
    throw ToolError("Not an image file: " + path +
                    " is a directory. Pass a png/jpeg/webp/gif file.");
  }
  if (!fs::exists(target, ec)) {
    throw ToolError("File not found: " + path);
  }
  if (!fs::is_regular_file(target, ec)) {
    throw ToolError("Not an image file: " + path +
                    " is not a regular file (fifo, socket or device).");
  }
  const auto size = fs::file_size(target, ec);
  if (ec) {
    throw ToolError("Could not read " + path +
                    " (permission denied or it disappeared).");
  }
  if (size == 0) {
    throw ToolError("Image file is empty: " + path);
  }
  // A hard raw cap only bounds the read and the decode buffer; the provider
  // byte limit is enforced below on the payload that is actually stored, so a
  // large png that fits down to a small one is still accepted.
  constexpr std::uintmax_t kMaxRawImageBytes = 25u * 1024u * 1024u;
  if (size > kMaxRawImageBytes) {
    throw ToolError("Image is " + std::to_string(size) + " bytes; the hard limit is " +
                    std::to_string(kMaxRawImageBytes) +
                    ". Downscale it first (e.g. `convert " + path +
                    " -resize " + std::to_string(kRecommendedDimension) + "x" +
                    std::to_string(kRecommendedDimension) + " smaller.png`) and "
                    "load that.");
  }

  std::string bytes(size, '\0');
  std::ifstream in(target, std::ios::binary);
  if (!in.read(bytes.data(), static_cast<std::streamsize>(size))) {
    throw ToolError("Could not read " + path);
  }

  const std::string mime = detect_mime_type(bytes);
  if (mime.empty()) {
    throw ToolError("Unsupported image format: " + path +
                    ". Supported: png, jpeg, webp, gif; convert others first "
                    "(e.g. `convert in.svg out.png`).");
  }

  // Byte size alone does not bound what a provider accepts: Anthropic
  // rejects any image over 8000px on a side, so refuse it here with the same
  // actionable hint the byte limit gives, instead of 400ing the turn later.
  std::optional<ImageSize> dim = dimensions(bytes);
  if (dim.has_value() && (dim->width <= 0 || dim->height <= 0)) dim.reset();

  // Store the image at the size it will be sent. Requests are resends of the
  // whole history, so keeping an oversized original means fitting it again on
  // every later turn and paying for the megabytes in SQLite.
  std::string data = base64_encode(bytes);
  std::optional<FittedImage> fitted;
  // Fitting decodes the whole image (4 bytes per pixel), so refuse to attempt
  // it on a dimension bomb a crafted header could claim; those also exceed
  // kMaxDimension below and get the existing actionable error.
  constexpr long long kMaxFitPixels = 40'000'000;
  const bool fittable =
      dim.has_value() &&
      (dim->width > kMaxVisionImageSide || dim->height > kMaxVisionImageSide) &&
      dim->pixels() <= kMaxFitPixels;
  if (fittable) {
    fitted = fit_image_to_provider_limits(data, mime);
  }
  // Formats this build cannot decode (webp) cannot be fitted, so an image
  // beyond the hard per-side limit keeps the old refusal.
  if (!fitted.has_value() && dim.has_value() &&
      (dim->width > kMaxDimension || dim->height > kMaxDimension)) {
    throw ToolError("Image " + path + " is " + std::to_string(dim->width) + "x" +
                    std::to_string(dim->height) +
                    "; the limit is " + std::to_string(kMaxDimension) +
                    "px per side. Downscale it first (e.g. `convert " + path +
                    " -resize " + std::to_string(kRecommendedDimension) + "x" +
                    std::to_string(kRecommendedDimension) + " smaller.png`) and "
                    "load that.");
  }

  const std::size_t stored_bytes =
      fitted.has_value() ? fitted->data.size() / 4 * 3 : size;
  if (stored_bytes > kMaxBytes) {
    throw ToolError("Image is " + std::to_string(stored_bytes) + " bytes" +
                    (fitted.has_value() ? " after downscaling" : "") +
                    "; the limit is " + std::to_string(kMaxBytes) +
                    ". Downscale it first (e.g. `convert " + path +
                    " -resize " + std::to_string(kRecommendedDimension) + "x" +
                    std::to_string(kRecommendedDimension) + " smaller.png`) and "
                    "load that.");
  }

  JsonValue out{{"path", path},
                {"mime_type", fitted.has_value() ? fitted->mime_type : mime},
                {"size_bytes", stored_bytes},
                {"data", fitted.has_value() ? std::move(fitted->data)
                                            : std::move(data)}};
  if (fitted.has_value()) {
    out["width"] = fitted->width;
    out["height"] = fitted->height;
    if (dim.has_value()) {
      out["original_width"] = dim->width;
      out["original_height"] = dim->height;
    }
  } else if (dim.has_value()) {
    out["width"] = dim->width;
    out["height"] = dim->height;
  }

  // Caveats that are invisible in the pixels but change what the model
  // concludes from them. Both are recorded so summary() can say so.
  int orientation = 1;
  // A fitted gif was re-encoded as a png of its first frame, so the animation
  // note would be wrong.
  if (!fitted.has_value() && mime == "image/gif" && gif_is_animated(bytes)) {
    out["animated"] = true;
  } else if (mime == "image/jpeg") {
    orientation = jpeg_exif_orientation(bytes);
    if (orientation != 1) out["orientation"] = orientation;
  }

  LOG_INFO("ImageTool: loaded '{}' mime={} bytes={} dims={}x{} fitted={} "
           "original={}x{} animated={} orientation={}",
           path, mime, stored_bytes, out.value("width", 0),
           out.value("height", 0), fitted.has_value(),
           dim.has_value() ? dim->width : 0,
           dim.has_value() ? dim->height : 0,
           out.value("animated", false), orientation);
  return out;
}

JsonValue ImageTool::execute(const JsonValue& args,
                             const ToolExecutionContext& context) {
  const std::vector<std::string> paths = requested_paths(args);
  if (paths.empty()) {
    throw ToolError(
        "Missing required string parameter 'path' (or an array of them in "
        "'paths')");
  }
  if (paths.size() > kMaxImagesPerCall) {
    throw ToolError("Asked for " + std::to_string(paths.size()) +
                    " images; the limit is " +
                    std::to_string(kMaxImagesPerCall) +
                    " per call. Load them in batches.");
  }

  // One bad path must not throw away the images that did load, so failures
  // are collected and reported alongside whatever succeeded.
  JsonValue images = JsonValue::array();
  JsonValue errors = JsonValue::array();
  for (const std::string& path : paths) {
    try {
      images.push_back(load_one(path, context));
    } catch (const ToolError& e) {
      errors.push_back(std::string(e.what()));
    } catch (const std::exception& e) {
      errors.push_back(std::string("Could not load ") + path + ": " + e.what());
    }
  }

  if (images.empty()) {
    std::string joined;
    for (const auto& error : errors) {
      if (!joined.empty()) joined += "; ";
      joined += error.get<std::string>();
    }
    throw ToolError(joined.empty() ? "No image could be loaded" : joined);
  }

  // A lone successful image keeps the original flat shape, so nothing that
  // already reads a single-image result has to learn about batches.
  if (images.size() == 1 && errors.empty()) return images[0];
  JsonValue out{{"images", std::move(images)}};
  if (!errors.empty()) out["errors"] = std::move(errors);
  return out;
}


Tool ImageTool::definition() {
  JsonValue schema{
      {"type", "object"},
      {"properties",
       {{"path",
         {{"type", "string"},
          {"description",
           "One image file (png, jpeg, webp or gif), relative to the "
           "workspace or absolute. The result reports the pixel size, and "
           "flags an animated gif or a rotated jpeg."}}},
        {"paths",
         {{"type", "array"},
          {"items", {{"type", "string"}}},
          {"description",
           "Several image files in one call, instead of one call each. Up "
           "to 8 per call. A file that fails is reported next to the ones "
           "that loaded."}}}}},
      {"required", JsonValue::array()}};
  Tool t("Load a local image (png, jpeg, webp, gif; max 3.75 MB, up to 8 "
         "per call) so you can see it.",
         std::move(schema), &ImageTool::execute);
  t.name = "image";
  return t;
}

}  // namespace qcode
