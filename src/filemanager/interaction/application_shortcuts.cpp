#include "filemanager/interaction/application_shortcuts.h"

#include "core/input/key_modifiers.h"
#include "core/input/key_symbols.h"
#include "filemanager/menus/menu_ids.h"
#include "filemanager/views/view_columns.h"
#include "util/string_utils.h"

#include <stdexcept>
#include <utility>
#include <xkbcommon/xkbcommon.h>

namespace filemanager::shortcuts {
  namespace {
    Definition define(
        std::string_view category,
        std::string id,
        std::string label,
        Route route,
        int command,
        std::string_view primary = {},
        std::string_view alternative = {},
        bool repeat = false
    ) {
      return {
          std::move(id),
          std::move(label),
          category,
          route,
          command,
          {parseChord(primary), parseChord(alternative)},
          repeat
      };
    }
  } // namespace

  const std::vector<Definition>& builtins() {
    using namespace menu_id;
    static const auto actions = [] {
      std::vector<Definition> definitions{
          define(
              "Window & Navigation",
              "new-window",
              "New Window",
              Route::File,
              kFileNewWindow,
              "Ctrl+n"
          ),
          define("Window & Navigation", "quit", "Quit", Route::File, kQuit, "Ctrl+q"),
          define(
              "Window & Navigation",
              "preferences",
              "Settings",
              Route::Edit,
              kPreferences,
              "Ctrl+comma"
          ),
          define(
              "Window & Navigation",
              "edit-location",
              "Edit Location",
              Route::Window,
              Location,
              "Ctrl+l",
              "Alt+d"
          ),
          define(
              "Window & Navigation",
              "parent",
              "Go to Parent Folder",
              Route::Window,
              Parent,
              "BackSpace",
              "Alt+Up"
          ),
          define("Window & Navigation", "back", "Go Back", Route::Window, Back, "Alt+Left"),
          define(
              "Window & Navigation",
              "forward",
              "Go Forward",
              Route::Window,
              Forward,
              "Alt+Right"
          ),
          define(
              "Window & Navigation",
              "home",
              "Go to Home Folder",
              Route::Window,
              Home,
              "Alt+Home"
          ),
          define(
              "Window & Navigation",
              "cancel",
              "Cancel, Close Search or Clear Selection",
              Route::Window,
              Cancel,
              "Escape"
          ),
          define(
              "Window & Navigation",
              "context-menu",
              "Open Context Menu",
              Route::Window,
              ContextMenu,
              "Menu",
              "Shift+F10"
          ),
          define("Tabs", "new-tab", "New Tab", Route::File, kNewTab, "Ctrl+t"),
          define("Tabs", "close-tab", "Close Tab", Route::File, kCloseTab, "Ctrl+w"),
          define(
              "Tabs",
              "reopen-tab",
              "Reopen Closed Tab",
              Route::File,
              kReopenClosedTab,
              "Ctrl+Shift+t"
          ),
          define(
              "Tabs",
              "next-tab",
              "Next Tab",
              Route::Window,
              NextTab,
              "Ctrl+Tab",
              "Ctrl+Next",
              true
          ),
          define(
              "Tabs",
              "previous-tab",
              "Previous Tab",
              Route::Window,
              PreviousTab,
              "Ctrl+Shift+Tab",
              "Ctrl+Prior",
              true
          ),
          define("Tabs", "duplicate-tab", "Duplicate Tab", Route::Window, DuplicateTab),
          define("Tabs", "close-other-tabs", "Close Other Tabs", Route::Window, CloseOtherTabs),
          define(
              "Tabs",
              "close-tabs-right",
              "Close Tabs to the Right",
              Route::Window,
              CloseTabsRight
          ),
          define("Tabs", "always-show-tabs", "Always Show Tab Bar", Route::View, kAlwaysShowTabBar),
          define(
              "Tabs",
              "background-tabs",
              "Open New Tabs in Background",
              Route::View,
              kOpenTabsInBackground
          ),
          define("View", "split-left", "Split Left", Route::View, kSplitLeft),
          define("View", "split-right", "Split Right", Route::View, kSplitRight),
          define("View", "split-up", "Split Up", Route::View, kSplitUp),
          define("View", "split-down", "Split Down", Route::View, kSplitDown),
          define("View", "close-split-pane", "Close Split Pane", Route::View, kCloseSplitPane),
          define("View", "focus-next-pane", "Focus Next Pane", Route::View, kFocusNextPane),
          define("Tabs", "tab-1", "Switch to Tab 1", Route::Window, Tab1, "Alt+1"),
          define("Tabs", "tab-2", "Switch to Tab 2", Route::Window, Tab2, "Alt+2"),
          define("Tabs", "tab-3", "Switch to Tab 3", Route::Window, Tab3, "Alt+3"),
          define("Tabs", "tab-4", "Switch to Tab 4", Route::Window, Tab4, "Alt+4"),
          define("Tabs", "tab-5", "Switch to Tab 5", Route::Window, Tab5, "Alt+5"),
          define("Tabs", "tab-6", "Switch to Tab 6", Route::Window, Tab6, "Alt+6"),
          define("Tabs", "tab-7", "Switch to Tab 7", Route::Window, Tab7, "Alt+7"),
          define("Tabs", "tab-8", "Switch to Tab 8", Route::Window, Tab8, "Alt+8"),
          define("Tabs", "last-tab", "Switch to Last Tab", Route::Window, LastTab, "Alt+9"),
          define("Edit & Selection", "undo", "Undo", Route::Edit, kUndo, "Ctrl+z"),
          define("Edit & Selection", "redo", "Redo", Route::Edit, kRedo, "Ctrl+Shift+z", "Ctrl+y"),
          define("Edit & Selection", "copy", "Copy", Route::Edit, kCopy, "Ctrl+c"),
          define("Edit & Selection", "cut", "Cut", Route::Edit, kCut, "Ctrl+x"),
          define("Edit & Selection", "paste", "Paste", Route::Edit, kPaste, "Ctrl+v"),
          define(
              "Edit & Selection",
              "copy-location",
              "Copy Location",
              Route::Window,
              CopyPath,
              "Ctrl+Shift+c"
          ),
          define(
              "Edit & Selection",
              "select-by-pattern",
              "Select by Pattern",
              Route::Tools,
              kSelectByPattern,
              "Ctrl+s"
          ),
          define("Edit & Selection", "select-all", "Select All", Route::Edit, kSelectAll, "Ctrl+a"),
          define(
              "Edit & Selection",
              "clear-selection",
              "Clear Selection",
              Route::Edit,
              kDeselectAll,
              "Ctrl+Shift+a"
          ),
          define(
              "Edit & Selection",
              "invert-selection",
              "Invert Selection",
              Route::Edit,
              kInvertSelection,
              "Ctrl+Shift+i"
          ),
          define(
              "Edit & Selection",
              "selection-up",
              "Move Selection Up",
              Route::Window,
              SelectionUp,
              "Up",
              "",
              true
          ),
          define(
              "Edit & Selection",
              "selection-down",
              "Move Selection Down",
              Route::Window,
              SelectionDown,
              "Down",
              "",
              true
          ),
          define(
              "Edit & Selection",
              "selection-left",
              "Move Selection Left",
              Route::Window,
              SelectionLeft,
              "Left",
              "",
              true
          ),
          define(
              "Edit & Selection",
              "selection-right",
              "Move Selection Right",
              Route::Window,
              SelectionRight,
              "Right",
              "",
              true
          ),
          define(
              "Edit & Selection",
              "selection-home",
              "Move Selection to Start",
              Route::Window,
              SelectionHome,
              "Home",
              "",
              true
          ),
          define(
              "Edit & Selection",
              "selection-end",
              "Move Selection to End",
              Route::Window,
              SelectionEnd,
              "End",
              "",
              true
          ),
          define(
              "Edit & Selection",
              "selection-pageup",
              "Move Selection Page Up",
              Route::Window,
              SelectionPageUp,
              "Prior",
              "",
              true
          ),
          define(
              "Edit & Selection",
              "selection-pagedown",
              "Move Selection Page Down",
              Route::Window,
              SelectionPageDown,
              "Next",
              "",
              true
          ),
          define(
              "Edit & Selection",
              "select-focused",
              "Select Focused Item",
              Route::Window,
              SelectSpace,
              "Ctrl+space",
              "Shift+space"
          ),
          define(
              "Edit & Selection",
              "add-selection-range",
              "Add Range to Selection",
              Route::Window,
              AddSelectionRange,
              "Ctrl+Shift+space"
          ),
          define("Files", "open", "Open", Route::File, kFileOpen, "Return"),
          define("Files", "open-in-tab", "Open in New Tab", Route::File, kFileOpenInNewTab),
          define("Files", "open-in-window", "Open in New Window", Route::File, kFileOpenNewWindow),
          define("Files", "open-with", "Open With…", Route::File, kFileOpenWith),
          define("Files", "properties", "Properties", Route::File, kFileProperties, "Alt+Return"),
          define("Files", "new-folder", "New Folder", Route::File, kCreateFolder, "Ctrl+Shift+n"),
          define("Files", "rename", "Rename", Route::Edit, kRename, "F2"),
          define("Files", "wastebin", "Move to Wastebin", Route::Edit, kTrash, "Delete"),
          define(
              "Files",
              "delete",
              "Delete Permanently",
              Route::Edit,
              kDeletePermanently,
              "Shift+Delete"
          ),
          define("Files", "duplicate", "Duplicate", Route::Edit, kDuplicate),
          define("Files", "new-empty-file", "New Empty File", Route::File, kCreateEmptyFile),
          define("Files", "new-text-file", "New Text File", Route::File, kCreateTextFile),
          define("Files", "new-document", "New Document", Route::File, kCreateDocument),
          define("Files", "new-spreadsheet", "New Spreadsheet", Route::File, kCreateSpreadsheet),
          define("Files", "new-presentation", "New Presentation", Route::File, kCreatePresentation),
          define("Files", "create-symlink", "Create Symlink…", Route::Edit, kManualSymlink),
          define(
              "Files",
              "symlink-selection",
              "Create Symlink to Selection",
              Route::Edit,
              kSelectionSymlink
          ),
          define("Files", "restore", "Restore from Wastebin", Route::Edit, kRestore),
          define("Files", "restore-to", "Restore from Wastebin to…", Route::Edit, kRestoreTo),
          define("Files", "empty-wastebin", "Empty Wastebin", Route::Empty, kEmptyWastebin),
          define("Files", "pin-to-places", "Add to Places", Route::File, kFilePinToPlaces),
          define(
              "Files",
              "pin-current",
              "Add Current Folder to Places",
              Route::Empty,
              kPinCurrentToPlaces
          ),
          define("Files", "link-target", "Go to Link Target", Route::Item, kGoToLinkTarget),
          define(
              "Files",
              "containing-folder",
              "Open Containing Folder",
              Route::Item,
              kOpenContainingFolder
          ),
          define("View", "quick-look", "Quick Look", Route::View, kQuickLook, "space"),
          define("View", "toggle-preview", "Toggle Preview Pane", Route::Window, Preview, "F8"),
          define("View", "refresh", "Refresh", Route::View, kRefresh, "F5", "Ctrl+r"),
          define("View", "hidden", "Show Hidden Files", Route::View, kShowHidden, "Ctrl+h"),
          define("View", "zoom-in", "Zoom In", Route::View, kZoomIn, "Ctrl+plus", "", true),
          define("View", "zoom-out", "Zoom Out", Route::View, kZoomOut, "Ctrl+minus", "", true),
          define("View", "reset-zoom", "Reset Zoom", Route::View, kResetZoom, "Ctrl+0"),
          define("View", "list-view", "List View", Route::View, kListView),
          define("View", "grid-view", "Grid View", Route::View, kGridView),
          define("View", "toggle-view", "Toggle List/Grid View", Route::View, kToggleViewMode),
          define("View", "folders-first", "Folders First", Route::View, kFoldersFirst),
          define("View", "hidden-last", "Hidden Items Last", Route::View, kHiddenLast),
          define("View", "ascending", "Sort Ascending", Route::View, kSortAscending),
          define("View", "descending", "Sort Descending", Route::View, kSortDescending),
          define("View", "sort-name", "Sort by Name", Route::View, kSortName),
          define("View", "sort-size", "Sort by Size", Route::View, kSortSize),
          define("View", "sort-modified", "Sort by Modified", Route::View, kSortModified),
          define("View", "sort-created", "Sort by Created", Route::View, kSortCreated),
          define("View", "sort-accessed", "Sort by Accessed", Route::View, kSortAccessed),
          define("View", "sort-type", "Sort by Type", Route::View, kSortType),
          define("View", "sort-location", "Sort by Location", Route::View, kSortLocation),
          define("View", "preview-hidden", "Hide Preview Pane", Route::View, kPreviewHidden),
          define(
              "View",
              "preview-information",
              "Show Information Pane",
              Route::View,
              kPreviewInformation
          ),
          define("View", "preview-full", "Show Full Preview Pane", Route::View, kPreviewFull),
          define("View", "thumbnails-never", "Disable Thumbnails", Route::View, kThumbnailsNever),
          define(
              "View",
              "thumbnails-local",
              "Thumbnails on Local Filesystems",
              Route::View,
              kThumbnailsLocal
          ),
          define(
              "View",
              "thumbnails-all",
              "Thumbnails on All Filesystems",
              Route::View,
              kThumbnailsAll
          ),
          define(
              "View",
              "inspect-thumbnails",
              "Inspect Thumbnail Cache",
              Route::View,
              kInspectThumbnailCache
          ),
          define(
              "View",
              "clear-thumbnails",
              "Clear Thumbnail Cache",
              Route::View,
              kClearThumbnailCache
          ),
          define("View", "fit-columns", "Fit All Columns", Route::View, kFitAllColumns),
          define("View", "save-folder-view", "Save Folder View", Route::View, kSaveFolderView),
          define("View", "reset-folder-view", "Reset Folder View", Route::View, kResetFolderView),
          define("View", "menu-visible", "Show Menu Bar", Route::View, kShowMenuBar),
          define("Search", "find", "Search Files and Folders", Route::Window, Find, "Ctrl+f"),
          define(
              "Search",
              "search-scope-menu",
              "Open Search Scope Menu",
              Route::Window,
              SearchScopeMenu
          ),
          define(
              "Search",
              "search-mode-menu",
              "Open Search Mode Menu",
              Route::Window,
              SearchModeMenu
          ),
          define(
              "Search",
              "search-history-menu",
              "Open Search History",
              Route::Window,
              SearchHistoryMenu
          ),
          define(
              "Search",
              "define-search",
              "Define Custom Search",
              Route::Search,
              kDefineCustomSearch
          ),
          define(
              "Search",
              "manage-searches",
              "Manage Custom Searches",
              Route::Search,
              kManageCustomSearches
          ),
          define(
              "Search",
              "search-system",
              "Include System Directories in Search",
              Route::Search,
              kSearchIncludeSystem
          ),
          define(
              "Search",
              "search-hidden",
              "Include Hidden Files in Search",
              Route::Search,
              kSearchShowHidden
          ),
          define(
              "Search",
              "search-links",
              "Follow Symbolic Links in Search",
              Route::Search,
              kSearchFollowLinks
          ),
          define(
              "Search",
              "clear-search-history",
              "Clear Search History",
              Route::Search,
              kSearchHistoryClear
          ),
          define(
              "Search",
              "scope-recursive",
              "Search Current Folder and Subfolders",
              Route::Search,
              kFirstSearchScope
          ),
          define(
              "Search",
              "scope-folder",
              "Search Current Folder",
              Route::Search,
              kFirstSearchScope + 1
          ),
          define("Search", "scope-home", "Search Home", Route::Search, kFirstSearchScope + 2),
          define(
              "Search",
              "scope-local",
              "Search Local Drives",
              Route::Search,
              kFirstSearchScope + 3
          ),
          define("Search", "scope-all", "Search All Drives", Route::Search, kFirstSearchScope + 4),
          define("Search", "match-contiguous", "Match Substring", Route::Search, kFirstSearchMode),
          define("Search", "match-fuzzy", "Match Fuzzy", Route::Search, kFirstSearchMode + 1),
          define("Search", "match-start", "Match Start", Route::Search, kFirstSearchMode + 2),
          define("Search", "match-end", "Match End", Route::Search, kFirstSearchMode + 3),
          define("Search", "match-exclude", "Exclude Match", Route::Search, kFirstSearchMode + 4),
          define("Search", "match-exact", "Match Exactly", Route::Search, kFirstSearchMode + 5),
          define(
              "Search",
              "match-none",
              "Disable Name Matching",
              Route::Search,
              kFirstSearchMode + 6
          ),
          define("Tools", "terminal", "Open Terminal Here", Route::ExternalTool, 0),
          define("Tools", "disk-usage", "Analyse Disk Usage", Route::ExternalTool, 1),
          define("Tools", "compare", "Compare Files", Route::ExternalTool, 2),
          define("Tools", "archive-manager", "Open in Archive Manager", Route::ExternalTool, 3),
          define("Tools", "checksum", "Checksum", Route::Tools, kChecksum),
          define(
              "Tools",
              "administrator",
              "Act as Administrator",
              Route::Tools,
              kActAsAdministrator
          ),
          define(
              "Tools",
              "open-as-administrator",
              "Open Folder as Administrator",
              Route::Item,
              kOpenFolderAsAdministrator
          ),
          define(
              "Tools",
              "save-protected",
              "Save Protected Changes Back",
              Route::File,
              kSaveProtectedChanges
          ),
          define("Archives", "browse-archive", "Browse Archive", Route::Item, kBrowseArchive),
          define("Archives", "compress-to", "Compress To…", Route::Tools, kCompressTo),
          define("Archives", "compress-zip", "Compress as ZIP", Route::Tools, kCompressZip),
          define(
              "Archives",
              "compress-tar-gzip",
              "Compress as TAR.GZ",
              Route::Tools,
              kCompressTarGzip
          ),
          define("Archives", "extract-here", "Extract Here", Route::Tools, kExtractHere),
          define("Archives", "extract-folder", "Extract to Folder", Route::Tools, kExtractFolder),
          define("Archives", "extract-to", "Extract To…", Route::Tools, kExtractTo),
          define(
              "Archives",
              "extract-members",
              "Extract Selected Archive Members",
              Route::Tools,
              kExtractSelected
          ),
          define(
              "Archives",
              "open-member-with",
              "Open Archive Member With…",
              Route::Item,
              kOpenArchiveMemberWith
          ),
          define(
              "Archives",
              "avoid-extra-folders",
              "Avoid Redundant Extraction Folders",
              Route::Tools,
              kAvoidRedundantExtractionFolders
          ),
          define("Places", "place-open", "Open Focused Place", Route::Places, kPlaceOpen),
          define(
              "Places",
              "place-open-tab",
              "Open Place in New Tab",
              Route::Places,
              kPlaceOpenInNewTab
          ),
          define(
              "Places",
              "place-open-window",
              "Open Place in New Window",
              Route::Places,
              kPlaceOpenNewWindow
          ),
          define("Places", "place-properties", "Place Properties", Route::Places, kPlaceProperties),
          define("Places", "place-remove", "Remove from Places", Route::Places, kPlaceRemove),
          define("Places", "place-pin", "Pin to Places", Route::Places, kPlacePin),
          define("Places", "place-mount", "Mount Device", Route::Places, kPlaceMount),
          define("Places", "place-unmount", "Unmount Device", Route::Places, kPlaceUnmount),
          define("Places", "place-eject", "Eject Device", Route::Places, kPlaceEject),
          define("Places", "place-hide", "Hide from Places", Route::Places, kPlaceHide),
          define("Places", "place-unhide", "Show in Places", Route::Places, kPlaceUnhide),
          define(
              "Places",
              "show-hidden-mounts",
              "Show Hidden Mounts",
              Route::Places,
              kPlaceToggleShowHidden
          ),
          define("Menus & Help", "menu-bar", "Focus Menu Bar", Route::Window, MenuBar, "F10"),
          define("Menus & Help", "file-menu", "Open File Menu", Route::Window, FileMenu, "Alt+f"),
          define("Menus & Help", "edit-menu", "Open Edit Menu", Route::Window, EditMenu, "Alt+e"),
          define("Menus & Help", "view-menu", "Open View Menu", Route::Window, ViewMenu, "Alt+v"),
          define(
              "Menus & Help",
              "tools-menu",
              "Open Tools Menu",
              Route::Window,
              ToolsMenu,
              "Alt+t"
          ),
          define("Menus & Help", "help-menu", "Open Help Menu", Route::Window, HelpMenu, "Alt+h"),
          define(
              "Menus & Help",
              "keyboard-shortcuts",
              "Keyboard Shortcuts",
              Route::Help,
              kKeyboardShortcuts
          ),
          define("Menus & Help", "patch-notes", "Patch Notes", Route::Help, kPatchNotes),
          define("Menus & Help", "report-bug", "Report a Bug", Route::Help, kReportBug),
          define("Menus & Help", "github", "Nythera Files on GitHub", Route::Help, kGitHub),
          define("Menus & Help", "about", "About Nythera Files", Route::Help, kAboutFiles),
      };
      for (const auto& column : kViewColumns) {
        const auto index = static_cast<int>(column);
        const std::string label(kViewColumnLabels[viewColumnIndex(column)]);
        auto name = StringUtils::toLower(label);
        std::ranges::replace(name, ' ', '-');
        definitions.push_back(define(
            "Columns",
            "fit-column-" + name,
            "Fit " + label + " Column",
            Route::View,
            kFirstFitColumn + index
        ));
        if (column != ViewColumn::Name)
          definitions.push_back(define(
              "Columns",
              "show-column-" + name,
              "Show " + label + " Column",
              Route::View,
              kFirstColumnAction + index
          ));
      }
      return definitions;
    }();
    return actions;
  }

