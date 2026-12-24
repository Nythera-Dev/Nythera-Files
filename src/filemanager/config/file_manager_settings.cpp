#include "filemanager/config/file_manager_settings.h"

#include "config/application_paths.h"
#include "config/atomic_file.h"
#include "config/schema/declarative_schema.h"
#include "config/toml_persistence.h"
#include "core/log.h"
#include "filemanager/checksum/checksum.h"
#include "filemanager/directory/folder_icon_store.h"
#include "filemanager/views/file_column_serialization.h"
#include "render/core/color.h"
#include "ui/palette.h"
#include "util/string_utils.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <fstream>
#include <glib.h>
#include <iterator>
#include <limits>
#include <nlohmann/json.hpp>
#include <ranges>
#include <sstream>

namespace filemanager {

  namespace {
    namespace fs = std::filesystem;
    using namespace nythera::config;

    constexpr Logger kLog("files-config");
    constexpr std::string_view kOwner = "files";

    template <typename T> std::string literal(T value) {
      std::ostringstream stream;
      stream << toml::value<T>(std::move(value));
      return stream.str();
    }

    std::string literal(const toml::array& array) {
      std::ostringstream stream;
      stream << array;
      return stream.str();
    }

    std::string arrayLiteral(const std::vector<std::string>& values) {
      toml::array array;
      for (const auto& value : values)
        array.push_back(value);
      return literal(array);
    }

    std::vector<std::string> readStrings(toml::node_view<const toml::node> node) {
      std::vector<std::string> result;
      if (const auto* values = node.as_array()) {
        for (const auto& value : *values)
          result.push_back(*value.value_exact<std::string>());
      }
      return result;
    }

    const toml::node* find(const toml::table& table, const ConfigKeyPath& path) {
      const toml::node* node = &table;
      for (const auto& key : path) {
        const auto* parent = node->as_table();
        if (!parent || !(node = parent->get(key)))
          return nullptr;
      }
      return node;
    }

    bool equal(const toml::node* left, const toml::node* right) {
      return toml::node_view(left) == toml::node_view(right);
    }

    const toml::node* preferenceDefault(const ConfigKeyPath& path) {
      return filesConfigSchema().defaultValue(path);
    }

    bool matchesDefault(const toml::node& value, const toml::node& defaultValue) {
      if (defaultValue.is_floating_point() && value.is_number())
        return value.value<double>() == defaultValue.value<double>();
      return equal(&value, &defaultValue);
    }

    constexpr std::string_view kShortcutKey = "shortcuts";
    constexpr auto kChecksumShortcut = "checksum";
    constexpr auto kLegacyVerifyShortcut = "verify-checksum";

    std::vector<std::string> encodeBindings(const shortcuts::Bindings& bindings) {
      return {
          bindings[0] ? keyChordToString(*bindings[0]) : "",
          bindings[1] ? keyChordToString(*bindings[1]) : ""
      };
    }

    // Dormant custom IDs can travel with a profile before the custom actions are installed.
    std::optional<std::pair<std::string, std::string>>
    decodeShortcuts(const toml::table& table, shortcuts::Overrides& overrides) {
      auto actions = shortcuts::builtins();
      for (const auto& [key, value] : table) {
        const std::string id(key.str());
        const bool custom =
            id.starts_with(shortcuts::kCustomPrefix) && id.size() > shortcuts::kCustomPrefix.size();
        if (custom)
          actions.push_back({id, id, "Custom Actions", shortcuts::Route::Custom, 0, {}});
        else if (
            id != kLegacyVerifyShortcut
            && std::ranges::find(actions, id, &shortcuts::Definition::id) == actions.end()
        )
          return std::pair{id, "Unknown shortcut action " + id};
        const auto* slots = value.as_array();
        shortcuts::Bindings bindings;
        if (!slots || slots->size() != bindings.size())
          return std::pair{id, "Shortcut " + id + " requires two binding slots"};
        for (std::size_t i = 0; i < bindings.size(); ++i) {
          const auto name = (*slots)[i].value_exact<std::string_view>();
          if (name && !name->empty())
            bindings[i] = shortcuts::parseChord(*name);
          if (!name || (!name->empty() && !bindings[i]))
            return std::pair{id, "Invalid key combination for " + id};
        }
        overrides.emplace(id, bindings);
      }
      if (const auto legacy = overrides.find(kLegacyVerifyShortcut); legacy != overrides.end()) {
        const auto bindings = legacy->second;
        overrides.erase(legacy);
        auto [checksum, inserted] = overrides.try_emplace(kChecksumShortcut, bindings);
        if (!inserted) {
          for (const auto& chord : bindings) {
            if (!chord || std::ranges::find(checksum->second, chord) != checksum->second.end())
              continue;
            if (auto* const slot =
                    std::ranges::find_if(checksum->second, [](const auto& key) { return !key; });
                slot != checksum->second.end())
              *slot = chord;
          }
        }
      }
      for (const auto& action : actions) {
        const auto& bindings = shortcuts::effective(action, overrides);
        for (std::size_t i = 0; i < bindings.size(); ++i) {
          if (!bindings[i])
            continue;
          auto conflicts = shortcuts::conflicts(actions, overrides, {action.id, i}, *bindings[i]);
          if (!conflicts.empty()) {
            const auto& other = conflicts.front().id;
            return std::pair{
                overrides.contains(action.id) ? action.id : other,
                std::format(
                    "{} is assigned to {} and {}",
                    keyChordDisplayLabel(*bindings[i]),
                    action.id,
                    other
                )
            };
          }
        }
      }
      return std::nullopt;
    }

    std::optional<PanelTransparencyMode> transparency(toml::node_view<const toml::node> node) {
      const auto name = node.value_exact<std::string_view>();
      for (const auto& option : kPanelTransparencyModes) {
        if (name && *name == option.key)
          return option.value;
      }
      return std::nullopt;
    }
  } // namespace

  const DeclarativeConfigSchema& filesConfigSchema() {
    static const DeclarativeConfigSchema schema = [] {
      const auto path = discoverAppConfigSchemaPath(kOwner);
      auto loaded = DeclarativeConfigSchema::loadFromFile(path);
      if (!loaded.ok()) {
        throw std::runtime_error(
            std::format("Could not load Nythera Files configuration schema: {}", loaded.error)
        );
      }
      return std::move(*loaded.schema);
    }();
    return schema;
  }

  std::optional<ConfigurationProblem> validateFilesConfig(const SourcedMergeResult& loaded) {
    static const auto validator = makeDeclarativeAppConfigValidator({
        .appId = std::string(kOwner),
        .displayName = "Nythera Files",
        .requireSchema = true,
    });
    if (auto error = validator(loaded))
      return error;
    const auto* table = loaded.config.merged["files"][kShortcutKey].as_table();
    shortcuts::Overrides overrides;
    if (table) {
      if (auto error = decodeShortcuts(*table, overrides)) {
        const auto* source =
            loaded.sources.winner({"files", std::string(kShortcutKey), error->first});
        return ConfigurationProblem{
            source ? source->origin : schema::SourceOrigin{},
            std::move(error->second)
        };
      }
    }
    return std::nullopt;
  }

  FileManagerSettings::FileManagerSettings(const InheritedPreferences& inheritedPreferences)
      : FileManagerSettings(inheritedPreferences, FileUtils::applicationConfigDir("files")) {}

  FileManagerSettings::FileManagerSettings(
      const InheritedPreferences& inheritedPreferences,
      const fs::path& configDir
  )
      : m_inheritedPreferences(inheritedPreferences),
        m_configDir(configDir.empty() ? fs::path{} : fs::absolute(configDir)) {
    if (!m_configDir.empty()) {
      m_monitor.emplace(
          nythera::config::ApplicationConfigMonitor::Options{
              .appId = std::string(kOwner),
              .displayName = "Files",
              .configDir = m_configDir,
              .validator = validateFilesConfig,
              .additionalWatchFiles = {searchSettingsPath()},
          }
      );
      m_monitor->setProblemCallback([this](const ConfigurationProblem& problem, const fs::path&) {
        reportProblem(problem);
      });
      m_monitor->setReloadCallback([this](const SourcedMergeResult& loaded, bool manualReload) {
        accept(loaded, true);
        if (reloadSearchSettings() && manualReload && m_onManualReload)
          m_onManualReload();
      });
    }
    reload();
  }

  bool FileManagerSettings::saveShortcutOverrides(const shortcuts::Overrides& next) {
    std::vector<Change> changes;
    for (const auto& [id, bindings] : next) {
      if (const auto before = m_shortcutOverrides.find(id);
          before != m_shortcutOverrides.end() && before->second == bindings)
        continue;
      changes.emplace_back(
          ConfigKeyPath{"files", "shortcuts", id},
          arrayLiteral(encodeBindings(bindings))
      );
    }
    for (const auto& [id, _] : m_shortcutOverrides)
      if (!next.contains(id))
        changes.emplace_back(ConfigKeyPath{"files", "shortcuts", id}, std::nullopt);
    if (m_preferences["files"][kShortcutKey][kLegacyVerifyShortcut]
        && std::ranges::any_of(changes, [](const auto& change) {
             return change.first.back() == kChecksumShortcut;
           }))
      changes.emplace_back(
          ConfigKeyPath{"files", "shortcuts", kLegacyVerifyShortcut},
          std::nullopt
      );
    return save(std::move(changes), true);
  }

  bool FileManagerSettings::setShortcut(
      const shortcuts::Slot& slot,
      std::optional<KeyChord> chord,
      bool reassign
  ) {
    const auto& actions = m_shortcutActions;
    const auto action = std::ranges::find(actions, slot.id, &shortcuts::Definition::id);
    if (action == actions.end()
        || slot.index >= action->defaults.size()
        || (chord && !shortcuts::valid(*chord))) {
      m_lastSaveError = "This shortcut cannot be assigned";
      return false;
    }
    auto next = m_shortcutOverrides;
    auto set = [&](const shortcuts::Definition& definition,
                   std::size_t index,
                   std::optional<KeyChord> value) {
      auto bindings = shortcuts::effective(definition, next);
      bindings[index] = value;
      if (bindings == definition.defaults)
        next.erase(definition.id);
      else
        next.insert_or_assign(definition.id, bindings);
    };
    if (chord) {
      chord = shortcuts::normalize(*chord);
      const auto conflicts = shortcuts::conflicts(actions, next, slot, *chord);
      if (!conflicts.empty() && !reassign) {
        m_lastSaveError = "This key combination already has an assignment";
        return false;
      }
      for (const auto& conflict : conflicts)
        set(*std::ranges::find(actions, conflict.id, &shortcuts::Definition::id),
            conflict.index,
            std::nullopt);
    }
    set(*action, slot.index, chord);
    return saveShortcutOverrides(next);
  }

  bool FileManagerSettings::resetShortcuts(std::string_view category, std::string_view id) {
    if (category.empty() && id.empty())
      return reset({"files", "shortcuts"});
    auto next = m_shortcutOverrides;
    for (const auto& action : m_shortcutActions) {
      if ((!id.empty() && action.id == id) || (id.empty() && action.category == category))
        next.erase(action.id);
    }
    for (const auto& action : m_shortcutActions) {
      if ((!id.empty() && action.id != id) || (id.empty() && action.category != category))
        continue;
      for (std::size_t i = 0; i < action.defaults.size(); ++i) {
        if (!action.defaults[i])
          continue;
        for (const auto& other :
             shortcuts::conflicts(m_shortcutActions, next, {action.id, i}, *action.defaults[i])) {
          m_lastSaveError = std::format(
              "Clear the {} assignment for {} before restoring this default",
              keyChordDisplayLabel(*action.defaults[i]),
              other.id
          );
          return false;
        }
      }
    }
    return saveShortcutOverrides(next);
  }

