#include "filemanager/config/inherited_preferences.h"

#include "config/schema/appearance_schema.h"
#include "config/schema/engine.h"
#include "config/schema/ranges.h"
#include "core/log.h"
#include "util/string_utils.h"

#include <cmath>

namespace filemanager {

  namespace {
    using namespace nythera::config;

    constexpr Logger kLog("shell-inheritance");

    template <typename T>
    void readSection(
        const toml::table& root,
        std::string_view name,
        T& value,
        const nythera::config::schema::Schema<T>& schema,
        nythera::config::schema::Diagnostics& diagnostics
    ) {
      if (const auto* section = root[name].as_table()) {
        nythera::config::schema::readInto(*section, value, schema, name, diagnostics);
      }
    }

    PanelTransparencyMode readTransparency(const toml::node_view<const toml::node>& node) {
      const auto value = node.value_exact<std::string_view>();
      for (const auto& option : kPanelTransparencyModes) {
        if (value && *value == option.key) {
          return option.value;
        }
      }
      return PanelTransparencyMode::Solid;
    }

    PanelHazeMode readHazeMode(const toml::node_view<const toml::node>& node) {
      const auto value = node.value_exact<std::string_view>();
      for (const auto& option : kPanelHazeModes) {
        if (value && *value == option.key) {
          return option.value;
        }
      }
      return PanelHazeMode::Animated;
    }

  } // namespace

  InheritedPreferences::InheritedPreferences()
      : m_ownedShared(std::make_unique<nythera::theme::SharedAppearance>()),
        m_shared(*m_ownedShared) {
    (void)updateFromMergedConfig(m_shared.mergedConfig(), /*notify=*/false);
    m_shared.setReloadCallback([this](bool appearanceChanged, const toml::table& merged) {
      const bool prefsChanged = updateFromMergedConfig(merged, /*notify=*/false);
      if ((appearanceChanged || prefsChanged) && m_onReload) {
        m_onReload();
      }
    });
  }

  InheritedPreferences::InheritedPreferences(nythera::theme::SharedAppearance& sharedAppearance)
      : m_shared(sharedAppearance) {
    (void)updateFromMergedConfig(m_shared.mergedConfig(), /*notify=*/false);
  }

  InheritedPreferences::~InheritedPreferences() {
    if (m_ownedShared) {
      m_ownedShared->setReloadCallback({});
    }
  }

  bool InheritedPreferences::updateFromMergedConfig(const toml::table& merged, bool notify) {
    InheritedShellPreferences next;
    KeybindsConfig keybinds;
    nythera::config::schema::Diagnostics diagnostics;
    try {
      readSection(merged, "keybinds", keybinds, schema::keybindsSchema(), diagnostics);

      const auto shell = merged["shell"];
      if (auto font = shell["font_family"].value<std::string>()) {
        auto trimmed = StringUtils::trim(*font);
        if (!trimmed.empty()) {
          next.fontFamily = std::move(trimmed);
        }
      }
      next.readlineShortcuts = shell["readline_shortcuts"].value_or(next.readlineShortcuts);
      next.animation.enabled = shell["animation"]["enabled"].value_or(next.animation.enabled);
      if (const auto speed = shell["animation"]["speed"].value<float>();
          speed && std::isfinite(*speed)) {
        next.animation.speed = schema::applyRange(*speed, schema::kAnimationSpeedRange);
      }
      next.panel.transparencyMode = readTransparency(shell["panel"]["transparency_mode"]);
      next.panel.hazeEnabled = shell["panel"]["haze_enabled"].value_or(next.panel.hazeEnabled);
      next.panel.hazeMode = readHazeMode(shell["panel"]["haze_mode"]);
      if (const auto* surfaces = shell["panel"]["haze_surfaces"].as_table()) {
        for (const auto& [name, value] : *surfaces) {
          if (const auto enabled = value.value<bool>()) {
            next.panel.hazeSurfaces.emplace(std::string(name.str()), *enabled);
          }
        }
      }
    } catch (const std::exception& error) {
      kLog.warn("Retaining previous inherited preferences: {}", error.what());
      return false;
    }
    if (diagnostics.hasFatalErrors()) {
      return false;
    }
    for (const auto& entry : diagnostics.entries) {
      if (entry.severity == schema::Diagnostics::Severity::Warning) {
        kLog.warn("{}", entry.describe());
      }
    }

    const bool changed = m_config.fontFamily != next.fontFamily
        || m_config.readlineShortcuts != next.readlineShortcuts
        || m_config.animation.enabled != next.animation.enabled
        || m_config.animation.speed != next.animation.speed
        || m_config.panel.transparencyMode != next.panel.transparencyMode
        || m_config.panel.hazeEnabled != next.panel.hazeEnabled
        || m_config.panel.hazeSurfaces != next.panel.hazeSurfaces
        || m_config.panel.hazeMode != next.panel.hazeMode
        || m_keybinds != keybinds;
    m_config = std::move(next);
    m_keybinds = std::move(keybinds);
    if (notify && changed && m_onReload) {
      m_onReload();
    }
    return changed;
  }

} // namespace filemanager
