#pragma once

#include "core/files/file_watcher.h"
#include "filemanager/config/file_manager_settings.h"
#include "filemanager/config/files_runtime_state.h"
#include "filemanager/config/inherited_preferences.h"
#include "filemanager/config/recent_activity_store.h"
#include "filemanager/dialogs/modal_dialog_host.h"
#include "filemanager/navigation/address_bar_menu_controller.h"
#include "filemanager/picker/chooser_policy.h"
#include "filemanager/picker/file_filter.h"
#include "filemanager/picker/portal.h"
#include "filemanager/places/places_model.h"
#include "filemanager/preview/file_preview.h"
#include "filemanager/preview/thumbnail_provider.h"
#include "filemanager/views/file_list_header.h"
#include "filemanager/views/folder_columns.h"
#include "filemanager/window/files_appearance_controller.h"
#include "filemanager/window/files_window_chrome.h"
#include "filemanager/workspace/browser_tab.h"
#include "net/http_client.h"
#include "net/http_client_poll_source.h"
#include "render/gl_shared_context.h"
#include "render/render_context.h"
#include "render/scene/input_dispatcher.h"
#include "theme/application_theme.h"
#include "theme/theme_service.h"
#include "ui/controls/context_menu_popup.h"
#include "ui/controls/select_dropdown_popup.h"
#include "ui/controls/virtual_grid_view.h"
#include "ui/views/view_selection.h"
#include "wayland/text_input_service.h"
#include "wayland/toplevel_surface.h"
#include "wayland/wayland_connection.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

struct wl_callback;
struct zxdg_imported_v2;

class Button;
class Flex;
class Input;
class InputArea;
class Label;
class Renderer;
class Separator;

namespace filemanager {
  class AddressBar;
}

namespace filemanager::picker {
  struct PickerEnvironment {
    HttpClient http;
    HttpClientPollSource httpPoll{http};
    nythera::theme::ApplicationTheme applicationTheme;
    InheritedPreferences inheritedPreferences{applicationTheme.appearance()};
    FileManagerSettings settings{inheritedPreferences};
    FilesRuntimeState state;
    PlacesModel places;
    RecentActivityStore recent;
    WaylandConnection wayland;
    TextInputService textInput;
    GlSharedContext gl;
    RenderContext render;
    FileWatcher watcher;
    FilesAppearanceController appearance{inheritedPreferences, settings, applicationTheme, render};
    ThumbnailService thumbnails{
        ThumbnailService::CacheBackend::FreedesktopPng,
        preview::provideThumbnail,
        "Nythera Files"
    };
    unsigned workers = 0;

    PickerEnvironment();
    ~PickerEnvironment();
  };

  class PickerWindow final : public VirtualGridAdapter {
  public:
    PickerWindow(
        PickerEnvironment& environment,
        FileChooserRequest request,
        std::shared_ptr<FileChooserCall> call
    );
    ~PickerWindow() override;

    wl_surface* surface() const { return m_surface.wlSurface(); }
    bool ownsKeyboard(wl_surface* focused) const {
      return focused == surface()
          || m_previewDialog.ownsSurface(focused)
          || m_addressBarPopup.ownsSurface(focused)
          || (m_dropdown.isSelectDropdownOpen() && focused == m_dropdown.wlSurface());
    }
    bool closed() const { return m_closed && m_sync == nullptr; }
    bool pointer(const PointerEvent& event);
    void keyboard(const KeyboardEvent& event);
    void newInput(std::uint32_t serial) {
      m_addressBarMenu.cancelListing();
      m_addressBarInputSerial = serial;
    }
    void reloadAddressBarSettings();
    void refreshPlaces() {
      m_placesDirty = true;
      m_surface.requestLayout();
    }
    void redraw() {
      m_surface.requestUpdate();
      if (m_previewDialog.isOpen())
        m_previewDialog.requestLayout();
    }
    void stop();

