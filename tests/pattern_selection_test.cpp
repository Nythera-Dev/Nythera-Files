#include "filemanager/interaction/pattern_selection.h"
#include "test_check.h"

int main() {
  return nythera::test::runTest([] {
    using Pattern = filemanager::PatternSelection;
    const std::string alpha = "Alpha.TXT";
    const std::string beta = "beta.txt";
    const std::string folder = "sub";
    Pattern pattern;
    pattern.open("/listing", {alpha, folder}, false);
    const auto set = [&](std::string text,
                         Pattern::Mode mode,
                         Pattern::Syntax syntax = Pattern::Syntax::Wildcard,
                         bool sensitive = false) {
      pattern.setOptions({std::move(text), syntax, mode, sensitive});
    };
    const auto check = [&](const Pattern::Paths& expected) {
      TEST_CHECK(pattern.canApply());
      for (const auto& name : {alpha, beta, folder})
        TEST_CHECK(pattern.selects(name, name) == expected.contains(name));
    };
    set("[ab]*.txt", Pattern::Mode::Replace, Pattern::Syntax::Wildcard, true);
    check({beta});
    set("beta.txt", Pattern::Mode::Add);
    check({alpha, beta, folder});
    set("Alpha.*", Pattern::Mode::Add);
    check({alpha, folder});
    set("Alpha.*", Pattern::Mode::Deselect);
    check({folder});
    set("beta", Pattern::Mode::Replace, Pattern::Syntax::Regex);
    check({beta});
    set("^beta$", Pattern::Mode::Replace, Pattern::Syntax::Regex);
    check({});
    set(R"(\.txt$)", Pattern::Mode::Replace, Pattern::Syntax::Regex);
    check({alpha, beta});
    set(R"(\.txt$)", Pattern::Mode::Replace, Pattern::Syntax::Regex, true);
    check({beta});
    set(R"((?i)\.txt$)", Pattern::Mode::Replace, Pattern::Syntax::Regex, true);
    check({alpha, beta});
    set(R"((?-i)\.txt$)", Pattern::Mode::Replace, Pattern::Syntax::Regex);
    check({beta});
    set("Alpha[.]TXT|beta[.]txt", Pattern::Mode::Replace, Pattern::Syntax::Regex);
    check({alpha, beta});
    for (const auto syntax : {Pattern::Syntax::Wildcard, Pattern::Syntax::Regex}) {
      const char* betaPattern = syntax == Pattern::Syntax::Wildcard ? "beta.txt" : "beta";
      const char* alphaPattern = syntax == Pattern::Syntax::Wildcard ? "Alpha.*" : "Alpha";
      set(betaPattern, Pattern::Mode::Replace, syntax);
      check({beta});
      set("", Pattern::Mode::Replace, syntax);
      check({});
      set(betaPattern, Pattern::Mode::Add, syntax);
      check({alpha, beta, folder});
      set("", Pattern::Mode::Add, syntax);
      check({alpha, folder});
      set(alphaPattern, Pattern::Mode::Deselect, syntax);
      check({folder});
      set("", Pattern::Mode::Deselect, syntax);
      check({alpha, folder});
    }
  });
}
