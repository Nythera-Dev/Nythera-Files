#pragma once

#include <filesystem>
#include <glib.h>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace filemanager {

  class PatternSelection {
  public:
    using Paths = std::unordered_set<std::string>;
    enum class Syntax { Wildcard, Regex };
    enum class Mode { Replace, Add, Deselect };

    struct Options {
      std::string text;
      Syntax syntax = Syntax::Wildcard;
      Mode mode = Mode::Replace;
      bool caseSensitive = false;
    };

    void open(const std::filesystem::path& directory, const Paths& selection, bool searching);
    void close() { m_open = false; }
    void leaveDirectory();
    void syncListing(const Paths& selection, bool searching);
    void setOptions(Options options);
    void renamePath(const std::string& oldPath, const std::string& newPath);

    [[nodiscard]] bool isOpen() const { return m_open; }
    [[nodiscard]] bool invalid() const;
    [[nodiscard]] bool canApply() const;
    [[nodiscard]] const Options& options() const;
    [[nodiscard]] bool selects(const std::string& path, const std::string& filename) const;

  private:
    struct Remembered {
      Options options;
      std::unique_ptr<GRegex, decltype(&g_regex_unref)> regex{nullptr, g_regex_unref};
    };

    std::unordered_map<std::filesystem::path, Remembered> m_directories;
    Remembered* m_current = nullptr;
    std::optional<Paths> m_browseBaseline;
    std::optional<Paths> m_searchBaseline;
    bool m_searching = false;
    bool m_open = false;
  };

} // namespace filemanager