  bool FileManagerSettings::importShortcuts(const fs::path& path) {
    try {
      const auto profile = toml::parse_file(path.string());
      const auto* table = profile[kShortcutKey].as_table();
      if (!table || profile.size() != 2 || profile["version"].value_exact<std::int64_t>() != 1) {
        m_lastSaveError = "Expected a Nythera Files shortcut profile (version 1)";
        return false;
      }
      shortcuts::Overrides next;
      if (auto error = decodeShortcuts(*table, next)) {
        m_lastSaveError = std::move(error->second);
        return false;
      }
      for (const auto& action : m_shortcutActions)
        if (shortcuts::effective(action, next) == action.defaults)
          next.erase(action.id);
      return saveShortcutOverrides(next);
    } catch (const toml::parse_error& error) {
      m_lastSaveError = std::string(error.description());
      return false;
    }
  }

  bool FileManagerSettings::exportShortcuts(const fs::path& path, std::string& error) const {
    toml::table table;
    for (const auto& [id, bindings] : m_shortcutOverrides) {
      const auto names = encodeBindings(bindings);
      table.insert(id, toml::array{names[0], names[1]});
    }
    std::ostringstream content;
    content << toml::table{{"version", 1}, {std::string(kShortcutKey), std::move(table)}} << '\n';
    if (writeTextFileAtomic(path, content.str()))
      return true;
    error = "Unable to write the shortcut profile";
    return false;
  }

  bool FileManagerSettings::readlineShortcuts() const {
    return m_preferences["files"]["readline_shortcuts"].value_or(
        m_inheritedPreferences.config().readlineShortcuts
    );
  }

  std::optional<bool> FileManagerSettings::readlineShortcutsOverride() const {
    return m_preferences["files"]["readline_shortcuts"].value_exact<bool>();
  }

  bool FileManagerSettings::setReadlineShortcuts(std::optional<bool> enabled) {
    return save(
        {{{"files", "readline_shortcuts"},
          enabled ? std::optional(literal(*enabled)) : std::nullopt}}
    );
  }

  PanelTransparencyMode FileManagerSettings::transparencyMode() const {
    return transparency(m_preferences["theme"]["transparency_mode"])
        .value_or(
            (m_inheritedPreferences.hasLoadedConfig() && inheritShellTheme())
                ? m_inheritedPreferences.config().panel.transparencyMode
                : PanelTransparencyMode::Solid
        );
  }

  std::optional<PanelTransparencyMode> FileManagerSettings::transparencyModeOverride() const {
    return transparency(m_preferences["theme"]["transparency_mode"]);
  }

  bool FileManagerSettings::setTransparencyMode(std::optional<PanelTransparencyMode> mode) {
    if (!mode) {
      return reset({"theme", "transparency_mode"});
    }
    for (const auto& option : kPanelTransparencyModes) {
      if (option.value == *mode) {
        return save({{{"theme", "transparency_mode"}, literal(std::string(option.key))}});
      }
    }
    return false;
  }

  bool FileManagerSettings::hasPreferenceKey(const ConfigKeyPath& path) const {
    if (path == ConfigKeyPath{"files", "file_associations"})
      return hasFileAssociations();
    const auto* value = find(m_preferences, path);
    if (path == ConfigKeyPath{"files", "custom_actions"}
        || path == ConfigKeyPath{"files", "shortcuts"})
      return value && value->as_table() && !value->as_table()->empty();
    if (path.size() >= 2 && path[0] == "files" && path[1] == "folder_views") {
      const auto* table = value ? value->as_table() : nullptr;
      if (!table)
        return value != nullptr;
      if (path.size() == 2)
        return std::ranges::any_of(*table, [](const auto& entry) {
          return !entry.second.as_table()->empty();
        });
      return !table->empty();
    }
    if (path.size() == 2
        && path[0] == "files"
        && (path[1] == "list_view_scale"
            || path[1] == "grid_view_scale"
            || path[1] == "search_list_view_scale"
            || path[1] == "search_grid_view_scale"))
      return value != nullptr;
    const auto* defaultValue = preferenceDefault(path);
    return value && (!defaultValue || !matchesDefault(*value, *defaultValue));
  }

  void FileManagerSettings::doAddPollFds(std::vector<pollfd>& fds) {
    if (m_monitor)
      m_monitor->addPollFds(fds);
  }

  void FileManagerSettings::dispatch(const std::vector<pollfd>& fds, std::size_t startIdx) {
    if (m_monitor)
      m_monitor->dispatch(fds, startIdx);
  }

  void FileManagerSettings::recordSelfWrite(const fs::path& path, std::string content) {
    if (m_monitor)
      m_monitor->recordInProcessSelfWrite(path, std::move(content));
  }

  void FileManagerSettings::accept(SourcedMergeResult loaded, bool notify) {
    m_problem.reset();
    m_sources = std::move(loaded.sources);
    if (loaded.config.merged == m_preferences)
      return;
    auto previous = std::exchange(m_preferences, std::move(loaded.config.merged));
    const bool shortcutsChanged =
        !equal(find(previous, {"files", "shortcuts"}), find(m_preferences, {"files", "shortcuts"}));
    if (shortcutsChanged) {
      m_shortcutOverrides.clear();
      if (const auto* table = m_preferences["files"][kShortcutKey].as_table())
        (void)decodeShortcuts(*table, m_shortcutOverrides);
    }
    if (shortcutsChanged
        || !equal(
            find(previous, {"files", "custom_actions"}),
            find(m_preferences, {"files", "custom_actions"})
        )) {
      m_shortcutActions = shortcuts::builtins();
      for (const auto& action : customActions())
        m_shortcutActions.push_back(
            {shortcuts::customId(action.id),
             action.name,
             "Custom Actions",
             shortcuts::Route::Custom,
             0,
             {}}
        );
      for (const auto& [id, _] : m_shortcutOverrides)
        if (std::ranges::find(m_shortcutActions, id, &shortcuts::Definition::id)
            == m_shortcutActions.end())
          m_shortcutActions.push_back(
              {id,
               "Unavailable action (" + id.substr(shortcuts::kCustomPrefix.size()) + ")",
               "Custom Actions",
               shortcuts::Route::Custom,
               0,
               {}}
          );
    }
    if (notify && m_onReload)
      m_onReload(previous);
  }

  void FileManagerSettings::setProblemCallback(ProblemCallback callback) {
    m_onProblem = std::move(callback);
    if (m_problem && m_onProblem)
      m_onProblem(*m_problem, m_configDir);
  }

  void FileManagerSettings::reportProblem(ConfigurationProblem problem) {
    if (m_problem == problem)
      return;
    m_problem = std::move(problem);
    if (m_onProblem)
      m_onProblem(*m_problem, m_configDir);
  }

  bool FileManagerSettings::reload() {
    const bool ok = m_monitor ? m_monitor->reload(/*notifyReload=*/false) : true;
    const bool searchOk = reloadSearchSettings();
    return ok && searchOk;
  }

  bool FileManagerSettings::save(std::vector<Change> changes, bool checkShortcutSnapshot) {
    m_lastSaveError.clear();
    if (changes.empty())
      return true;
    if (m_configDir.empty()) {
      m_lastSaveError = "Configuration directory is unavailable";
      return false;
    }
    auto current = mergeConfigWithSources(m_configDir.string());
    if (auto error = validateFilesConfig(current)) {
      m_lastSaveError = error->origin.prefixed(error->message);
      kLog.warn("Cannot save Files configuration: {}", m_lastSaveError);
      reportProblem(std::move(*error));
      return false;
    }
    const ConfigKeyPath shortcutPath{"files", "shortcuts"};
    if (checkShortcutSnapshot
        && !equal(find(current.config.merged, shortcutPath), find(m_preferences, shortcutPath))) {
      accept(std::move(current), true);
      m_lastSaveError = "Shortcuts changed in another window or configuration file. Review the "
                        "latest bindings and try again.";
      return false;
    }
    const bool hadExternalChanges = current.config.merged != m_preferences;

    std::vector<TomlFileEdits> files;
    const auto append = [&](const fs::path& file, const Change& change) {
      const auto found = std::ranges::find(files, file, &TomlFileEdits::path);
      if (found == files.end())
        files.push_back({file, {{change.first, change.second}}});
      else
        found->edits.push_back({change.first, change.second});
    };
    const auto removeDefinitions = [&](const auto& remove, const ConfigKeyPath& key) -> void {
      // Remove fields before their table so the TOML editor can retain their comments.
      if (key.size() >= 2
          && key[0] == "files"
          && (key[1] == "folder_views"
              || key[1] == "file_associations"
              || key[1] == "custom_actions"
              || key[1] == kShortcutKey)) {
        const auto* node = find(current.config.merged, key);
        if (const auto* table = node ? node->as_table() : nullptr) {
          for (const auto& [name, _] : *table) {
            auto child = key;
            child.emplace_back(name.str());
            remove(remove, child);
          }
        }
      }
      for (const auto& source : current.sources.definitions(key))
        append(source.origin.file, {key, std::nullopt});
    };
    for (auto& change : changes) {
      auto& [key, value] = change;
      if (key.size() < 2 || (key.front() != "files" && key.front() != "theme")) {
        m_lastSaveError = "Invalid configuration key path";
        return false;
      }
      if (value) {
        if (key.size() == 2
            && key[0] == "files"
            && (key[1] == "list_view_scale" || key[1] == "grid_view_scale")) {
          const auto proposed = toml::parse("value = " + *value)["value"].value_or(1.0);
          if (std::abs(proposed - current.config.merged["files"]["view_scale"].value_or(1.0))
              < 0.000001)
            value.reset();
        }
        if (key.size() == 2
            && key[0] == "files"
            && (key[1] == "search_list_view_scale" || key[1] == "search_grid_view_scale")) {
          const auto proposed = toml::parse("value = " + *value)["value"].value_or(1.0);
          if (std::abs(proposed - current.config.merged["files"]["search_view_scale"].value_or(1.0))
              < 0.000001)
            value.reset();
        }
        if (const auto* defaultValue = preferenceDefault(key); value && defaultValue) {
          const auto proposed = toml::parse("value = " + *value);
          if (const auto* node = proposed.get("value");
              node && matchesDefault(*node, *defaultValue))
            value.reset();
        }
      }
      if (!value) {
        removeDefinitions(removeDefinitions, key);
        continue;
      }
      if (const auto* definition = current.sources.winner(key)) {
        append(definition->origin.file, change);
        continue;
      }
      fs::path destination = m_configDir / (key.front() == "theme" ? "theme.toml" : "config.toml");
      ConfigKeyPath parent(key.begin(), key.end() - 1);
      for (; !parent.empty(); parent.pop_back()) {
        const auto* source = current.sources.winner(parent);
        if (source && source->kind == ConfigDefinitionKind::Table) {
          destination = source->origin.file;
          break;
        }
      }
      append(destination, change);
    }

    if (files.empty()) {
      accept(std::move(current), hadExternalChanges);
      return true;
    }

    std::optional<SourcedMergeResult> candidate;
    std::map<fs::path, std::string> expectedWrites;
    const auto result = persistTomlEdits(
        files,
        [&](std::span<const StagedTomlFile> staged) -> std::optional<std::string> {
          candidate = mergeConfigWithSources(m_configDir.string(), staged);
          if (auto error = validateFilesConfig(*candidate))
            return error->origin.prefixed(error->message);
          for (const auto& [path, value] : changes) {
            const auto* actual = find(candidate->config.merged, path);
            if (!value && !actual)
              continue;
            if (value) {
              const auto expected = toml::parse("value = " + *value);
              if (equal(actual, expected.get("value")))
                continue;
            }
            return std::format(
                "The edit to '{}' would not take effect in the merged configuration",
                path.back()
            );
          }
          expectedWrites.clear();
          std::vector<RecordedConfigWrite> recorded;
          recorded.reserve(staged.size() * 2);
          for (const auto& file : staged) {
            expectedWrites.emplace(file.path, file.content);
            recorded.push_back({file.path, file.content});
            for (const auto& alias : file.aliases) {
              recorded.push_back({alias, file.content});
            }
          }
          (void)recordValidatedApplicationConfigWrites(kOwner, recorded, m_configDir, *candidate);
          return std::nullopt;
        }
    );
    if (!result.ok()) {
      clearApplicationConfigWrites(kOwner);
      m_lastSaveError = result.error;
      kLog.warn("Cannot save Files configuration: {}", result.error);
      for (const auto& path : result.rollbackFailures)
        kLog.error("Could not restore '{}'", path.string());
      return false;
    }
    for (auto& [path, content] : expectedWrites)
      recordSelfWrite(path, std::move(content));
    accept(candidate ? std::move(*candidate) : std::move(current), hadExternalChanges);
    return true;
  }

