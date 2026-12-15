#pragma once

#include "render/core/renderer.h"
#include "render/core/texture_manager.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace filemanager::test {

  class StubTextures final : public TextureManager {
  public:
    TextureHandle loadFromFile(const std::string&, int, bool) override { return {}; }
    TextureHandle loadFromEncodedBytes(const std::uint8_t*, std::size_t, bool) override {
      return {};
    }
    TextureHandle loadFromRgba(const std::uint8_t*, int, int, bool) override { return {}; }
    TextureHandle
    loadFromRaw(const std::uint8_t*, std::size_t, int, int, int, PixmapFormat, bool) override {
      return {};
    }
    TextureHandle
    loadFromPixels(const std::uint8_t*, int, int, TextureDataFormat, TextureFilter, bool) override {
      return {};
    }
    TextureHandle createEmpty(int, int, TextureDataFormat, TextureFilter) override { return {}; }
    bool replace(
        TextureHandle&,
        const std::uint8_t*,
        int,
        int,
        TextureDataFormat,
        TextureFilter,
        bool
    ) override {
      return false;
    }
    bool updateSubImage(
        TextureHandle&,
        const std::uint8_t*,
        int,
        int,
        int,
        int,
        TextureDataFormat
    ) override {
      return false;
    }
    void unload(TextureHandle& handle) override { handle = {}; }
    void cleanup() override {}
    void abandonGpuResources() noexcept override {}
    void probeExtensions() override {}
  };

  class StubRenderer final : public Renderer {
  public:
    explicit StubRenderer(bool insetInk = false) : m_insetInk(insetInk) {}

    TextMetrics measureText(
        std::string_view text,
        float fontSize,
        const TextFont&,
        float maxWidth,
        int,
        TextAlign,
        TextEllipsize,
        bool
    ) override {
      const float natural = static_cast<float>(text.size()) * fontSize * 0.5F;
      const float w = maxWidth > 0.0F ? std::min(natural, maxWidth) : natural;
      return TextMetrics{
          .width = w,
          .right = w,
          .bottom = fontSize,
          .inkTop = m_insetInk ? -2.0F : 0.0F,
          .inkBottom = m_insetInk
              ? (text.find_first_of("gjpqy") == std::string_view::npos ? 0.0F : 3.0F)
              : fontSize,
          .inkLeft = m_insetInk ? 1.0F : 0.0F,
          .inkRight = m_insetInk ? w - 2.0F : w,
          .capHeight = fontSize * 0.72F,
          .lineCount = text.empty() ? 0 : 1,
      };
    }
    TextMetrics measureFont(float fontSize, const TextFont&) override {
      return TextMetrics{
          .width = fontSize,
          .right = fontSize,
          .bottom = fontSize,
          .inkBottom = fontSize,
          .inkRight = fontSize,
          .capHeight = fontSize * 0.72F,
      };
    }
    void measureTextCursorStops(
        std::string_view text,
        float fontSize,
        const std::vector<std::size_t>& byteOffsets,
        std::vector<float>& outStops,
        const TextFont&
    ) override {
      (void)text;
      outStops.clear();
      for (std::size_t offset : byteOffsets)
        outStops.push_back(static_cast<float>(offset) * fontSize * 0.5F);
    }
    void measureTextCursorStopsWrapped(
        std::string_view,
        float,
        const std::vector<std::size_t>& byteOffsets,
        float,
        std::vector<TextCursorStop>& outStops,
        const TextFont&
    ) override {
      outStops.assign(byteOffsets.size(), TextCursorStop{});
    }
    TextMetrics measureGlyph(char32_t, float fontSize) override {
      return TextMetrics{
          .width = fontSize,
          .left = m_insetInk ? 5.0F : 0.0F,
          .right = m_insetInk ? fontSize - 6.0F : fontSize,
          .top = m_insetInk ? -7.0F : 0.0F,
          .bottom = m_insetInk ? 2.0F : fontSize,
          .capHeight = fontSize,
      };
    }
    TextureManager& textureManager() override { return m_textures; }
    float renderScale() const noexcept override { return 1.0F; }

  private:
    bool m_insetInk;
    StubTextures m_textures;
  };

} // namespace filemanager::test
