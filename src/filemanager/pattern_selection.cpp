#include "filemanager/pattern_selection.h"

#include <fnmatch.h>
#include <utility>

namespace filemanager {

  void PatternSelection::open(const std::filesystem::path& directory, const Paths& selection, bool searching) {
    m_current = &m_directories[directory];
    m_open = true;
    syncListing(selection, searching);
  }

  void PatternSelection::leaveDirectory() {
    close();
    m_current = nullptr;
    m_browseBaseline.reset();
    m_searchBaseline.reset();
  }

  void PatternSelection::syncListing(const Paths& selection, bool searching) {
    m_searching = searching;
    if (!searching)
      m_searchBaseline.reset();
    auto& baseline = searching ? m_searchBaseline : m_browseBaseline;
    if (m_open && !baseline)
      baseline = selection;
  }

  void PatternSelection::setOptions(Options options) {
    m_current->options = std::move(options);
    const auto& current = m_current->options;
    m_current->regex.reset();
    if (current.syntax == Syntax::Regex && !current.text.empty()) {
      const auto flags = current.caseSensitive ? GRegexCompileFlags{} : G_REGEX_CASELESS;
      // Group alternatives before anchoring. Use absolute anchors even with multiline options.
      m_current->regex.reset(
          g_regex_new(("\\A(?:" + current.text + ")\\z").c_str(), flags, G_REGEX_MATCH_DEFAULT, nullptr)
      );
    }
  }

  const PatternSelection::Options& PatternSelection::options() const { return m_current->options; }

  bool PatternSelection::invalid() const {
    return m_current && options().syntax == Syntax::Regex && !options().text.empty() && !m_current->regex;
  }

  bool PatternSelection::canApply() const { return m_open && !options().text.empty() && !invalid(); }

  void PatternSelection::renamePath(const std::string& oldPath, const std::string& newPath) {
    for (auto* baseline : {&m_browseBaseline, &m_searchBaseline}) {
      if (*baseline && (*baseline)->erase(oldPath))
        (*baseline)->insert(newPath);
    }
  }

  bool PatternSelection::selects(const std::string& path, const std::string& filename) const {
    const auto& current = options();
    bool matches;
    if (current.syntax == Syntax::Wildcard) {
      matches = fnmatch(current.text.c_str(), filename.c_str(), current.caseSensitive ? 0 : FNM_CASEFOLD) == 0;
    } else {
      // Unix filenames can contain non-UTF-8 bytes. Use the replacement character for those bytes.
      const auto length = static_cast<gssize>(filename.size());
      g_autofree gchar* valid =
          g_utf8_validate(filename.data(), length, nullptr) ? nullptr : g_utf8_make_valid(filename.data(), length);
      matches = g_regex_match(m_current->regex.get(), valid ? valid : filename.c_str(), G_REGEX_MATCH_DEFAULT, nullptr);
    }
    const auto& baseline = m_searching ? *m_searchBaseline : *m_browseBaseline;
    switch (current.mode) {
    case Mode::Replace:
      return matches;
    case Mode::Add:
      return matches || baseline.contains(path);
    case Mode::Deselect:
      return !matches && baseline.contains(path);
    }
    return false;
  }

} // namespace filemanager