  bool FileManagerSettings::reset(const ConfigKeyPath& path) {
    if (path.size() == 2 && path[0] == "theme" && path[1] == "colors") {
      return clearAllThemeColorOverrides();
    }
    return save({{path, std::nullopt}});
  }

  bool FileManagerSettings::resetKeys(std::span<const ConfigKeyPath> paths) {
    std::vector<Change> changes;
    changes.reserve(paths.size());
    for (const auto& path : paths) {
      if (path.size() == 2 && path[0] == "theme" && path[1] == "colors") {
        if (const auto* colors = m_preferences["theme"]["colors"].as_table()) {
          for (const auto& [key, _] : *colors) {
            changes.emplace_back(
                ConfigKeyPath{"theme", "colors", std::string(key.str())},
                std::nullopt
            );
          }
        }
      }
      changes.emplace_back(path, std::nullopt);
    }
    return save(std::move(changes));
  }

  bool FileManagerSettings::fzfSearchEnabled() const {
    return m_preferences["files"]["fzf_search"].value_or(true);
  }

  bool FileManagerSettings::setFzfSearchEnabled(bool enabled) {
    return save({{{"files", "fzf_search"}, literal(enabled)}});
  }

  SearchMode FileManagerSettings::searchDefaultMode() const {
    return searchModeFromConfig(
        m_preferences["files"]["search_default_mode"].value_or(std::string_view{})
    );
  }

  bool FileManagerSettings::setSearchDefaultMode(SearchMode mode) {
    return save(
        {{{"files", "search_default_mode"}, literal(std::string(searchModeToConfig(mode)))}}
    );
  }

  SearchScope FileManagerSettings::searchDefaultScope() const {
    const auto value =
        m_preferences["files"]["search_default_scope"].value_or<std::string_view>("recursive");
    if (value == "folder")
      return SearchScope::Folder;
    if (value == "home")
      return SearchScope::Home;
    if (value == "local")
      return SearchScope::Local;
    if (value == "all")
      return SearchScope::All;
    if (value == "custom")
      return SearchScope::Custom;
    return SearchScope::Recursive;
  }

  bool FileManagerSettings::setSearchDefaultScope(SearchScope scope) {
    std::string_view key = "recursive";
    switch (scope) {
    case SearchScope::Recursive:
      key = "recursive";
      break;
    case SearchScope::Folder:
      key = "folder";
      break;
    case SearchScope::Home:
      key = "home";
      break;
    case SearchScope::Local:
      key = "local";
      break;
    case SearchScope::All:
      key = "all";
      break;
    case SearchScope::Custom:
      key = "custom";
      break;
    }
    return save({{{"files", "search_default_scope"}, literal(std::string(key))}});
  }

  std::string FileManagerSettings::searchDefaultCustomScope() const {
    return std::string(
        m_preferences["files"]["search_default_custom_scope"].value_or<std::string_view>("")
    );
  }

  bool FileManagerSettings::setSearchDefaultCustomScope(std::string_view name) {
    return save({{{"files", "search_default_custom_scope"}, literal(std::string(name))}});
  }

  bool FileManagerSettings::searchGlobalIncludeSystem() const {
    return m_preferences["files"]["search_global_include_system"].value_or(false);
  }

  bool FileManagerSettings::setSearchGlobalIncludeSystem(bool include) {
    return save({{{"files", "search_global_include_system"}, literal(include)}});
  }

  bool FileManagerSettings::searchGlobalIncludeInternal() const {
    return m_preferences["files"]["search_global_include_internal"].value_or(true);
  }

  bool FileManagerSettings::setSearchGlobalIncludeInternal(bool include) {
    return save({{{"files", "search_global_include_internal"}, literal(include)}});
  }

  bool FileManagerSettings::searchGlobalIncludeRemovable() const {
    return m_preferences["files"]["search_global_include_removable"].value_or(true);
  }

  bool FileManagerSettings::setSearchGlobalIncludeRemovable(bool include) {
    return save({{{"files", "search_global_include_removable"}, literal(include)}});
  }

  bool FileManagerSettings::searchGlobalIncludeNetwork() const {
    return m_preferences["files"]["search_global_include_network"].value_or(true);
  }

  bool FileManagerSettings::setSearchGlobalIncludeNetwork(bool include) {
    return save({{{"files", "search_global_include_network"}, literal(include)}});
  }

  GlobalSearchPolicy FileManagerSettings::globalSearchPolicy() const {
    return {
        .includeSystem = searchGlobalIncludeSystem(),
        .includeInternal = searchGlobalIncludeInternal(),
        .includeRemovable = searchGlobalIncludeRemovable(),
        .includeNetwork = searchGlobalIncludeNetwork(),
    };
  }

  ThumbnailPolicy FileManagerSettings::searchThumbnailPolicy() const {
    const auto policy =
        m_preferences["files"]["search_thumbnail_policy"].value_or<std::string_view>("local");
    if (policy == "never")
      return ThumbnailPolicy::Never;
    if (policy == "all")
      return ThumbnailPolicy::All;
    return ThumbnailPolicy::Local;
  }

  bool FileManagerSettings::setSearchThumbnailPolicy(ThumbnailPolicy policy) {
    const std::string value = policy == ThumbnailPolicy::Never ? "never"
        : policy == ThumbnailPolicy::All                       ? "all"
                                                               : "local";
    return save({{{"files", "search_thumbnail_policy"}, literal(value)}});
  }

  bool FileManagerSettings::searchHistoryEnabled() const {
    return m_preferences["files"]["search_history_enabled"].value_or(true);
  }

  bool FileManagerSettings::setSearchHistoryEnabled(bool enabled) {
    return save({{{"files", "search_history_enabled"}, literal(enabled)}});
  }

  RecentRetention FileManagerSettings::searchHistoryRetention() const {
    const auto value =
        m_preferences["files"]["search_history_retention"].value_or<std::string_view>("30d");
    if (value == "7d")
      return RecentRetention::Days7;
    if (value == "90d")
      return RecentRetention::Days90;
    if (value == "indefinite")
      return RecentRetention::Indefinite;
    return RecentRetention::Days30;
  }

  bool FileManagerSettings::setSearchHistoryRetention(RecentRetention retention) {
    const std::string_view key = retention == RecentRetention::Days7 ? "7d"
        : retention == RecentRetention::Days90                       ? "90d"
        : retention == RecentRetention::Indefinite                   ? "indefinite"
                                                                     : "30d";
    return save({{{"files", "search_history_retention"}, literal(std::string(key))}});
  }

  ConfigKeyPath FileManagerSettings::searchViewKey(std::string_view key) {
    if (key == "grid_view")
      return {"files", "search_grid_view"};
    if (key == "folders_first")
      return {"files", "search_folders_first"};
    if (key == "hidden_last")
      return {"files", "search_hidden_last"};
    if (key == "sort_field")
      return {"files", "search_sort_field"};
    if (key == "sort_descending")
      return {"files", "search_sort_descending"};
    if (key == "list_view_scale")
      return {"files", "search_list_view_scale"};
    if (key == "grid_view_scale")
      return {"files", "search_grid_view_scale"};
    if (key == "list_column_layout")
      return {"files", "search_column_layout"};
    if (key == "list_column_widths")
      return {"files", "search_column_widths"};
    if (key == "list_side_padding")
      return {"files", "search_list_side_padding"};
    return {"files", std::string(key)};
  }

  FileViewSettings FileManagerSettings::loadFileView(bool search) const {
    const auto files = m_preferences["files"];
    return {
        .gridMode = files[search ? "search_grid_view" : "grid_view"].value_or(false),
        .showHidden = files["show_hidden"].value_or(false),
        .foldersFirst = files[search ? "search_folders_first" : "folders_first"].value_or(true),
        .hiddenLast = files[search ? "search_hidden_last" : "hidden_last"].value_or(true),
        .sortField = static_cast<FileDialogSortField>(
            files[search ? "search_sort_field" : "sort_field"].value_or(std::int64_t{0})
        ),
        .sortOrder = files[search ? "search_sort_descending" : "sort_descending"].value_or(false)
            ? FileDialogSortOrder::Descending
            : FileDialogSortOrder::Ascending,
    };
  }

  bool FileManagerSettings::saveFileView(
      const FileViewSettings& settings,
      const FileViewSettings& previous,
      bool search
  ) {
    std::vector<Change> changes;
    const auto add = [&]<typename T>(std::string key, T next, T old) {
      if (next != old)
        changes.emplace_back(ConfigKeyPath{"files", std::move(key)}, literal(next));
    };
    add(search ? "search_grid_view" : "grid_view", settings.gridMode, previous.gridMode);
    if (!search)
      add("show_hidden", settings.showHidden, previous.showHidden);
    add(search ? "search_folders_first" : "folders_first",
        settings.foldersFirst,
        previous.foldersFirst);
    add(search ? "search_hidden_last" : "hidden_last", settings.hiddenLast, previous.hiddenLast);
    add(search ? "search_sort_field" : "sort_field",
        static_cast<std::int64_t>(settings.sortField),
        static_cast<std::int64_t>(previous.sortField));
    add(search ? "search_sort_descending" : "sort_descending",
        settings.sortOrder == FileDialogSortOrder::Descending,
        previous.sortOrder == FileDialogSortOrder::Descending);
    return save(std::move(changes));
  }

  namespace {
    void readViewField(toml::node_view<const toml::node> node, FileDialogSortField& field) {
      if (const auto value = node.value<std::int64_t>())
        field = static_cast<FileDialogSortField>(*value);
    }