  std::string customId(std::string_view id) { return std::string(kCustomPrefix) + std::string(id); }

  KeyChord normalize(KeyChord chord) {
    chord.modifiers &= KeyMod::Ctrl | KeyMod::Shift | KeyMod::Alt | KeyMod::Super;
    chord.sym = xkb_keysym_to_lower(chord.sym);
    switch (chord.sym) {
    case XKB_KEY_ISO_Left_Tab:
      chord.sym = XKB_KEY_Tab;
      chord.modifiers |= KeyMod::Shift;
      break;
    case XKB_KEY_KP_Enter:
      chord.sym = XKB_KEY_Return;
      break;
    case XKB_KEY_KP_Delete:
      chord.sym = XKB_KEY_Delete;
      break;
    case XKB_KEY_KP_Page_Up:
      chord.sym = XKB_KEY_Prior;
      break;
    case XKB_KEY_KP_Page_Down:
      chord.sym = XKB_KEY_Next;
      break;
    case XKB_KEY_KP_Add:
      chord.sym = XKB_KEY_plus;
      break;
    case XKB_KEY_KP_Subtract:
      chord.sym = XKB_KEY_minus;
      break;
    case XKB_KEY_KP_0:
      chord.sym = XKB_KEY_0;
      break;
    default:
      break;
    }
    if (chord.sym == XKB_KEY_equal && chord.modifiers == KeyMod::Ctrl)
      chord.sym = XKB_KEY_plus;
    if (chord.sym == XKB_KEY_plus && chord.modifiers == (KeyMod::Ctrl | KeyMod::Shift))
      chord.modifiers = KeyMod::Ctrl;
    return chord;
  }