  private:
    DirectorySession::Callbacks directoryCallbacks();
    AddressBarMenuController::Callbacks addressBarMenuCallbacks();
    void build();
    std::unique_ptr<Flex> buildAppBar();
    void addWindowResizeAreas(Flex& root);
    void layoutWindowDragAreas(Renderer& renderer, float width, float height);
    void frame(bool layout);
    void updatePlaces();
    void updatePlacesSelection();
    void updateCrumbs();
    void updateNavigationControls();
    void setLocationEditMode(bool editing);
    void toggleSearchBar(std::optional<bool> show = std::nullopt);
    void toggleNewFolderBar(std::optional<bool> show = std::nullopt);
    void togglePreview();
    void syncViewSelector();
    void applyViewScale();
    void refreshEntries();
    const FileEntry* previewEntry() const;
    void openQuickLook();
    void navigate(const std::filesystem::path& path, bool history = true);
    void revisit(bool forward);
    void search(const std::string& query);
    void select(std::optional<std::size_t> index);
    void syncTabSelectionFromView();
    void activate(std::size_t index);
    void selectionChanged();
    void setView(BrowseViewMode mode);
    void setFilter(std::size_t index);
    void setShowAllFiles(bool show);
    void accept();
    void showError(const std::string& message);
    void finish(std::vector<std::filesystem::path> paths, const std::filesystem::path& directory);
    void createFolder(const std::string& name);
    void endModal(std::function<void(bool)> ready);
    bool isOpen() const { return m_request.mode == FileChooserMode::Open; }
    bool folderOnly() const {
      return m_request.directory || m_request.mode == FileChooserMode::SaveFiles;
    }
    bool multiple() const { return isOpen() && m_request.multiple; }
    bool gridMode() const { return m_listHeader.gridMode(); }
    bool filterEntry(const FileEntry& item) const;
    const FileEntry& entry(std::size_t index) const {
      return m_tab.session.entries().at(m_visible.at(index));
    }
    std::size_t itemCount() const override { return m_visible.size(); }
    std::optional<bool> selectedState(std::size_t index) const override {
      return m_tab.isPathSelected(entry(index).absPath.string());
    }
    std::unique_ptr<Node> createTile() override;
    void bindTile(Node& tile, std::size_t index, bool selected, bool hovered) override;
    void onActivate(std::size_t index) override;
    std::string itemTooltip(std::size_t index) const override {
      return sanitizeFilenameForDisplay(entry(index).name);
    }
    std::vector<std::filesystem::path> selected() const;
    std::filesystem::path destination() const;

    PickerEnvironment& m_env;
    FileChooserRequest m_request;
    std::shared_ptr<FileChooserCall> m_call;
    PickerPreferences m_preferences;
    BrowserTab m_tab;
    AnimationManager m_animations;
    ToplevelSurface m_surface;
    InputDispatcher m_input;
    SelectDropdownPopup m_dropdown;
    ContextMenuPopup m_addressBarPopup;
    AddressBarMenuController m_addressBarMenu;
    FileListHeaderController m_listHeader;
    ui::ViewSelectionController m_selection;
    FilePreview m_preview;
    ModalDialogHost m_previewDialog;
    FilePreview m_quickLook;
    Flex* m_quickLookContent = nullptr;
    std::unique_ptr<Flex> m_root;
    std::unique_ptr<FolderColumns> m_columns;
    Flex* m_appBar = nullptr;
    InputArea* m_windowMoveArea = nullptr;
    std::array<InputArea*, chrome::kWindowResizeHandles.size()> m_windowResizeAreas{};
    Flex* m_places = nullptr;
    std::vector<std::pair<Button*, std::filesystem::path>> m_placeButtons;
    AddressBar* m_addressBar = nullptr;
    Flex* m_searchBar = nullptr;
    Flex* m_newFolderBar = nullptr;
    Flex* m_previewDivider = nullptr;
    Flex* m_previewNode = nullptr;
    VirtualGridView* m_grid = nullptr;
    Input* m_search = nullptr;
    Input* m_name = nullptr;
    Input* m_newFolder = nullptr;
    Button* m_backButton = nullptr;
    Button* m_forwardButton = nullptr;
    Button* m_upButton = nullptr;
    std::array<Button*, 3> m_viewButtons{};
    Button* m_searchButton = nullptr;
    Button* m_newFolderButton = nullptr;
    Button* m_previewButton = nullptr;
    Button* m_accept = nullptr;
    Label* m_status = nullptr;
    Renderer* m_renderer = nullptr;
    std::vector<std::size_t> m_visible;
    std::vector<FileFilter> m_filters;
    std::size_t m_activeFilter = 0;
    std::vector<std::pair<std::string, std::string>> m_choices;
    std::optional<SaveTargets> m_confirm;
    std::optional<std::filesystem::path> m_lastClickPath;
    std::uint32_t m_clickTime = 0;
    std::uint32_t m_lastClickTime = 0;
    std::uint32_t m_modifiers = 0;
    std::uint32_t m_pointerSerial = 0;
    std::uint32_t m_addressBarInputSerial = 0;
    zxdg_imported_v2* m_parent = nullptr;
    ToplevelSurface::ModalManager m_modalManager;
    ToplevelSurface::ModalHint m_modal;
    wl_callback* m_sync = nullptr;
    std::function<void(bool)> m_modalReply;
    std::shared_ptr<int> m_alive = std::make_shared<int>(0);
    bool m_closed = false;
    bool m_placesDirty = true;
    bool m_crumbsDirty = true;
    bool m_editingLocation = false;
    bool m_checkingStart = false;
    bool m_fallbackHome = false;
    std::optional<std::string> m_nativeName;
    bool m_busy = false;
    bool m_pointerSelection = false;
    bool m_syncingGridSelection = false;
    bool m_showAllFiles = false;
    std::string m_acceptLabel;
  };
} // namespace filemanager::picker