    void readViewField(toml::node_view<const toml::node> node, FileDialogSortOrder& order) {
      if (const auto descending = node.value<bool>())
        order = *descending ? FileDialogSortOrder::Descending : FileDialogSortOrder::Ascending;
    }

    void readViewField(toml::node_view<const toml::node> node, ViewColumnLayout& layout) {
      if (const auto value = node.value_exact<std::string_view>())
        parseFileColumnLayout(*value, layout);
    }

    void readViewField(toml::node_view<const toml::node> node, ViewColumns& widths) {
      if (const auto value = node.value_exact<std::string_view>())
        parseFileColumns(*value, widths);
    }

    void readViewField(toml::node_view<const toml::node> node, auto& field) {
      field = node.value_or(field);
    }

    std::string viewLiteral(FileDialogSortField field) {
      return literal(static_cast<std::int64_t>(field));
    }
    std::string viewLiteral(FileDialogSortOrder order) {
      return literal(order == FileDialogSortOrder::Descending);
    }
    std::string viewLiteral(const ViewColumnLayout& columns) {
      return literal(serializeFileColumnLayout(columns));
    }
    std::string viewLiteral(const ViewColumns& widths) {
      return literal(serializeFileColumns(widths));
    }
    std::string viewLiteral(float value) { return std::format("{:.6f}", value); }
    std::string viewLiteral(bool value) { return literal(value); }

    void readSearchViewField(toml::node_view<const toml::node> node, ViewColumnLayout& layout) {
      if (const auto value = node.value_exact<std::string_view>())
        parseSearchFileColumnLayout(*value, layout);
    }

    void readSearchViewField(toml::node_view<const toml::node> node, auto& field) {
      readViewField(node, field);
    }

    std::string searchViewLiteral(const ViewColumnLayout& columns) {
      return literal(serializeSearchFileColumnLayout(columns));
    }

    std::string searchViewLiteral(const auto& value) { return viewLiteral(value); }

    bool tableHasViewMode(const auto& table) {
      const auto mode = table["view_mode"].template value<std::string_view>();
      if (mode == "column" || mode == "grid" || mode == "list")
        return true;
      return table["grid_view"].template value<bool>().has_value();
    }

    TabViewState readDirectoryView(
        const toml::table& preferences,
        std::string_view id,
        const fs::path& directory,
        const toml::table& remembered = {}
    ) {
      const auto files = preferences["files"];
      TabViewState view;
      view.gridScale = view.viewScale = files["view_scale"].value_or(1.0F);
      const auto apply = [&](const auto& table) {
        visitDirectoryViewFields([&](auto key, auto member) {
          readViewField(table[key], view.*member);
        });
        // An explicit legacy Grid/List setting also overrides an inherited Column mode.
        const auto mode = table["view_mode"].template value<std::string_view>();
        if (mode == "column")
          view.setMode(BrowseViewMode::Column);
        else if (mode == "grid")
          view.setMode(BrowseViewMode::Grid);
        else if (mode == "list")
          view.setMode(BrowseViewMode::List);
        else if (const auto legacyGrid = table["grid_view"].template value<bool>())
          view.setMode(*legacyGrid ? BrowseViewMode::Grid : BrowseViewMode::List);
      };
      apply(files);
      apply(remembered);
      if (directory.is_absolute() && files["folder_views"].is_table()) {
        std::vector<fs::path> ancestors;
        const auto normalized = normalizeTabPath(directory);
        for (auto path = normalized; path != path.root_path();) {
          path = path.parent_path();
          ancestors.push_back(path);
        }
        for (const auto& ancestor : ancestors | std::views::reverse) {
          const auto key = FileManagerSettings::folderViewId(preferences, ancestor);
          const auto folder = files["folder_views"][key];
          if (folder["include_subfolders"].value_or(false))
            apply(folder);
        }
      }
      if (!id.empty())
        apply(files["folder_views"][id]);
      return view;
    }

    TabViewState readSearchView(const toml::table& preferences) {
      const auto files = preferences["files"];
      TabViewState view;
      view.columns = kDefaultSearchViewColumnLayout;
      view.gridScale = view.viewScale = files["search_view_scale"].value_or(1.0F);
      visitSearchViewFields([&](auto key, auto member) {
        const auto mapped = FileManagerSettings::searchViewKey(key);
        readSearchViewField(files[mapped.back()], view.*member);
      });
      return view;
    }
  } // namespace

  std::vector<StandardViewFolder> standardViewFolders() {
    const auto home = normalizeTabPath(g_get_home_dir());
    std::vector<StandardViewFolder> folders{{"home", "Home", home}};
    const auto add = [&](const char* id, const char* label, GUserDirectory kind) {
      const char* value = g_get_user_special_dir(kind);
      auto path = value ? normalizeTabPath(value) : fs::path{};
      if (path == home || !path.is_absolute()) {
        // An XDG entry set to Home cannot identify a separate standard folder.
        // Accept a conventional home link only if it resolves to a distinct directory.
        const auto link = home / label;
        std::error_code error;
        path.clear();
        if (fs::is_symlink(fs::symlink_status(link, error))
            && fs::is_directory(link, error)
            && !fs::equivalent(link, home, error)
            && !error)
          path = link;
      }
      folders.push_back({id, label, std::move(path)});
    };
    add("desktop", "Desktop", G_USER_DIRECTORY_DESKTOP);
    add("documents", "Documents", G_USER_DIRECTORY_DOCUMENTS);
    add("downloads", "Downloads", G_USER_DIRECTORY_DOWNLOAD);
    add("music", "Music", G_USER_DIRECTORY_MUSIC);
    add("pictures", "Pictures", G_USER_DIRECTORY_PICTURES);
    add("videos", "Videos", G_USER_DIRECTORY_VIDEOS);
    return folders;
  }

  TabViewState FileManagerSettings::loadDirectoryView(std::string_view overrideId) const {
    fs::path directory(overrideId);
    if (!overrideId.empty() && !directory.is_absolute()) {
      for (const auto& folder : standardViewFolders())
        if (folder.id == overrideId) {
          directory = folder.path;
          break;
        }
    }
    return readDirectoryView(m_preferences, overrideId, directory);
  }

  TabViewState FileManagerSettings::loadSearchView() const { return readSearchView(m_preferences); }

  bool FileManagerSettings::saveSearchView(const TabViewState& next, const TabViewState& previous) {
    std::vector<Change> changes;
    visitSearchViewFields([&](auto key, auto member) {
      if (!sameViewField(next.*member, previous.*member))
        changes.emplace_back(searchViewKey(key), searchViewLiteral(next.*member));
    });
    return save(std::move(changes));
  }

  std::string
  FileManagerSettings::folderViewId(const toml::table& preferences, const fs::path& directory) {
    if (!directory.is_absolute())
      return {};
    const auto path = normalizeTabPath(directory);
    const auto overrides = preferences["files"]["folder_views"];
    auto customId = path.string();
    if (const auto* custom = overrides[customId].as_table(); custom && !custom->empty())
      return customId;
    const auto folders = standardViewFolders();
    const auto matchingFolder = [&](const auto& matches) {
      std::string_view firstMatch;
      for (const auto& folder : folders) {
        if (!matches(folder.path))
          continue;
        if (const auto* table = overrides[folder.id].as_table(); table && !table->empty())
          return folder.id;
        if (firstMatch.empty())
          firstMatch = folder.id;
      }
      return firstMatch;
    };
    if (const auto exact = matchingFolder([&](const auto& folder) { return path == folder; });
        !exact.empty())
      return std::string(exact);
    const auto linked = matchingFolder([&](const auto& folder) {
      std::error_code error;
      return !folder.empty()
          && fs::is_symlink(fs::symlink_status(folder, error))
          && fs::equivalent(path, folder, error);
    });
    return linked.empty() ? customId : std::string(linked);
  }

  TabViewState FileManagerSettings::resolveDirectoryView(
      const toml::table& preferences,
      const fs::path& directory,
      const toml::table& remembered
  ) {
    return readDirectoryView(
        preferences,
        folderViewId(preferences, directory),
        directory,
        remembered
    );
  }

  bool FileManagerSettings::hasSavedDirectoryViewMode(
      const toml::table& preferences,
      const fs::path& directory,
      const toml::table& remembered
  ) {
    if (tableHasViewMode(remembered))
      return true;
    const auto files = preferences["files"];
    if (directory.is_absolute() && files["folder_views"].is_table()) {
      const auto normalized = normalizeTabPath(directory);
      for (auto path = normalized; path != path.root_path();) {
        path = path.parent_path();
        const auto key = folderViewId(preferences, path);
        const auto folder = files["folder_views"][key];
        if (folder["include_subfolders"].value_or(false) && tableHasViewMode(folder))
          return true;
      }
    }
    const auto id = folderViewId(preferences, directory);
    return !id.empty() && tableHasViewMode(files["folder_views"][id]);
  }

  namespace {
    std::string modeLiteral(BrowseViewMode mode) {
      switch (mode) {
      case BrowseViewMode::Grid:
        return literal(std::string("grid"));
      case BrowseViewMode::Column:
        return literal(std::string("column"));
      case BrowseViewMode::List:
        return literal(std::string("list"));
      }
      return literal(std::string("list"));
    }

    void
    visitDirectoryViewChanges(const TabViewState& next, const TabViewState& previous, auto&& emit) {
      if (next.mode() != previous.mode())
        emit("view_mode", modeLiteral(next.mode()));
      visitDirectoryViewFields([&](std::string_view key, auto member) {
        if (!sameViewField(next.*member, previous.*member))
          emit(key, viewLiteral(next.*member));
      });
    }
  } // namespace

  toml::table
  FileManagerSettings::directoryViewPatch(const TabViewState& next, const TabViewState& previous) {
    std::string assignments;
    visitDirectoryViewChanges(next, previous, [&](std::string_view key, const std::string& value) {
      assignments += std::format("{} = {}\n", key, value);
    });
    return toml::parse(assignments);
  }

  bool FileManagerSettings::includeSubfolders(std::string_view id) const {
    return m_preferences["files"]["folder_views"][id]["include_subfolders"].value_or(false);
  }

  bool FileManagerSettings::setIncludeSubfolders(std::string_view id, bool enabled) {
    if (id.empty())
      return false;
    const auto key = directoryViewKey(id, "include_subfolders");
    return enabled ? save({{key, literal(true)}}) : reset(key);
  }

  std::vector<std::string> FileManagerSettings::folderViewOverrides() const {
    std::vector<std::string> ids;
    if (const auto* folders = m_preferences["files"]["folder_views"].as_table()) {
      for (const auto& [id, node] : *folders)
        if (!node.as_table()->empty())
          ids.emplace_back(id.str());
    }
    return ids;
  }

  ConfigKeyPath FileManagerSettings::directoryViewKey(std::string_view id, std::string_view key) {
    if (id.empty())
      return {"files", std::string(key)};
    return {"files", "folder_views", std::string(id), std::string(key)};
  }

  bool FileManagerSettings::saveDirectoryView(
      std::string_view id,
      const TabViewState& next,
      const TabViewState& previous
  ) {
    std::vector<Change> changes;
    visitDirectoryViewChanges(next, previous, [&](std::string_view key, const std::string& value) {
      changes.emplace_back(directoryViewKey(id, key), value);
    });
    return save(std::move(changes));
  }