  bool valid(KeyChord chord) {
    chord = normalize(chord);
    return chord.sym != XKB_KEY_NoSymbol
        && !KeySymbol::isModifier(chord.sym)
        && (chord.modifiers & KeyMod::Super) == 0
        && (chord.sym != XKB_KEY_Tab || (chord.modifiers & ~KeyMod::Shift) != 0);
  }

  std::optional<KeyChord> parseChord(std::string_view spec) {
    try {
      if (const auto chord = parseKeyChordSpec(spec); chord && valid(*chord))
        return normalize(*chord);
    } catch (const std::runtime_error&) {
      // The shared parser rejects unsupported modifiers.
    }
    return std::nullopt;
  }

  const Bindings& effective(const Definition& action, const Overrides& overrides) {
    const auto found = overrides.find(action.id);
    return found == overrides.end() ? action.defaults : found->second;
  }

  std::vector<Slot> conflicts(
      std::span<const Definition> actions,
      const Overrides& overrides,
      const Slot& target,
      KeyChord chord
  ) {
    std::vector<Slot> result;
    chord = normalize(chord);
    for (const auto& action : actions) {
      const auto& bindings = effective(action, overrides);
      for (std::size_t index = 0; index < bindings.size(); ++index) {
        if (bindings[index] == chord && (action.id != target.id || index != target.index))
          result.push_back({action.id, index});
      }
    }
    return result;
  }

