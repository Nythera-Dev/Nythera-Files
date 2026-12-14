#pragma once

#include "filemanager/views/view_columns.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <string>
#include <string_view>

namespace filemanager {

  inline std::string serializeFileColumns(const ViewColumns& widths) {
    std::string text;
    const auto defaults = ViewColumns{};
    auto columns = std::span(widths.widths);
    const bool extended = !std::ranges::equal(
        columns.subspan(kLegacyColumnCount),
        std::span(defaults.widths).subspan(kLegacyColumnCount)
    );
    for (float width : columns.first(extended ? columns.size() : kLegacyColumnCount)) {
      if (!text.empty())
        text += ',';
      text += std::to_string(width);
    }
    return text;
  }

  inline bool parseFileColumns(std::string_view text, ViewColumns& widths) {
    ViewColumns parsed;
    std::size_t count = 0;
    while (count < parsed.widths.size()) {
      const auto comma = text.find(',');
      const auto token = text.substr(0, comma);
      if (token.empty())
        return false;
      const auto index = count++;
      auto& value = parsed.widths[index];
      const auto [end, error] = std::from_chars(token.data(), token.data() + token.size(), value);
      if (error != std::errc{}
          || end != token.data() + token.size()
          || !std::isfinite(value)
          || value < 0.0F
          || (value == 0.0F && index != 0)
          || value > 10000.0F)
        return false;
      if (comma == std::string_view::npos) {
        if (count != kDefaultViewColumns.size()
            && count != kLegacyColumnCount
            && count != parsed.widths.size())
          return false;
        widths = parsed;
        return true;
      }
      text.remove_prefix(comma + 1);
    }
    return false;
  }

  inline std::string serializeFileColumnLayout(const ViewColumnLayout& layout) {
    std::string text;
    const auto columns = std::span(layout.order);
    const bool extended = !std::ranges::equal(
                              columns.subspan(kLegacyColumnCount),
                              std::span(kViewColumns).subspan(kLegacyColumnCount)
                          )
        || std::ranges::any_of(
            std::span(layout.visible).subspan(kLegacyColumnCount),
            [](bool value) { return value; }
        );
    for (auto column : columns.first(extended ? columns.size() : kLegacyColumnCount)) {
      if (!text.empty())
        text += ',';
      if (!layout.visible[viewColumnIndex(column)])
        text += '-';
      text += kViewColumnLabels[viewColumnIndex(column)];
    }
    return text;
  }

  inline bool parseFileColumnLayout(std::string_view text, ViewColumnLayout& layout) {
    ViewColumnLayout parsed;
    std::array<bool, kViewColumns.size()> seen{};
    for (std::size_t i = 0; i < kViewColumns.size(); ++i) {
      const auto comma = text.find(',');
      auto token = text.substr(0, comma);
      const bool visible = !token.starts_with('-');
      if (!visible)
        token.remove_prefix(1);
      const auto* const found = std::ranges::find(kViewColumnLabels, token);
      if (found == kViewColumnLabels.end())
        return false;
      const auto index = static_cast<std::size_t>(found - kViewColumnLabels.begin());
      if (seen[index] || (!visible && kViewColumns[index] == ViewColumn::Name))
        return false;
      seen[index] = true;
      parsed.order[i] = kViewColumns[index];
      parsed.visible[index] = visible;
      if (comma == std::string_view::npos) {
        if (i + 1 == kViewColumns.size())
          break;
        if (i + 1 != kLegacyColumnCount
            || !std::ranges::all_of(std::span(seen).first(kLegacyColumnCount), [](bool value) {
                 return value;
               }))
          return false;
        break;
      }
      if (i + 1 == kViewColumns.size())
        return false;
      text.remove_prefix(comma + 1);
    }
    layout = parsed;
    return true;
  }

  inline std::string serializeSearchFileColumnLayout(const ViewColumnLayout& layout) {
    auto text = serializeFileColumnLayout(layout);
    text.replace(text.find("Created"), sizeof("Created") - 1, "Location");
    return text;
  }

  inline bool parseSearchFileColumnLayout(std::string_view text, ViewColumnLayout& layout) {
    const auto location = text.find("Location");
    if (location == std::string_view::npos || text.contains("Created"))
      return false;
    std::string normalized(text);
    normalized.replace(location, sizeof("Location") - 1, "Created");
    ViewColumnLayout parsed;
    if (!parseFileColumnLayout(normalized, parsed)
        || parsed.visible[viewColumnIndex(ViewColumn::Accessed)])
      return false;
    layout = parsed;
    return true;
  }

} // namespace filemanager