  bool FileManagerSettings::resetFolderView(std::string_view id) {
    return !id.empty() && reset({"files", "folder_views", std::string(id)});
  }

  bool FileManagerSettings::autoSaveFolderView() const {
    return m_preferences["files"]["auto_save_folder_view"].value_or(true);
  }

  bool FileManagerSettings::setAutoSaveFolderView(bool enabled) {
    return save({{{"files", "auto_save_folder_view"}, literal(enabled)}});
  }

  folder_icons::StoragePreference FileManagerSettings::folderIconStorage() const {
    using enum folder_icons::StoragePreference;
    return m_preferences["files"]["folder_icon_storage"].value_or<std::string_view>("local")
            == "directory"
        ? Directory
        : Local;
  }

  bool FileManagerSettings::setFolderIconStorage(folder_icons::StoragePreference preference) {
    return save(
        {{{"files", "folder_icon_storage"},
          literal(
              std::string(
                  preference == folder_icons::StoragePreference::Directory ? "directory" : "local"
              )
          )}}
    );
  }

  bool FileManagerSettings::showApplicationMenuBar() const {
    return m_preferences["files"]["show_menu_bar"].value_or(true);
  }

  bool FileManagerSettings::setShowApplicationMenuBar(bool show) {
    return save({{{"files", "show_menu_bar"}, literal(show)}});
  }

  bool FileManagerSettings::alwaysShowTabBar() const {
    return m_preferences["files"]["always_show_tab_bar"].value_or(false);
  }

  bool FileManagerSettings::setAlwaysShowTabBar(bool show) {
    return save({{{"files", "always_show_tab_bar"}, literal(show)}});
  }

  bool FileManagerSettings::openTabsInBackground() const {
    return m_preferences["files"]["open_tabs_in_background"].value_or(false);
  }

  bool FileManagerSettings::setOpenTabsInBackground(bool background) {
    return save({{{"files", "open_tabs_in_background"}, literal(background)}});
  }

  bool FileManagerSettings::verifyTransferChecksums() const {
    return m_preferences["files"]["verify_transfer_checksums"].value_or(false);
  }

  bool FileManagerSettings::setVerifyTransferChecksums(bool enabled) {
    return save({{{"files", "verify_transfer_checksums"}, literal(enabled)}});
  }

  checksum::Algorithm FileManagerSettings::transferChecksumAlgorithm() const {
    const auto value =
        m_preferences["files"]["transfer_checksum_algorithm"].value_exact<std::string_view>();
    for (const auto algorithm : checksum::automaticAlgorithms)
      if (value == checksum::name(algorithm))
        return algorithm;
    return checksum::Algorithm::Sha256;
  }

  bool FileManagerSettings::setTransferChecksumAlgorithm(checksum::Algorithm algorithm) {
    return checksum::automaticAlgorithm(algorithm)
        && save(
               {{{"files", "transfer_checksum_algorithm"},
                 literal(std::string(checksum::name(algorithm)))}}
        );
  }

  LogLevel FileManagerSettings::diskLogLevel() const {
    return parseLogLevel(m_preferences["files"]["log_level"].value_or<std::string_view>("info"))
        .value_or(LogLevel::Info);
  }

  bool FileManagerSettings::setDiskLogLevel(LogLevel level) {
    const auto name = logLevelName(level);
    return parseLogLevel(name).has_value()
        && save({{{"files", "log_level"}, literal(std::string(name))}});
  }

  bool FileManagerSettings::adminModeEnabled() const {
    return m_preferences["files"]["admin_mode_enabled"].value_or(true);
  }

  bool FileManagerSettings::setAdminModeEnabled(bool enabled) {
    return save({{{"files", "admin_mode_enabled"}, literal(enabled)}});
  }

  int FileManagerSettings::adminInactivityTimeoutSeconds() const {
    return static_cast<int>(
        m_preferences["files"]["admin_inactivity_timeout_seconds"].value_or(std::int64_t{600})
    );
  }

  bool FileManagerSettings::setAdminInactivityTimeoutSeconds(int seconds) {
    if (seconds < 60 || seconds > 3600)
      return false;
    return save(
        {{{"files", "admin_inactivity_timeout_seconds"},
          literal(static_cast<std::int64_t>(seconds))}}
    );
  }

  void FileManagerSettings::loadListColumnWidths(ViewColumns& out, bool search) const {
    if (const auto widths =
            m_preferences["files"][search ? "search_column_widths" : "list_column_widths"]
                .value_exact<std::string_view>())
      parseFileColumns(*widths, out);
  }

  bool FileManagerSettings::saveListColumnWidths(const ViewColumns& columns, bool search) {
    return save(
        {{{"files", search ? "search_column_widths" : "list_column_widths"},
          literal(serializeFileColumns(columns))}}
    );
  }

  void FileManagerSettings::loadListColumnLayout(ViewColumnLayout& out, bool search) const {
    const auto columns =
        m_preferences["files"][search ? "search_column_layout" : "list_column_layout"]
            .value_exact<std::string_view>();
    if (!columns)
      return;
    if (search)
      parseSearchFileColumnLayout(*columns, out);
    else
      parseFileColumnLayout(*columns, out);
  }

  bool FileManagerSettings::saveListColumnLayout(const ViewColumnLayout& layout, bool search) {
    const auto text =
        search ? serializeSearchFileColumnLayout(layout) : serializeFileColumnLayout(layout);
    return save(
        {{{"files", search ? "search_column_layout" : "list_column_layout"}, literal(text)}}
    );
  }

  float FileManagerSettings::loadViewScale(float defaultScale, bool search) const {
    return static_cast<float>(m_preferences["files"][search ? "search_view_scale" : "view_scale"]
                                  .value_or(static_cast<double>(defaultScale)));
  }

  bool FileManagerSettings::saveViewScale(float scale, bool search) {
    return save(
        {{{"files", search ? "search_view_scale" : "view_scale"}, std::format("{:.6f}", scale)}}
    );
  }

  PreviewMode FileManagerSettings::previewMode() const {
    const auto mode = m_preferences["files"]["preview_mode"].value_or<std::string_view>("full");
    if (mode == "hidden")
      return PreviewMode::Hidden;
    if (mode == "information")
      return PreviewMode::Information;
    return PreviewMode::Full;
  }

  bool FileManagerSettings::setPreviewMode(PreviewMode mode) {
    const std::string_view value = mode == PreviewMode::Information ? "information"
        : mode == PreviewMode::Hidden                               ? "hidden"
                                                                    : "full";
    return save({{{"files", "preview_mode"}, literal(std::string(value))}});
  }

  external_tools::Preference FileManagerSettings::toolPreference(external_tools::Tool tool) const {
    using Mode = external_tools::Preference::Mode;
    const auto value =
        m_preferences["files"][external_tools::preferenceKeys.at(static_cast<std::size_t>(tool))]
            .value_or(std::string{});
    if (value.starts_with("desktop:") && value.size() > 8)
      return {Mode::Application, value.substr(8)};
    if (value.starts_with("command:") && value.size() > 8)
      return {Mode::Custom, value.substr(8)};
    return {};
  }

  bool FileManagerSettings::setToolPreference(
      external_tools::Tool tool,
      const external_tools::Preference& preference
  ) {
    using Mode = external_tools::Preference::Mode;
    const auto* const key = external_tools::preferenceKeys.at(static_cast<std::size_t>(tool));
    if (preference.mode == Mode::Automatic)
      return reset({"files", key});
    const auto* const prefix = preference.mode == Mode::Application ? "desktop:" : "command:";
    return save({{{"files", key}, literal(prefix + preference.value)}});
  }

  bool FileManagerSettings::preferExternalArchives() const {
    return m_preferences["files"]["prefer_external_archives"].value_or(false);
  }

  bool FileManagerSettings::setPreferExternalArchives(bool external) {
    return save({{{"files", "prefer_external_archives"}, literal(external)}});
  }

  bool FileManagerSettings::hasFileAssociations() const {
    const auto* table = m_preferences["files"]["file_associations"].as_table();
    return table && !table->empty();
  }

  std::string FileManagerSettings::fileAssociation(std::string_view mime) const {
    return m_preferences["files"]["file_associations"][mime].value_or(std::string{});
  }

  std::map<std::string, std::string> FileManagerSettings::fileAssociations() const {
    std::map<std::string, std::string> result;
    if (const auto* table = m_preferences["files"]["file_associations"].as_table())
      for (const auto& [mime, id] : *table)
        result.emplace(mime.str(), id.value_or(std::string{}));
    return result;
  }

  bool FileManagerSettings::setFileAssociation(std::string_view mime, std::string_view desktopId) {
    const ConfigKeyPath key{"files", "file_associations", std::string(mime)};
    return desktopId.empty() ? reset(key) : save({{key, literal(std::string(desktopId))}});
  }

  std::optional<CustomAction> FileManagerSettings::customAction(std::string_view id) const {
    const auto value = m_preferences["files"]["custom_actions"][id];
    if (!value.is_table())
      return std::nullopt;
    return CustomAction{
        .id = std::string(id),
        .name = value["name"].value_or(std::string{}),
        .description = value["description"].value_or(std::string{}),
        .command = value["command"].value_or(std::string{}),
        .icon = value["icon"].value_or(std::string{}),
        .mimeTypes = value["mime_types"].value_or(std::string{}),
        .pattern = value["pattern"].value_or(std::string("*")),
        .files = value["files"].value_or(true),
        .directories = value["directories"].value_or(false),
        .multiple = value["multiple"].value_or(false),
        .contextMenu = value["context_menu"].value_or(true),
        .toolsMenu = value["tools_menu"].value_or(false),
        .enabled = value["enabled"].value_or(true),
    };
  }

  std::vector<CustomAction> FileManagerSettings::customActions() const {
    std::vector<CustomAction> result;
    if (const auto* table = m_preferences["files"]["custom_actions"].as_table()) {
      for (const auto& [id, value] : *table)
        result.push_back(*customAction(id.str()));
    }
    std::ranges::sort(result, {}, &CustomAction::name);
    return result;
  }

  bool FileManagerSettings::setCustomAction(const CustomAction& action) {
    m_lastSaveError = custom_actions::validationError(action);
    if (action.id.empty()) {
      m_lastSaveError = "Custom action ID is missing";
      return false;
    }
    if (!m_lastSaveError.empty())
      return false;
    const auto previous = customAction(action.id).value_or(CustomAction{});
    std::vector<Change> changes;
    const auto set =
        [&](std::string_view key, const auto& value, const auto& old, const auto& fallback) {
          if (value != old)
            changes.emplace_back(
                ConfigKeyPath{"files", "custom_actions", action.id, std::string(key)},
                value == fallback ? std::nullopt : std::optional(literal(value))
            );
        };
    const CustomAction defaults;
    set("name", action.name, previous.name, defaults.name);
    set("description", action.description, previous.description, defaults.description);
    set("command", action.command, previous.command, defaults.command);
    set("icon", action.icon, previous.icon, defaults.icon);
    set("mime_types", action.mimeTypes, previous.mimeTypes, defaults.mimeTypes);
    set("pattern", action.pattern, previous.pattern, defaults.pattern);
    set("files", action.files, previous.files, defaults.files);
    set("directories", action.directories, previous.directories, defaults.directories);
    set("multiple", action.multiple, previous.multiple, defaults.multiple);
    set("context_menu", action.contextMenu, previous.contextMenu, defaults.contextMenu);
    set("tools_menu", action.toolsMenu, previous.toolsMenu, defaults.toolsMenu);
    set("enabled", action.enabled, previous.enabled, defaults.enabled);
    return save(std::move(changes));
  }

