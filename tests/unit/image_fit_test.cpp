#include <qcode/core/message.h>
#include <qcode/core/model.h>
#include <qcode/tools/image_tool.h>
#include <qcode/providers/stream_timeout.h>
#include <qcode/transform/provider_transform.h>
#include <qcode/vision/image_fit.h>

#include "providers/openai/openai_request_builder.h"

#include <gtest/gtest.h>

#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string_view>
#include <string>
#include <vector>

namespace qcode {
namespace {

// ── Minimal png writer (stored deflate blocks, no dependencies) ──
// Enough to build test images of any size without pulling an encoder into
// the test target.

void put32(std::string& out, std::uint32_t v) {
  out.push_back(static_cast<char>((v >> 24) & 0xFF));
  out.push_back(static_cast<char>((v >> 16) & 0xFF));
  out.push_back(static_cast<char>((v >> 8) & 0xFF));
  out.push_back(static_cast<char>(v & 0xFF));
}

std::uint32_t crc32_bytes(const std::string& data) {
  std::uint32_t crc = 0xFFFFFFFFu;
  for (unsigned char c : data) {
    crc ^= c;
    for (int k = 0; k < 8; ++k) {
      crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
  }
  return crc ^ 0xFFFFFFFFu;
}

std::uint32_t adler32_bytes(const std::string& data) {
  std::uint32_t a = 1, b = 0;
  for (unsigned char c : data) {
    a = (a + c) % 65521;
    b = (b + a) % 65521;
  }
  return (b << 16) | a;
}

std::string zlib_stored(const std::string& raw) {
  std::string out;
  out.push_back(static_cast<char>(0x78));
  out.push_back(static_cast<char>(0x01));
  std::size_t pos = 0;
  while (pos < raw.size() || pos == 0) {
    const std::size_t chunk = std::min<std::size_t>(65535, raw.size() - pos);
    const bool last = pos + chunk >= raw.size();
    out.push_back(static_cast<char>(last ? 0x01 : 0x00));
    out.push_back(static_cast<char>(chunk & 0xFF));
    out.push_back(static_cast<char>((chunk >> 8) & 0xFF));
    out.push_back(static_cast<char>(~chunk & 0xFF));
    out.push_back(static_cast<char>((~chunk >> 8) & 0xFF));
    out.append(raw, pos, chunk);
    pos += chunk;
    if (last) break;
  }
  put32(out, adler32_bytes(raw));
  return out;
}

// Deterministic pseudo-random pixels; png cannot compress them, so a modest
// image still exceeds the base64 re-encode threshold.
std::uint32_t lcg_next(std::uint32_t& state) {
  state = state * 1664525u + 1013904223u;
  return state;
}

std::string make_png(int width, int height, bool noise = false) {
  std::uint32_t rng = 0x12345678u;
  std::string raw;
  raw.reserve(static_cast<std::size_t>(height) * (width * 3 + 1));
  for (int y = 0; y < height; ++y) {
    raw.push_back('\0');  // filter: none
    for (int x = 0; x < width; ++x) {
      if (noise) {
        for (int c = 0; c < 3; ++c) {
          // High bits: the low bits of an LCG repeat quickly enough for
          // deflate to compress the "noise" away.
          raw.push_back(static_cast<char>((lcg_next(rng) >> 16) & 0xFF));
        }
      } else {
        raw.push_back(static_cast<char>((x * 7) & 0xFF));
        raw.push_back(static_cast<char>((y * 11) & 0xFF));
        raw.push_back(static_cast<char>(0x80));
      }
    }
  }

  std::string png("\x89PNG\r\n\x1a\n", 8);
  const auto chunk = [&png](const char type[4], const std::string& data) {
    put32(png, static_cast<std::uint32_t>(data.size()));
    std::string body(type, 4);
    body += data;
    png += body;
    put32(png, crc32_bytes(body));
  };
  std::string ihdr;
  put32(ihdr, static_cast<std::uint32_t>(width));
  put32(ihdr, static_cast<std::uint32_t>(height));
  ihdr.push_back(8);   // bit depth
  ihdr.push_back(2);   // colour type: rgb
  ihdr.push_back(0);   // compression
  ihdr.push_back(0);   // filter
  ihdr.push_back(0);   // interlace
  chunk("IHDR", ihdr);
  chunk("IDAT", zlib_stored(raw));
  chunk("IEND", {});
  return png;
}

std::string base64_of(const std::string& bytes) {
  return ImageTool::base64_encode(bytes);
}

std::string bytes_of_base64(std::string_view text) {
  std::string out;
  std::uint32_t acc = 0;
  int bits = 0;
  for (unsigned char c : text) {
    int v = -1;
    if (c >= 'A' && c <= 'Z') v = c - 'A';
    else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
    else if (c >= '0' && c <= '9') v = c - '0' + 52;
    else if (c == '+') v = 62;
    else if (c == '/') v = 63;
    else if (c == '=') break;
    if (v < 0) continue;
    acc = (acc << 6) | static_cast<std::uint32_t>(v);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<char>((acc >> bits) & 0xFF));
    }
  }
  return out;
}

ImageSize dims_of(const std::string& base64) {
  const std::string bytes = bytes_of_base64(base64);
  const auto size = ImageTool::dimensions(bytes);
  return size.value_or(ImageSize{});
}

TEST(ImageFitTest, ShrinksOversizedImageKeepingAspect) {
  const std::string png = make_png(3200, 8);
  const auto fitted =
      fit_image_to_provider_limits(base64_of(png), "image/png");
  ASSERT_TRUE(fitted.has_value());
  EXPECT_EQ(fitted->width, kMaxVisionImageSide);
  EXPECT_EQ(fitted->height, 4);  // 8 * 1568 / 3200 rounds to 4
  EXPECT_EQ(fitted->mime_type, "image/png");
  const ImageSize sent = dims_of(fitted->data);
  EXPECT_EQ(sent.width, kMaxVisionImageSide);
  EXPECT_EQ(sent.height, 4);
}

TEST(ImageFitTest, LeavesSmallImagesAlone) {
  const std::string png = make_png(200, 100);
  EXPECT_FALSE(fit_image_to_provider_limits(base64_of(png), "image/png")
                   .has_value());
}

TEST(ImageFitTest, LargePngWithinDimensionsIsReencodedAsSmallerJpeg) {
  const std::string png = make_png(1500, 1500, /*noise=*/true);
  const std::string original = base64_of(png);
  ASSERT_GT(original.size(), kMaxVisionImageBase64Bytes);

  const auto fitted =
      fit_image_to_provider_limits(original, "image/png");
  ASSERT_TRUE(fitted.has_value());
  // Dimensions already fit, so only the encoding changes.
  EXPECT_EQ(fitted->width, 1500);
  EXPECT_EQ(fitted->height, 1500);
  EXPECT_EQ(fitted->mime_type, "image/jpeg");
  EXPECT_LT(fitted->data.size(), original.size());
  const ImageSize sent = dims_of(fitted->data);
  EXPECT_EQ(sent.width, 1500);
  EXPECT_EQ(sent.height, 1500);
}

TEST(ImageFitTest, WithinDimsReencodeNeverGrowsThePayload) {
  // Two noisy pngs that already fit the dimension limit but exceed the base64
  // threshold. A fitted result must always be smaller; nullopt keeps the
  // original, which is equally acceptable.
  for (const std::string& png :
       {make_png(500, 500, /*noise=*/true),
        make_png(700, 300, /*noise=*/true)}) {
    const std::string original = base64_of(png);
    ASSERT_GT(original.size(), kMaxVisionImageBase64Bytes);
    const auto fitted =
        fit_image_to_provider_limits(original, "image/png");
    if (fitted.has_value()) {
      EXPECT_LT(fitted->data.size(), original.size());
    }
  }
}

TEST(ImageFitTest, CapDropsOldestImagesToStayWithinByteBudget) {
  // Three images of ~1.4 MB base64 each: just over the 4 MB budget, under the
  // count cap. Only the newest two fit.
  const std::string payload(kMaxRequestImageBytes / 3 + 4096, 'A');
  Messages history;
  for (int i = 0; i < 3; ++i) {
    history.push_back(Message::user_with_images(
        "shot " + std::to_string(i),
        {ImageContentPart{payload, "image/png", "shot-" + std::to_string(i)}}));
  }

  EXPECT_TRUE(ProviderTransform::has_excess_images(history));
  const Messages capped = ProviderTransform::cap_request_images(history);

  EXPECT_EQ(ProviderTransform::count_request_images(capped), 2u);
  EXPECT_TRUE(std::holds_alternative<TextContentPart>(
      capped[0].content.back()));
  const auto& note = std::get<TextContentPart>(capped[0].content.back());
  EXPECT_NE(note.text.find("shot-0"), std::string::npos) << note.text;
  EXPECT_TRUE(std::holds_alternative<ImageContentPart>(
      capped[1].content.back()));
  EXPECT_TRUE(std::holds_alternative<ImageContentPart>(
      capped[2].content.back()));

  std::size_t bytes = 0;
  for (const auto& msg : capped) {
    for (const auto& part : msg.content) {
      if (const auto* image = std::get_if<ImageContentPart>(&part)) {
        bytes += image->data.size();
      }
    }
  }
  EXPECT_LE(bytes, kMaxRequestImageBytes);
}

TEST(ImageFitTest, FirstEventTimeoutScalesWithRequestPayload) {
  using namespace std::chrono;
  using qcode::providers::first_event_timeout_for_payload;

  EXPECT_EQ(first_event_timeout_for_payload(seconds(120), 0), seconds(120));
  EXPECT_EQ(first_event_timeout_for_payload(seconds(120), 1), seconds(150));
  EXPECT_EQ(first_event_timeout_for_payload(seconds(120), 1024 * 1024),
            seconds(150));
  EXPECT_EQ(first_event_timeout_for_payload(seconds(120), 5 * 1024 * 1024),
            seconds(270));
  // Capped at 300 s for a large body, but an explicit base above the cap wins.
  EXPECT_EQ(first_event_timeout_for_payload(seconds(120), 20 * 1024 * 1024),
            seconds(300));
  EXPECT_EQ(first_event_timeout_for_payload(seconds(400), 20 * 1024 * 1024),
            seconds(400));
}

TEST(ImageFitTest, IgnorePayloadsWithoutAnImageHeader) {
  EXPECT_FALSE(
      fit_image_to_provider_limits(base64_of("not an image"), "image/png")
          .has_value());
  EXPECT_FALSE(fit_image_to_provider_limits("", "image/png").has_value());
}

TEST(ImageFitTest, LiftFitsToolResultImagesBeforeTheyReachTheProvider) {
  JsonValue result{{"path", "big.png"},
                   {"mime_type", "image/png"},
                   {"size_bytes", 1000},
                   {"data", base64_of(make_png(3200, 8))},
                   {"width", 3200},
                   {"height", 8}};
  MessageContent content;
  content.emplace_back(
      ToolResultContentPart{"call-1", std::move(result), false, 1.0});
  Messages history{Message(kMessageRoleAssistant,
                           {ToolCallContentPart{"call-1", "image",
                                                JsonValue{{"path", "big.png"}}}}),
                   Message(kMessageRoleUser, std::move(content))};

  const Messages lifted = ProviderTransform::lift_tool_result_images(history);
  bool found = false;
  for (const auto& msg : lifted) {
    for (const auto& part : msg.content) {
      if (const auto* img = std::get_if<ImageContentPart>(&part)) {
        found = true;
        const ImageSize size = dims_of(img->data);
        EXPECT_LE(size.width, kMaxVisionImageSide);
        EXPECT_LE(size.height, kMaxVisionImageSide);
      }
    }
  }
  EXPECT_TRUE(found);
}

TEST(ImageFitTest, NormalizeFitsOversizedAttachments) {
  const auto big = ImageContentPart{base64_of(make_png(3200, 8)), "image/png"};
  Messages history{Message::user_with_images("look", {big})};

  const Messages normalized =
      ProviderTransform::normalize_messages(history, Model("m", "anthropic"));
  bool found = false;
  for (const auto& msg : normalized) {
    for (const auto& part : msg.content) {
      if (const auto* img = std::get_if<ImageContentPart>(&part)) {
        found = true;
        EXPECT_LE(dims_of(img->data).width, kMaxVisionImageSide);
      }
    }
  }
  EXPECT_TRUE(found);
}

TEST(ImageFitTest, CapKeepsNewestImagesAndOnlyTouchesImageParts) {
  Messages history;
  history.emplace_back(
      kMessageRoleAssistant,
      MessageContent{ToolCallContentPart{"call-1", "read",
                                         JsonValue{{"path", "notes.txt"}}}});
  history.emplace_back(
      kMessageRoleUser,
      MessageContent{ToolResultContentPart{"call-1", JsonValue{{"ok", true}}}});
  for (int i = 0; i < 25; ++i) {
    history.push_back(Message::user_with_images(
        "shot " + std::to_string(i),
        {ImageContentPart{base64_of(make_png(8, 8)), "image/png",
                          "shot-" + std::to_string(i)}}));
  }

  const Messages capped = ProviderTransform::cap_request_images(history);
  std::size_t images = 0;
  std::size_t notes = 0;
  std::size_t empty_messages = 0;
  bool kept_tool_call = false;
  bool kept_tool_result = false;
  for (std::size_t i = 0; i < capped.size(); ++i) {
    if (capped[i].content.empty()) ++empty_messages;
    for (const auto& part : capped[i].content) {
      if (std::holds_alternative<ImageContentPart>(part)) ++images;
      if (const auto* text = std::get_if<TextContentPart>(&part)) {
        if (text->text.find("Earlier image omitted") != std::string::npos) {
          ++notes;
          // Oldest images are dropped first: the first five messages.
          if (i == 2) {
            EXPECT_NE(text->text.find("shot-0"), std::string::npos);
          }
        }
      }
      if (std::holds_alternative<ToolCallContentPart>(part)) kept_tool_call = true;
      if (std::holds_alternative<ToolResultContentPart>(part)) {
        kept_tool_result = true;
      }
    }
  }
  EXPECT_EQ(images, 20u);
  EXPECT_EQ(notes, 5u);
  EXPECT_EQ(empty_messages, 0u);
  EXPECT_TRUE(kept_tool_call);
  EXPECT_TRUE(kept_tool_result);
  // The newest image survives, the oldest was replaced in its own message.
  EXPECT_TRUE(std::holds_alternative<ImageContentPart>(
      capped.back().content.back()));
  EXPECT_TRUE(std::holds_alternative<TextContentPart>(
      capped[2].content.back()));

  // A request already within budget is left alone.
  const Messages small = ProviderTransform::cap_request_images(history, 25);
  EXPECT_EQ(ProviderTransform::count_request_images(small), 25u);
}

TEST(ImageFitTest, OpenAIRequestSendsOnlyTheNewestTwentyImages) {
  Messages history;
  for (int i = 0; i < 25; ++i) {
    history.push_back(Message::user_with_images(
        "shot " + std::to_string(i),
        {ImageContentPart{base64_of(make_png(200, 100)), "image/png"}}));
  }
  qcode::GenerateOptions options("m", std::move(history));

  qcode::openai::OpenAIRequestBuilder builder;
  const auto request = builder.build_request_json(options);

  std::size_t image_blocks = 0;
  std::size_t omitted_notes = 0;
  for (const auto& message : request["messages"]) {
    if (!message.contains("content")) continue;
    // A message whose images were all replaced has text only, which the
    // builder serializes as a plain string instead of a content-part array.
    if (message["content"].is_string()) {
      if (message["content"].get<std::string>().find("Earlier image omitted") !=
          std::string::npos) {
        ++omitted_notes;
      }
      continue;
    }
    for (const auto& part : message["content"]) {
      if (part.value("type", "") == "image_url" ||
          part.value("type", "") == "input_image") {
        ++image_blocks;
      }
      if (part.value("type", "") == "text" || part.value("type", "") == "input_text") {
        if (part.value("text", "").find("Earlier image omitted") !=
            std::string::npos) {
          ++omitted_notes;
        }
      }
    }
  }
  EXPECT_EQ(image_blocks, 20u);
  EXPECT_EQ(omitted_notes, 5u);
}

TEST(ImageFitTest, LoadOneStoresDownscaledImageAndSaysSo) {
  namespace fs = std::filesystem;
  const fs::path file = fs::temp_directory_path() /
                        ("qcode_image_fit_" + std::to_string(::getpid()) + ".png");
  const std::string png = make_png(3200, 8);
  {
    std::ofstream out(file, std::ios::binary);
    ASSERT_TRUE(out.good());
    out.write(png.data(), static_cast<std::streamsize>(png.size()));
  }

  ToolExecutionContext context;
  const JsonValue result =
      ImageTool::load_one(file.string(), context);
  fs::remove(file);

  EXPECT_EQ(result.value("width", 0), kMaxVisionImageSide);
  EXPECT_EQ(result.value("original_width", 0), 3200);
  EXPECT_EQ(result.value("original_height", 0), 8);
  EXPECT_EQ(dims_of(result.value("data", std::string())).width,
            kMaxVisionImageSide);
  const std::string summary = ImageTool::summary(result);
  EXPECT_NE(summary.find("downscaled from 3200x8"), std::string::npos)
      << summary;
}

}  // namespace
}  // namespace qcode
