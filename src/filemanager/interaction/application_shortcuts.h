#pragma once

#include "core/input/key_chord.h"

#include <array>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace filemanager::shortcuts {

  enum class Route {
    Window,
    File,
    Edit,
    View,
    Tools,
    Help,
    Item,
    Empty,
    Search,
    Places,
    ExternalTool,
    Custom
  };

  struct Definition {
    std::string id;
    std::string label;
    std::string_view category;
    Route route;
    int command;
    std::array<std::optional<KeyChord>, 2> defaults;
    bool repeat = false;
  };

  enum Command {
    Cancel = -100,
    Find,
    Location,
    ContextMenu,
    Parent,
    Back,
    Forward,
    Home,
    Preview,
    NextTab,
    PreviousTab,
    CopyPath,
    SelectionUp,
    SelectionDown,
    SelectionLeft,
    SelectionRight,
    SelectionHome,
    SelectionEnd,
    SelectionPageUp,
    SelectionPageDown,
    MenuBar,
    FileMenu,
    EditMenu,
    ViewMenu,
    ToolsMenu,
    HelpMenu,
    Tab1,
    Tab2,
    Tab3,
    Tab4,
    Tab5,
    Tab6,
    Tab7,
    Tab8,
    LastTab,
    DuplicateTab,
    CloseOtherTabs,
    CloseTabsRight,
    SelectSpace,
    AddSelectionRange,
    SearchScopeMenu,
    SearchModeMenu,
    SearchHistoryMenu,
  };

  using Bindings = std::array<std::optional<KeyChord>, 2>;
  using Overrides = std::map<std::string, Bindings, std::less<>>;

  struct Slot {
    std::string id;
    std::size_t index;
    bool operator==(const Slot&) const = default;
  };

  const std::vector<Definition>& builtins();
  inline constexpr std::string_view kCustomPrefix = "custom:";
  std::string customId(std::string_view id);
  KeyChord normalize(KeyChord chord);
  std::optional<KeyChord> parseChord(std::string_view spec);
  bool valid(KeyChord chord);
  const Bindings& effective(const Definition& action, const Overrides& overrides);
  std::vector<Slot> conflicts(
      std::span<const Definition> actions,
      const Overrides& overrides,
      const Slot& target,
      KeyChord chord
  );
  const Definition*
  resolve(std::span<const Definition> actions, const Overrides& overrides, KeyChord chord);
  bool isSelectionMovement(int command);
  bool allowedInText(int command, KeyChord chord);
  bool isEditorKey(KeyChord chord);

} // namespace filemanager::shortcuts