  context_menus::Layout FileManagerSettings::contextMenuLayout(context_menus::Menu menu) const {
    return context_menus::decode(
        readStrings(m_preferences["files"][context_menus::info(menu).key])
    );
  }

  bool FileManagerSettings::saveContextMenuLayout(
      context_menus::Menu menu,
      const context_menus::Layout& layout
  ) {
    if (layout.empty() || layout == context_menus::defaults(menu, customActions()))
      return resetContextMenuLayout(menu);
    return save(
        {{{"files", context_menus::info(menu).key}, arrayLiteral(context_menus::encode(layout))}}
    );
  }

  bool FileManagerSettings::resetContextMenuLayout(context_menus::Menu menu) {
    return reset({"files", context_menus::info(menu).key});
  }

  bool FileManagerSettings::removeCustomAction(std::string_view id) {
    return reset({"files", "custom_actions", std::string(id)});
  }

  bool FileManagerSettings::avoidRedundantExtractionFolders() const {
    return m_preferences["files"]["avoid_redundant_extraction_folders"].value_or(true);
  }

  bool FileManagerSettings::setAvoidRedundantExtractionFolders(bool enabled) {
    return save({{{"files", "avoid_redundant_extraction_folders"}, literal(enabled)}});
  }

  nythera::metadata::Scope FileManagerSettings::metadataScope() const {
    using enum nythera::metadata::Scope;
    const auto scope = m_preferences["files"]["metadata_scope"].value_or<std::string_view>("local");
    return scope == "never" ? Never : scope == "all" ? All : Local;
  }

  bool FileManagerSettings::metadataCache() const {
    return m_preferences["files"]["metadata_cache"].value_or(true);
  }

  bool FileManagerSettings::metadataPrefetch() const {
    return m_preferences["files"]["metadata_prefetch"].value_or(true);
  }

  bool FileManagerSettings::setMetadataScope(nythera::metadata::Scope scope) {
    using enum nythera::metadata::Scope;
    const std::string value = scope == Never ? "never" : scope == All ? "all" : "local";
    return save({{{"files", "metadata_scope"}, literal(value)}});
  }

  bool FileManagerSettings::setMetadataCache(bool enabled) {
    return save({{{"files", "metadata_cache"}, literal(enabled)}});
  }

  bool FileManagerSettings::setMetadataPrefetch(bool enabled) {
    return save({{{"files", "metadata_prefetch"}, literal(enabled)}});
  }

  ThumbnailPolicy FileManagerSettings::thumbnailPolicy() const {
    const auto policy =
        m_preferences["files"]["thumbnail_policy"].value_or<std::string_view>("local");
    if (policy == "never")
      return ThumbnailPolicy::Never;
    if (policy == "all")
      return ThumbnailPolicy::All;
    return ThumbnailPolicy::Local;
  }

  bool FileManagerSettings::setThumbnailPolicy(ThumbnailPolicy policy) {
    const std::string value = policy == ThumbnailPolicy::Never ? "never"
        : policy == ThumbnailPolicy::All                       ? "all"
                                                               : "local";
    return save({{{"files", "thumbnail_policy"}, literal(value)}});
  }

  int FileManagerSettings::thumbnailMaxFileMiB() const {
    return m_preferences["files"]["thumbnail_max_file_mib"].value_or(64);
  }

  bool FileManagerSettings::setThumbnailMaxFileMiB(int mib) {
    if (mib < 1 || mib > 64) {
      m_lastSaveError = "Thumbnail max file size must be between 1 and 64 MiB";
      return false;
    }
    return save({{{"files", "thumbnail_max_file_mib"}, literal(static_cast<std::int64_t>(mib))}});
  }

  int FileManagerSettings::metadataCacheMiB() const {
    return m_preferences["files"]["metadata_cache_mib"].value_or(100);
  }

  bool FileManagerSettings::setMetadataCacheMiB(int mib) {
    if (mib < 1 || mib > 8192) {
      m_lastSaveError = "Metadata cache budget must be between 1 and 8192 MiB";
      return false;
    }
    return save({{{"files", "metadata_cache_mib"}, literal(static_cast<std::int64_t>(mib))}});
  }

  int FileManagerSettings::thumbnailCacheMiB() const {
    return m_preferences["files"]["thumbnail_cache_mib"].value_or(256);
  }

  bool FileManagerSettings::setThumbnailCacheMiB(int mib) {
    if (mib < 16 || mib > 8192) {
      m_lastSaveError = "Thumbnail cache budget must be between 16 and 8192 MiB";
      return false;
    }
    return save({{{"files", "thumbnail_cache_mib"}, literal(static_cast<std::int64_t>(mib))}});
  }

  std::vector<SavedPlace> FileManagerSettings::loadSavedPlaces() const {
    std::vector<SavedPlace> result;
    const auto* places = m_preferences["files"]["saved_places"].as_table();
    if (!places)
      return result;
    for (const auto& [id, place] : *places) {
      const auto* record = place.as_table();
      result.push_back(
          {std::string(id.str()),
           *(*record)["path"].value_exact<std::string>(),
           *(*record)["label"].value_exact<std::string>()}
      );
    }
    std::ranges::stable_sort(result, {}, [&](const auto& place) {
      return (*places)[place.id]["order"].value_or(std::int64_t{0});
    });
    return result;
  }

  bool FileManagerSettings::saveSavedPlaces(
      const std::vector<SavedPlace>& places,
      const std::vector<std::string>* order
  ) {
    std::vector<Change> changes;
    const auto previous = loadSavedPlaces();
    for (const auto& place : previous) {
      if (std::ranges::find(places, place.id, &SavedPlace::id) == places.end())
        changes.push_back({{"files", "saved_places", place.id}, std::nullopt});
    }
    std::int64_t lastOrder = 0;
    if (const auto* stored = m_preferences["files"]["saved_places"].as_table()) {
      for (const auto& [id, entry] : *stored) {
        lastOrder = std::max(lastOrder, (*entry.as_table())["order"].value_or(std::int64_t{0}));
      }
    }
    for (const auto& place : places) {
      const auto old = std::ranges::find(previous, place.id, &SavedPlace::id);
      if (old == previous.end()) {
        if (lastOrder == std::numeric_limits<std::int64_t>::max())
          return false;
        changes.push_back({{"files", "saved_places", place.id, "order"}, literal(++lastOrder)});
      }
      if (old == previous.end() || old->path != place.path)
        changes.push_back(
            {{"files", "saved_places", place.id, "path"}, literal(place.path.string())}
        );
      if (old == previous.end() || old->label != place.label)
        changes.push_back({{"files", "saved_places", place.id, "label"}, literal(place.label)});
    }
    if (order)
      changes.push_back({{"files", "place_order"}, arrayLiteral(*order)});
    return save(std::move(changes));
  }

  std::vector<std::string> FileManagerSettings::loadPlaceOrder() const {
    return readStrings(m_preferences["files"]["place_order"]);
  }

  bool FileManagerSettings::savePlaceOrder(const std::vector<std::string>& order) {
    return save({{{"files", "place_order"}, arrayLiteral(order)}});
  }

  std::vector<std::string> FileManagerSettings::loadHiddenMounts() const {
    return readStrings(m_preferences["files"]["hidden_mounts"]);
  }

  bool FileManagerSettings::saveHiddenMounts(const std::vector<std::string>& identities) {
    return save({{{"files", "hidden_mounts"}, arrayLiteral(identities)}});
  }

  // Stage 2: General preferences

  PickerPreferences FileManagerSettings::pickerPreferences() const {
    const auto files = m_preferences["files"];
    return {
        .startLast = files["picker_start_last"].value_or(false),
        .view = static_cast<PickerView>(files["picker_view"].value_or(0)),
        .sortField = static_cast<FileDialogSortField>(files["picker_sort_field"].value_or(0)),
        .descending = files["picker_descending"].value_or(false),
        .hidden = files["picker_hidden"].value_or(false),
        .zoom = files["picker_zoom"].value_or(100),
        .preview = files["picker_preview"].value_or(false),
    };
  }

  bool FileManagerSettings::setPickerStartLast(bool value) {
    return save({{{"files", "picker_start_last"}, literal(value)}});
  }

  bool FileManagerSettings::setPickerView(PickerView value) {
    return save({{{"files", "picker_view"}, literal(static_cast<std::int64_t>(value))}});
  }

  bool FileManagerSettings::setPickerSortField(FileDialogSortField value) {
    return save({{{"files", "picker_sort_field"}, literal(static_cast<std::int64_t>(value))}});
  }

  bool FileManagerSettings::setPickerDescending(bool value) {
    return save({{{"files", "picker_descending"}, literal(value)}});
  }

  bool FileManagerSettings::setPickerHidden(bool value) {
    return save({{{"files", "picker_hidden"}, literal(value)}});
  }

  bool FileManagerSettings::setPickerZoom(int value) {
    return save({{{"files", "picker_zoom"}, literal(static_cast<std::int64_t>(value))}});
  }

  bool FileManagerSettings::setPickerPreview(bool value) {
    return save({{{"files", "picker_preview"}, literal(value)}});
  }

  StartupLocation FileManagerSettings::startupLocation() const {
    const auto value =
        m_preferences["files"]["startup_location"].value_or<std::string_view>("home");
    if (value == "last")
      return StartupLocation::Last;
    if (value == "custom")
      return StartupLocation::Custom;
    return StartupLocation::Home;
  }

  bool FileManagerSettings::setStartupLocation(StartupLocation location) {
    const std::string_view key = location == StartupLocation::Last ? "last"
        : location == StartupLocation::Custom                      ? "custom"
                                                                   : "home";
    return save({{{"files", "startup_location"}, literal(std::string(key))}});
  }

  fs::path FileManagerSettings::startupCustomPath() const {
    return fs::path(m_preferences["files"]["startup_custom_path"].value_or<std::string_view>(""));
  }

  bool FileManagerSettings::setStartupCustomPath(const fs::path& path) {
    return save({{{"files", "startup_custom_path"}, literal(path.string())}});
  }

  bool FileManagerSettings::restoreTabs() const {
    return m_preferences["files"]["restore_tabs"].value_or(false);
  }

  bool FileManagerSettings::setRestoreTabs(bool restore) {
    return save({{{"files", "restore_tabs"}, literal(restore)}});
  }

  bool FileManagerSettings::rememberWindowGeometry() const {
    return m_preferences["files"]["remember_window_geometry"].value_or(true);
  }

  bool FileManagerSettings::setRememberWindowGeometry(bool remember) {
    return save({{{"files", "remember_window_geometry"}, literal(remember)}});
  }

  ExternalOpenMode FileManagerSettings::externalOpenMode() const {
    const auto value =
        m_preferences["files"]["external_open_mode"].value_or<std::string_view>("new_tab");
    return value == "new_window" ? ExternalOpenMode::NewWindow : ExternalOpenMode::NewTab;
  }

