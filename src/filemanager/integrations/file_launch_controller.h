#pragma once

#include "config/appearance.h"
#include "filemanager/admin/protected_file_manager.h"
#include "filemanager/integrations/external_tools.h"
#include "filemanager/menus/menu_ids.h"
#include "filemanager/workspace/tab_manager.h"
#include "ui/controls/context_menu_popup.h"
#include "ui/dialogs/search_picker_popup.h"
#include "wayland/toplevel_surface.h"
#include "wayland/wayland_connection.h"

#include <cstddef>
#include <filesystem>
#include <functional>
#include <gio/gio.h>
#include <memory>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

class LayerPopupHostRegistry;
class RenderContext;

namespace filemanager {

  class FileManagerSettings;

  /// Coordinates MIME probing, application discovery, Open With, external tools,
  /// and protected/standard file launching.
  class FileLaunchController {
  public:
    struct Callbacks {
      std::function<ToplevelSurface*()> mainSurface;
      std::function<const std::unordered_set<std::string>&()> selectedPaths;
      std::function<std::vector<std::string>()> selectedPathsOrdered;
      std::function<void(std::string)> onStatus;
      std::function<void(const std::filesystem::path&)> onFileOpened;
    };

    FileLaunchController(
        WaylandConnection& wayland,
        RenderContext& renderContext,
        TabManager& tabs,
        ProtectedFileManager& protectedFiles,
        FileManagerSettings& settings,
        Callbacks callbacks
    );
    ~FileLaunchController();

    void initializePicker(AppearanceProvider& appearance, LayerPopupHostRegistry& pickerHosts);
    void closeApplicationPicker();

    [[nodiscard]] bool isApplicationPickerOpen() const;
    bool handleAppPickerPointer(const PointerEvent& event);
    bool handleKeyboard(const KeyboardEvent& event);

    void clearOpenWithApplications();
    void
    appendOpenWithEntries(const FileEntry& target, std::vector<ContextMenuControlEntry>& entries);
    void openApplicationChooser(const std::filesystem::path& target);
    bool launchOpenWithApp(std::size_t index, const std::filesystem::path& target);

    [[nodiscard]] std::vector<ContextMenuControlEntry> externalToolMenuRows();
    bool launchExternalTool(std::size_t index);
    void openTerminalHere(const std::filesystem::path& directory);
    bool openArchiveExternally(
        const BrowserTab& tab,
        const FileEntry& entry,
        bool nativeAvailable,
        bool afterNativeFailure = false
    );

    void launchFileUri(
        TabId tabId,
        GFile* target,
        std::string success = {},
        std::function<void()> onSuccess = {}
    );
    void openProtectedFileWithDefault(TabId tabId, const std::filesystem::path& path);

    [[nodiscard]] static bool
    launchApplicationForFile(GAppInfo* app, const std::filesystem::path& path, GError** error);
    [[nodiscard]] static std::string applicationDisplayName(GAppInfo* app);
    [[nodiscard]] static std::vector<std::string> applicationIconNames(GAppInfo* app);

  private:
    void recordLocalOpen(const BrowserTab& tab, const std::filesystem::path& path);
    void showApplicationChooser(std::string mime, const std::filesystem::path& target);
    bool launchProtectedApplication(
        const BrowserTab& tab,
        GAppInfo* app,
        const std::filesystem::path& path
    );
    [[nodiscard]] std::vector<std::string> externalToolTargets(external_tools::Tool tool) const;
    [[nodiscard]] std::pair<external_tools::Choice, external_tools::Choice>
    primaryToolChoices(external_tools::Tool tool, const std::string& mime = {}) const;

    WaylandConnection& m_wayland;
    RenderContext& m_renderContext;
    TabManager& m_tabs;
    ProtectedFileManager& m_protectedFiles;
    FileManagerSettings& m_settings;
    Callbacks m_callbacks;

    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
    std::unique_ptr<SearchPickerPopup> m_applicationPicker;
    std::vector<std::shared_ptr<GAppInfo>> m_openWithApplications;
    struct ToolAction {
      external_tools::Tool tool;
      external_tools::Choice choice;
      bool primary = false;
    };
    std::vector<ToolAction> m_externalTools;
    std::vector<std::shared_ptr<GAppInfo>> m_applicationChooserApps;
    std::string m_applicationChooserMime;
    std::shared_ptr<GCancellable> m_applicationMimeRequest;
  };

} // namespace filemanager