  const Definition*
  resolve(std::span<const Definition> actions, const Overrides& overrides, KeyChord chord) {
    chord = normalize(chord);
    for (const auto& action : actions) {
      const auto& keys = effective(action, overrides);
      if (keys[0] == chord || keys[1] == chord)
        return &action;
    }
    return nullptr;
  }

  bool isSelectionMovement(int command) {
    return command >= SelectionUp && command <= SelectionPageDown;
  }

  bool isEditorKey(KeyChord chord) {
    if (isPlainPrintableKey(xkb_keysym_to_utf32(chord.sym), chord.modifiers, false)
        || chord.modifiers == KeyMod::Shift)
      return true;
    if (chord.modifiers == KeyMod::Ctrl) {
      if (chord.sym == XKB_KEY_a
          || chord.sym == XKB_KEY_e
          || chord.sym == XKB_KEY_k
          || chord.sym == XKB_KEY_w
          || chord.sym == XKB_KEY_c
          || chord.sym == XKB_KEY_v
          || chord.sym == XKB_KEY_x
          || chord.sym == XKB_KEY_z
          || chord.sym == XKB_KEY_u
          || chord.sym == XKB_KEY_y)
        return true;
    }
    if (chord.sym >= XKB_KEY_Home && chord.sym <= XKB_KEY_End)
      return (chord.modifiers & (KeyMod::Alt | KeyMod::Super)) == 0;
    return KeySymbol::isEnter(chord.sym)
        || chord.sym == XKB_KEY_Escape
        || chord.sym == XKB_KEY_BackSpace
        || chord.sym == XKB_KEY_Delete
        || chord.sym == XKB_KEY_Insert
        || chord.sym == XKB_KEY_Menu;
  }

  bool allowedInText(int command, KeyChord chord) {
    if ((command == NextTab || command == PreviousTab)
        && chord.modifiers == KeyMod::Ctrl
        && (chord.sym == XKB_KEY_Prior || chord.sym == XKB_KEY_Next))
      return true;
    return !isEditorKey(chord)
        && (command == Find
            || command == Location
            || command == menu_id::kSelectByPattern
            || command == NextTab
            || command == PreviousTab
            || command == menu_id::kRefresh);
  }
} // namespace filemanager::shortcuts