  bool FileManagerSettings::setExternalOpenMode(ExternalOpenMode mode) {
    return save(
        {{{"files", "external_open_mode"},
          literal(std::string(mode == ExternalOpenMode::NewWindow ? "new_window" : "new_tab"))}}
    );
  }

  bool FileManagerSettings::confirmCloseMultipleTabs() const {
    return m_preferences["files"]["confirm_close_multiple_tabs"].value_or(true);
  }

  bool FileManagerSettings::setConfirmCloseMultipleTabs(bool confirm) {
    return save({{{"files", "confirm_close_multiple_tabs"}, literal(confirm)}});
  }

  bool FileManagerSettings::confirmCloseActiveOperations() const {
    return m_preferences["files"]["confirm_close_active_operations"].value_or(true);
  }

  bool FileManagerSettings::setConfirmCloseActiveOperations(bool confirm) {
    return save({{{"files", "confirm_close_active_operations"}, literal(confirm)}});
  }

  // Stage 2: Appearance preferences

  bool FileManagerSettings::inheritShellTheme() const {
    return m_preferences["theme"]["inherit_shell"].value_or(true);
  }

  bool FileManagerSettings::setInheritShellTheme(bool inherit) {
    return save({{{"theme", "inherit_shell"}, literal(inherit)}});
  }

  std::optional<ThemeMode> FileManagerSettings::themeModeOverride() const {
    if (const auto value = m_preferences["theme"]["mode"].value_exact<std::string_view>()) {
      return nythera::theme::parseThemeModeOverride(*value);
    }
    return std::nullopt;
  }

  bool FileManagerSettings::setThemeModeOverride(std::optional<ThemeMode> mode) {
    if (!mode.has_value()) {
      return reset({"theme", "mode"});
    }
    return save({{{"theme", "mode"}, literal(std::string(nythera::theme::themeModeToken(*mode)))}});
  }

  nythera::theme::ApplicationThemeOverrides FileManagerSettings::applicationThemeOverrides() const {
    return nythera::theme::readApplicationThemeOverrides(m_preferences);
  }

  fs::path FileManagerSettings::themeFile() const {
    return fs::path(m_preferences["theme"]["theme_file"].value_or<std::string_view>(""));
  }

  bool FileManagerSettings::setThemeFile(const fs::path& path) {
    if (path.empty())
      return reset({"theme", "theme_file"});
    return save({{{"theme", "theme_file"}, literal(path.string())}});
  }

  std::map<ColorRole, Color> FileManagerSettings::themeColorOverrides() const {
    std::map<ColorRole, Color> overrides;
    const auto* colors = m_preferences["theme"]["colors"].as_table();
    if (colors == nullptr)
      return overrides;
    for (const auto& [key, value] : *colors) {
      const auto role = colorRoleFromToken(key.str());
      const auto hexText = value.value_exact<std::string_view>();
      if (!role || !hexText)
        continue;
      Color parsed;
      if (tryParseHexColor(*hexText, parsed))
        overrides.emplace(*role, parsed);
    }
    return overrides;
  }

  std::optional<Color> FileManagerSettings::themeColorOverride(ColorRole role) const {
    const auto hexText =
        m_preferences["theme"]["colors"][colorRoleToken(role)].value_exact<std::string_view>();
    if (!hexText)
      return std::nullopt;
    Color parsed;
    if (tryParseHexColor(*hexText, parsed))
      return parsed;
    return std::nullopt;
  }

  bool FileManagerSettings::setThemeColorOverride(ColorRole role, std::optional<Color> color) {
    const ConfigKeyPath key{"theme", "colors", std::string(colorRoleToken(role))};
    if (!color)
      return save({{key, std::nullopt}});
    const std::string hexText = color->a < 0.999F ? formatRgbaHex(*color) : formatRgbHex(*color);
    return save({{key, literal(hexText)}});
  }

  bool FileManagerSettings::clearAllThemeColorOverrides() {
    std::vector<Change> changes;
    if (const auto* colors = m_preferences["theme"]["colors"].as_table()) {
      for (const auto& [key, _] : *colors)
        changes.emplace_back(
            ConfigKeyPath{"theme", "colors", std::string(key.str())},
            std::nullopt
        );
    }
    changes.emplace_back(ConfigKeyPath{"theme", "colors"}, std::nullopt);
    return save(std::move(changes));
  }

  std::optional<std::string> FileManagerSettings::fontFamilyOverride() const {
    if (const auto value = m_preferences["files"]["font_family"].value_exact<std::string_view>()) {
      auto trimmed = StringUtils::trim(*value);
      if (!trimmed.empty())
        return trimmed;
    }
    return std::nullopt;
  }

  std::string FileManagerSettings::effectiveFontFamily() const {
    if (auto ovr = fontFamilyOverride())
      return *ovr;
    if (inheritShellTheme() && !m_inheritedPreferences.config().fontFamily.empty())
      return m_inheritedPreferences.config().fontFamily;
    return "sans-serif";
  }

  bool FileManagerSettings::setFontFamilyOverride(std::optional<std::string> family) {
    if (!family || StringUtils::trim(*family).empty())
      return reset({"files", "font_family"});
    return save({{{"files", "font_family"}, literal(StringUtils::trim(*family))}});
  }

  std::optional<std::string> FileManagerSettings::iconThemeOverride() const {
    if (const auto value = m_preferences["files"]["icon_theme"].value_exact<std::string_view>()) {
      auto trimmed = StringUtils::trim(*value);
      if (!trimmed.empty())
        return trimmed;
    }
    return std::nullopt;
  }

  bool FileManagerSettings::setIconThemeOverride(std::optional<std::string> theme) {
    if (!theme || StringUtils::trim(*theme).empty())
      return reset({"files", "icon_theme"});
    return save({{{"files", "icon_theme"}, literal(StringUtils::trim(*theme))}});
  }

  std::optional<bool> FileManagerSettings::animationsEnabledOverride() const {
    return m_preferences["files"]["animations_enabled"].value_exact<bool>();
  }

  bool FileManagerSettings::effectiveAnimationsEnabled() const {
    if (const auto ovr = animationsEnabledOverride())
      return *ovr;
    if (inheritShellTheme())
      return m_inheritedPreferences.config().animation.enabled;
    return true;
  }

  bool FileManagerSettings::setAnimationsEnabledOverride(std::optional<bool> enabled) {
    if (!enabled)
      return reset({"files", "animations_enabled"});
    return save({{{"files", "animations_enabled"}, literal(*enabled)}});
  }

  std::optional<float> FileManagerSettings::animationSpeedOverride() const {
    if (const auto value = m_preferences["files"]["animation_speed"].value<double>())
      return static_cast<float>(std::clamp(*value, 0.25, 4.0));
    return std::nullopt;
  }

  float FileManagerSettings::effectiveAnimationSpeed() const {
    if (const auto ovr = animationSpeedOverride())
      return *ovr;
    if (inheritShellTheme())
      return std::clamp(m_inheritedPreferences.config().animation.speed, 0.25F, 4.0F);
    return 1.0F;
  }

  bool FileManagerSettings::setAnimationSpeedOverride(std::optional<float> speed) {
    if (!speed)
      return reset({"files", "animation_speed"});
    const float clamped = std::clamp(*speed, 0.25F, 4.0F);
    return save({{{"files", "animation_speed"}, std::format("{:.2f}", clamped)}});
  }

  std::optional<bool> FileManagerSettings::hazeEnabledOverride() const {
    return m_preferences["files"]["haze_enabled"].value_exact<bool>();
  }

  bool FileManagerSettings::effectiveHazeEnabled() const {
    if (const auto ovr = hazeEnabledOverride())
      return *ovr;
    if (m_inheritedPreferences.hasLoadedConfig() && inheritShellTheme())
      return m_inheritedPreferences.config().panel.hazeEnabled;
    return false;
  }

  bool FileManagerSettings::setHazeEnabledOverride(std::optional<bool> enabled) {
    if (!enabled)
      return reset({"files", "haze_enabled"});
    return save({{{"files", "haze_enabled"}, literal(*enabled)}});
  }

  BrandingMode FileManagerSettings::brandingMode() const {
    const auto value = m_preferences["files"]["branding_mode"].value_or<std::string_view>("full");
    return ui::parseApplicationBrandingMode(value).value_or(ui::kDefaultApplicationBrandingMode);
  }

  bool FileManagerSettings::setBrandingMode(BrandingMode mode) {
    return save({
        {{"files", "branding_mode"}, literal(std::string(ui::applicationBrandingModeKey(mode)))},
    });
  }

  WindowDecorationsMode FileManagerSettings::windowDecorationsMode() const {
    const auto value =
        m_preferences["files"]["window_decorations"].value_or<std::string_view>("auto");
    if (value == "on")
      return WindowDecorationsMode::On;
    if (value == "off")
      return WindowDecorationsMode::Off;
    return WindowDecorationsMode::Auto;
  }

  bool FileManagerSettings::setWindowDecorationsMode(WindowDecorationsMode mode) {
    const std::string_view key = mode == WindowDecorationsMode::On ? "on"
        : mode == WindowDecorationsMode::Off                       ? "off"
                                                                   : "auto";
    return save({{{"files", "window_decorations"}, literal(std::string(key))}});
  }

  // Stage 2: Navigation preferences

  NewTabLocation FileManagerSettings::newTabLocation() const {
    const auto value =
        m_preferences["files"]["new_tab_location"].value_or<std::string_view>("home");
    if (value == "current")
      return NewTabLocation::Current;
    if (value == "custom")
      return NewTabLocation::Custom;
    if (value == "startup")
      return NewTabLocation::Startup;
    return NewTabLocation::Home;
  }

  bool FileManagerSettings::setNewTabLocation(NewTabLocation location) {
    const std::string_view key = location == NewTabLocation::Current ? "current"
        : location == NewTabLocation::Custom                         ? "custom"
        : location == NewTabLocation::Startup                        ? "startup"
                                                                     : "home";
    return save({{{"files", "new_tab_location"}, literal(std::string(key))}});
  }

  fs::path FileManagerSettings::newTabCustomPath() const {
    return fs::path(m_preferences["files"]["new_tab_custom_path"].value_or<std::string_view>(""));
  }

  bool FileManagerSettings::setNewTabCustomPath(const fs::path& path) {
    return save({{{"files", "new_tab_custom_path"}, literal(path.string())}});
  }

  NewTabPosition FileManagerSettings::newTabPosition() const {
    const auto value = m_preferences["files"]["new_tab_position"].value_or<std::string_view>("end");
    return value == "after_current" ? NewTabPosition::AfterCurrent : NewTabPosition::End;
  }

  bool FileManagerSettings::setNewTabPosition(NewTabPosition position) {
    return save(
        {{{"files", "new_tab_position"},
          literal(std::string(position == NewTabPosition::AfterCurrent ? "after_current" : "end"))}}
    );
  }

  MiddleClickFolderAction FileManagerSettings::middleClickFolder() const {
    const auto value =
        m_preferences["files"]["middle_click_folder"].value_or<std::string_view>("background_tab");
    if (value == "foreground_tab")
      return MiddleClickFolderAction::ForegroundTab;
    if (value == "new_window")
      return MiddleClickFolderAction::NewWindow;
    if (value == "none")
      return MiddleClickFolderAction::None;
    return MiddleClickFolderAction::BackgroundTab;
  }

