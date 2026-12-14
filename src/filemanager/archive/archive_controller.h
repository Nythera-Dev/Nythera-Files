#pragma once

#include "filemanager/archive/file_archive_actions.h"
#include "filemanager/operations/file_operation_manager.h"
#include "filemanager/workspace/tab_manager.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class FileManagerTestAccess;
class NativeDataTransfer;
class ToplevelSurface;
class WaylandConnection;

namespace filemanager {

  class CompressionDialogController;
  class FileLaunchController;
  class FileManagerSettings;
  class FileMenuController;
  class ModalDialogHost;
  class PlacesSidebarController;

  /// Coordinates browser-facing archive actions and temporary extracted content.
  class ArchiveController {
  public:
    struct Callbacks {
      std::weak_ptr<bool> alive;
      std::function<bool()> isWindowOpen;
      std::function<std::vector<std::string>()> selectedPaths;
      std::function<void(std::string)> onStatus;
    };

    ArchiveController(
        FileOperationManager& operations,
        TabManager& tabs,
        NativeDataTransfer& transfer,
        WaylandConnection& wayland,
        FileManagerSettings& settings,
        PlacesSidebarController& places,
        FileMenuController& menus,
        FileLaunchController& launcher,
        ModalDialogHost& modalDialog,
        CompressionDialogController& compressionDialog,
        Callbacks callbacks
    );

    void openArchiveMember(const std::filesystem::path& member, bool withApplication);
    void copyArchiveMembers();
    void extractArchiveMembersTo();
    void showArchiveMemberProperties(const std::filesystem::path& member);
    void materialiseArchiveSelection(
        std::vector<std::string> members,
        std::function<void(const FileOperationManager::Operation&)> ready
    );
    bool activateArchiveAction(int id);
    void shutdown() noexcept;

  private:
    friend class ::FileManagerTestAccess;

    FileOperationManager& m_operations;
    TabManager& m_tabs;
    NativeDataTransfer& m_transfer;
    WaylandConnection& m_wayland;
    FileManagerSettings& m_settings;
    PlacesSidebarController& m_places;
    FileMenuController& m_menus;
    FileLaunchController& m_launcher;
    ModalDialogHost& m_modalDialog;
    CompressionDialogController& m_compressionDialog;
    Callbacks m_callbacks;
    std::vector<std::shared_ptr<const std::filesystem::path>> m_temporary;
    std::uint64_t m_copyGeneration = 0;
    bool m_shutdown = false;
  };

} // namespace filemanager
