#pragma once

#include "filemanager/dialogs/dialog_corner_artwork.h"
#include "filemanager/directory/folder_icon_store.h"
#include "filemanager/properties/properties_folder_scanner.h"
#include "filemanager/properties/properties_model.h"
#include "filemanager/properties/properties_session_controller.h"
#include "filemanager/properties/properties_tab_builder.h"
#include "filemanager/search/search_thumbnails.h"
#include "render/animation/animation_manager.h"
#include "render/render_context.h"
#include "render/scene/input_dispatcher.h"
#include "ui/controls/context_menu_popup.h"
#include "ui/window/detached_window_host.h"
#include "wayland/wayland_seat.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class Button;
class FileManagerTestAccess;
class FileOperationManager;
class Flex;
class InputArea;
class Label;
class Node;
class IconPicker;
struct IconCatalogueEntry;
class Renderer;
class ScrollView;
class SelectDropdownPopup;
class WaylandConnection;

namespace filemanager {
  class BrowserTab;
  class FileManagerSettings;
  class FilesRuntimeState;
  class ModalDialogHost;
  struct Place;
} // namespace filemanager

class PropertiesWindow {
public:
  struct IconDependencies {
    filemanager::ModalDialogHost& modalDialog;
    std::function<void(
        const std::filesystem::path&,
        std::function<void(std::optional<filemanager::folder_icons::IconAssociation>, std::string)>
    )>
        read;
    std::function<void(
        const std::filesystem::path&,
        std::optional<filemanager::folder_icons::IconAssociation>,
        std::function<void(bool, std::string)>
    )>
        write;
  };

  PropertiesWindow(
      WaylandConnection& wayland,
      RenderContext& renderer,
      filemanager::FileManagerSettings& settings,
      filemanager::FilesRuntimeState& runtimeState,
      FileOperationManager& operations,
      ThumbnailService& thumbnails,
      std::function<void(std::string)> copyText,
      std::optional<IconDependencies> iconDependencies = std::nullopt
  );
  ~PropertiesWindow();
  using AdministratorTab = std::function<filemanager::BrowserTab*()>;
  bool open(
      const std::filesystem::path& path,
      ToplevelSurface* parent,
      AdministratorTab administratorTab = {}
  );
  bool openSelection(
      const std::vector<std::filesystem::path>& paths,
      ToplevelSurface* parent,
      AdministratorTab administratorTab = {}
  );
  [[nodiscard]] bool usesAdministratorTab(const filemanager::BrowserTab& tab) const;
  bool openVolume(const filemanager::Place& place, ToplevelSurface* parent);
  void close(bool finishOperation = false);
  void prepareFrame(bool update, bool layout);
  void handleKeyboard(const KeyboardEvent& event);
  void handlePointer(const PointerEvent& event);
  [[nodiscard]] bool isOpen() const noexcept { return m_surface != nullptr; }
  void refreshDisplayFormatting();
  void refreshExtendedMetadata();
  void requestThumbnailUpdate();
  [[nodiscard]] wl_surface* wlSurface() const noexcept;
  [[nodiscard]] bool ownsSurface(wl_surface* surface) const noexcept;

private:
  friend class FileManagerTestAccess;

  // Properties can defer a compositor close request while confirming staged edits.
  // Keep this policy local rather than changing other native window hosts.
  class PropertiesSurface final : public ui::DetachedWindowHost {
  public:
    using DetachedWindowHost::DetachedWindowHost;
    void keepOpen() { setRunning(true); }
  };
  using PropertySectionId = filemanager::PropertySectionId;
  using PropertyRowId = filemanager::PropertyRowId;
  using PropertyRow = filemanager::PropertyRow;
  using Section = filemanager::PropertySection;
  using SelectionPermissionItem = filemanager::SelectionPermissionItem;
  static constexpr int kMetadataTab = filemanager::PropertiesSessionController::kMetadataTab;

  void handleKeyForRoot(const KeyboardEvent& event);
  bool openTarget(
      const std::filesystem::path& path,
      ToplevelSurface* parent,
      const filemanager::Place* volume,
      AdministratorTab administratorTab = {}
  );
  void createTabScroll();
  void positionTabTransition();
  void rebuildTab();
  void updateHeaderThumbnail(Renderer& renderer);
  void cancelNameEdit();
  void chooseApplication(Button* anchor);
  void chooseFolderIcon();
  void showFolderIconPicker(
      const std::filesystem::path& path,
      std::uint64_t generation,
      const std::optional<filemanager::folder_icons::IconAssociation>& association,
      const std::string& error,
      std::vector<IconCatalogueEntry> icons
  );
  void browseFolderIconImage();
  void applyStagedFolderIcon(std::function<void(bool)> completion);
  void clearFolderIconStage();
  [[nodiscard]] bool folderIconPending() const noexcept { return m_folderIconStaged; }
  void deferClose(bool discard = false);
  void updatePermissionControls();
  void updateFooter();
  filemanager::PropertiesTabCallbacks tabCallbacks();

  WaylandConnection& m_wayland;
  RenderContext& m_renderer;
  filemanager::FileManagerSettings& m_settings;
  filemanager::FilesRuntimeState& m_runtimeState;
  std::function<void(std::string)> m_copyText;
  ThumbnailService& m_thumbnails;
  filemanager::SearchThumbnails m_propertyThumbnail;
  std::optional<IconDependencies> m_iconDependencies;
  std::optional<filemanager::folder_icons::IconAssociation> m_pendingFolderIcon;
  std::optional<filemanager::folder_icons::IconAssociation> m_originalFolderIcon;
  bool m_originalFolderIconLoaded = false;
  bool m_folderIconStaged = false;
  bool m_folderIconLoading = false;
  bool m_folderIconPickerOpen = false;
  bool m_folderIconPickerBrowsePending = false;
  IconPicker* m_activeIconPicker = nullptr;
  std::string m_folderIconError;

  filemanager::PropertiesModel m_model;
  filemanager::PropertiesFolderScanner m_scanner;
  filemanager::PropertiesSessionController m_session;
  filemanager::PropertiesTabWidgets m_tabWidgets;

  bool m_editingName = false;
  bool m_focusNameEditor = false;
  bool m_cancelNameOnRelease = false;
  bool m_tooltipOwned = false;
  bool m_discardRequested = false;
  bool m_footerApplies = false;
  bool m_contentDirty = true;
  int m_tab = 0;
  int m_renderedTab = -1;

  std::array<InputArea*, 8> m_resizeEdges{};
  std::unique_ptr<SelectDropdownPopup> m_dropdown;
  std::unique_ptr<ContextMenuPopup> m_copyMenu;
  std::uint64_t m_copyTargetRevision = 0;
  AnimationManager m_animations;
  std::unique_ptr<PropertiesSurface> m_surface;
  std::unique_ptr<Flex> m_root;
  Flex* m_tabViewport = nullptr;
  ScrollView* m_scroll = nullptr;
  ScrollView* m_outgoingScroll = nullptr;
  Box* m_tabUnderline = nullptr;
  AnimationManager::Id m_tabAnimation = 0;
  float m_tabProgress = 1.0F;
  float m_slideDirection = 0.0F;
  float m_underlineStartX = 0.0F;
  float m_underlineStartWidth = 0.0F;
  Flex* m_body = nullptr;
  Button* m_cancelButton = nullptr;
  Button* m_primaryFooterButton = nullptr;
  filemanager::DialogCornerArtwork m_cornerArtwork;
  Node* m_footerSeparator = nullptr;
  Label* m_footerStatus = nullptr;
  std::array<Button*, 4> m_tabButtons{};
  InputDispatcher m_input;
  std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
};