  bool FileManagerSettings::setMiddleClickFolder(MiddleClickFolderAction action) {
    const std::string_view key = action == MiddleClickFolderAction::ForegroundTab ? "foreground_tab"
        : action == MiddleClickFolderAction::NewWindow                            ? "new_window"
        : action == MiddleClickFolderAction::None                                 ? "none"
                                                  : "background_tab";
    return save({{{"files", "middle_click_folder"}, literal(std::string(key))}});
  }

  ClickActivation FileManagerSettings::clickActivation() const {
    const auto value =
        m_preferences["files"]["click_activation"].value_or<std::string_view>("double");
    return value == "single" ? ClickActivation::Single : ClickActivation::Double;
  }

  bool FileManagerSettings::setClickActivation(ClickActivation activation) {
    return save(
        {{{"files", "click_activation"},
          literal(std::string(activation == ClickActivation::Single ? "single" : "double"))}}
    );
  }

  AddressBarMode FileManagerSettings::addressBarMode() const {
    const auto value =
        m_preferences["files"]["address_bar_mode"].value_or<std::string_view>("breadcrumbs");
    return value == "full_path" ? AddressBarMode::FullPath : AddressBarMode::Breadcrumbs;
  }

  bool FileManagerSettings::setAddressBarMode(AddressBarMode mode) {
    return save(
        {{{"files", "address_bar_mode"},
          literal(std::string(mode == AddressBarMode::FullPath ? "full_path" : "breadcrumbs"))}}
    );
  }

  AddressBarStyle FileManagerSettings::addressBarStyle() const {
    const auto value =
        m_preferences["files"]["address_bar_style"].value_or<std::string_view>("precision");
    if (value == "chevron_segments")
      return AddressBarStyle::ChevronSegments;
    if (value == "pathline")
      return AddressBarStyle::Pathline;
    return AddressBarStyle::Precision;
  }

  bool FileManagerSettings::setAddressBarStyle(AddressBarStyle style) {
    std::string token = "precision";
    switch (style) {
    case AddressBarStyle::Precision:
      break;
    case AddressBarStyle::ChevronSegments:
      token = "chevron_segments";
      break;
    case AddressBarStyle::Pathline:
      token = "pathline";
      break;
    }
    return save({{{"files", "address_bar_style"}, literal(std::move(token))}});
  }

  bool FileManagerSettings::showPlacesPersonal() const {
    return m_preferences["files"]["show_places_personal"].value_or(true);
  }

  bool FileManagerSettings::setShowPlacesPersonal(bool show) {
    return save({{{"files", "show_places_personal"}, literal(show)}});
  }

  bool FileManagerSettings::showPlacesDevices() const {
    return m_preferences["files"]["show_places_devices"].value_or(true);
  }

  bool FileManagerSettings::setShowPlacesDevices(bool show) {
    return save({{{"files", "show_places_devices"}, literal(show)}});
  }

  bool FileManagerSettings::showPlacesNetwork() const {
    return m_preferences["files"]["show_places_network"].value_or(true);
  }

  bool FileManagerSettings::setShowPlacesNetwork(bool show) {
    return save({{{"files", "show_places_network"}, literal(show)}});
  }

  bool FileManagerSettings::showPlacesCapacity() const {
    return m_preferences["files"]["show_places_capacity"].value_or(true);
  }

  bool FileManagerSettings::setShowPlacesCapacity(bool show) {
    return save({{{"files", "show_places_capacity"}, literal(show)}});
  }

  bool FileManagerSettings::recentActivityEnabled() const {
    return m_preferences["files"]["recent_activity_enabled"].value_or(true);
  }

  bool FileManagerSettings::setRecentActivityEnabled(bool enabled) {
    return save({{{"files", "recent_activity_enabled"}, literal(enabled)}});
  }

  bool FileManagerSettings::showRecentSidebar() const {
    return m_preferences["files"]["show_recent_sidebar"].value_or(true);
  }

  bool FileManagerSettings::setShowRecentSidebar(bool show) {
    return save({{{"files", "show_recent_sidebar"}, literal(show)}});
  }

  bool FileManagerSettings::showFrequentLocations() const {
    return m_preferences["files"]["show_frequent_locations"].value_or(true);
  }

  bool FileManagerSettings::setShowFrequentLocations(bool show) {
    return save({{{"files", "show_frequent_locations"}, literal(show)}});
  }

  int FileManagerSettings::frequentLocationsCount() const {
    return static_cast<int>(std::clamp<std::int64_t>(
        m_preferences["files"]["frequent_locations_count"].value_or(std::int64_t{5}),
        1,
        20
    ));
  }

  bool FileManagerSettings::setFrequentLocationsCount(int count) {
    if (count < 1 || count > 20) {
      m_lastSaveError = "Frequent locations count must be between 1 and 20";
      return false;
    }
    return save(
        {{{"files", "frequent_locations_count"}, literal(static_cast<std::int64_t>(count))}}
    );
  }

  RecentRetention FileManagerSettings::recentRetention() const {
    const auto value = m_preferences["files"]["recent_retention"].value_or<std::string_view>("30d");
    if (value == "7d")
      return RecentRetention::Days7;
    if (value == "90d")
      return RecentRetention::Days90;
    if (value == "indefinite")
      return RecentRetention::Indefinite;
    return RecentRetention::Days30;
  }

  bool FileManagerSettings::setRecentRetention(RecentRetention retention) {
    const std::string_view key = retention == RecentRetention::Days7 ? "7d"
        : retention == RecentRetention::Days90                       ? "90d"
        : retention == RecentRetention::Indefinite                   ? "indefinite"
                                                                     : "30d";
    return save({{{"files", "recent_retention"}, literal(std::string(key))}});
  }

  // Stage 3B: Size display, date/time formatting, Wastebin, and Undo/Redo preferences

  SizeFormat FileManagerSettings::sizeFormat() const {
    const auto value = m_preferences["files"]["size_format"].value_or<std::string_view>("binary");
    return value == "decimal" ? SizeFormat::Decimal : SizeFormat::Binary;
  }

  bool FileManagerSettings::setSizeFormat(SizeFormat format) {
    const std::string_view key = format == SizeFormat::Decimal ? "decimal" : "binary";
    return save({{{"files", "size_format"}, literal(std::string(key))}});
  }

  bool FileManagerSettings::showFolderItemCount() const {
    return m_preferences["files"]["show_folder_item_count"].value_or(true);
  }

  bool FileManagerSettings::setShowFolderItemCount(bool show) {
    return save({{{"files", "show_folder_item_count"}, literal(show)}});
  }

  DateTimeFormat FileManagerSettings::dateFormat() const {
    const auto value = m_preferences["files"]["date_format"].value_or<std::string_view>("iso");
    if (value == "adaptive")
      return DateTimeFormat::Adaptive;
    if (value == "relative")
      return DateTimeFormat::Relative;
    if (value == "locale")
      return DateTimeFormat::Locale;
    if (value == "custom")
      return DateTimeFormat::Custom;
    return DateTimeFormat::Iso;
  }

  bool FileManagerSettings::setDateFormat(DateTimeFormat format) {
    std::string_view key = "iso";
    switch (format) {
    case DateTimeFormat::Adaptive:
      key = "adaptive";
      break;
    case DateTimeFormat::Relative:
      key = "relative";
      break;
    case DateTimeFormat::Locale:
      key = "locale";
      break;
    case DateTimeFormat::Iso:
      key = "iso";
      break;
    case DateTimeFormat::Custom:
      key = "custom";
      break;
    }
    return save({{{"files", "date_format"}, literal(std::string(key))}});
  }

  std::string FileManagerSettings::dateCustomFormat() const {
    const auto value = m_preferences["files"]["date_custom_format"].value_exact<std::string_view>();
    if (value && nythera::files::isValidCustomDateFormat(*value))
      return std::string(*value);
    return std::string(nythera::files::kDefaultCustomDateFormat);
  }

  bool FileManagerSettings::setDateCustomFormat(std::string_view format) {
    if (!nythera::files::isValidCustomDateFormat(format)) {
      m_lastSaveError = "Custom date format must be non-empty and contain no control characters";
      return false;
    }
    return save({{{"files", "date_custom_format"}, literal(std::string(format))}});
  }

  nythera::files::FileDisplayFormat FileManagerSettings::displayFormat() const {
    return {
        .sizeUnits = sizeFormat(),
        .dateFormat = dateFormat(),
        .customDateFormat = dateCustomFormat(),
    };
  }

  bool FileManagerSettings::confirmMoveToWastebin() const {
    return m_preferences["files"]["confirm_move_to_wastebin"].value_or(false);
  }

  bool FileManagerSettings::setConfirmMoveToWastebin(bool confirm) {
    return save({{{"files", "confirm_move_to_wastebin"}, literal(confirm)}});
  }

  bool FileManagerSettings::confirmEmptyWastebin() const {
    return m_preferences["files"]["confirm_empty_wastebin"].value_or(true);
  }

  bool FileManagerSettings::setConfirmEmptyWastebin(bool confirm) {
    return save({{{"files", "confirm_empty_wastebin"}, literal(confirm)}});
  }

  bool FileManagerSettings::wastebinAutoCleanupEnabled() const {
    return m_preferences["files"]["wastebin_auto_cleanup_enabled"].value_or(false);
  }

  bool FileManagerSettings::setWastebinAutoCleanupEnabled(bool enabled) {
    return save({{{"files", "wastebin_auto_cleanup_enabled"}, literal(enabled)}});
  }

  int FileManagerSettings::wastebinAutoCleanupDays() const {
    const auto value = m_preferences["files"]["wastebin_auto_cleanup_days"].value_or(
        static_cast<std::int64_t>(kDefaultWastebinAutoCleanupDays)
    );
    return static_cast<int>(
        std::clamp<std::int64_t>(value, kMinWastebinAutoCleanupDays, kMaxWastebinAutoCleanupDays)
    );
  }

  bool FileManagerSettings::setWastebinAutoCleanupDays(int days) {
    if (days < kMinWastebinAutoCleanupDays || days > kMaxWastebinAutoCleanupDays) {
      m_lastSaveError = "Wastebin auto-cleanup age must be between 1 and 365 days";
      return false;
    }
    return save(
        {{{"files", "wastebin_auto_cleanup_days"}, literal(static_cast<std::int64_t>(days))}}
    );
  }

  bool FileManagerSettings::undoRedoEnabled() const {
    return m_preferences["files"]["undo_redo_enabled"].value_or(true);
  }

  bool FileManagerSettings::setUndoRedoEnabled(bool enabled) {
    return save({{{"files", "undo_redo_enabled"}, literal(enabled)}});
  }

  int FileManagerSettings::undoHistoryLimit() const {
    const auto value = m_preferences["files"]["undo_history_limit"].value_or(
        static_cast<std::int64_t>(kDefaultUndoHistoryLimit)
    );
    return static_cast<int>(
        std::clamp<std::int64_t>(value, kMinUndoHistoryLimit, kMaxUndoHistoryLimit)
    );
  }

  bool FileManagerSettings::setUndoHistoryLimit(int limit) {
    if (limit < kMinUndoHistoryLimit || limit > kMaxUndoHistoryLimit) {
      m_lastSaveError = "Undo history limit must be between 1 and 256 steps";
      return false;
    }
    return save({{{"files", "undo_history_limit"}, literal(static_cast<std::int64_t>(limit))}});
  }
} // namespace filemanager
