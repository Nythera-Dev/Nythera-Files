#pragma once

#include "filemanager/directory/folder_icon_store.h"
#include "filemanager/properties/properties_model.h"
#include "filemanager/views/column_metadata.h"

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

class Button;
class Checkbox;
class FileIcon;
class Flex;
class Image;
class Input;
class InputArea;
class Label;
class Select;
class Spinner;

namespace filemanager {
  class FileManagerSettings;
  struct FolderSizeResult;

  struct PropertiesTabWidgets {
    Input* nameInput = nullptr;
    Label* filenameLabel = nullptr;
    FileIcon* icon = nullptr;
    Image* headerThumbnail = nullptr;
    Spinner* sizeSpinner = nullptr;
    Button* sizeRefreshButton = nullptr;
    Button* sizeStopButton = nullptr;
    Checkbox* recursiveCheck = nullptr;
    std::array<Select*, 2> ownershipSelects{};
    std::array<std::array<Checkbox*, 3>, 3> permissionChecks{};
    std::unordered_map<InputArea*, Input*> readOnlyInputs;

    void reset() {
      readOnlyInputs.clear();
      sizeSpinner = nullptr;
      sizeRefreshButton = nullptr;
      sizeStopButton = nullptr;
      ownershipSelects = {};
      permissionChecks = {};
      nameInput = nullptr;
      filenameLabel = nullptr;
      icon = nullptr;
      headerThumbnail = nullptr;
      recursiveCheck = nullptr;
    }
  };

  struct PropertiesTabCallbacks {
    std::function<void(std::string)> copyText;
    std::function<void()> markDirtyAndRequestLayout;
    std::function<void()> updateFooter;
    std::function<void()> updatePermissionControls;
    std::function<void()> confirmRename;
    std::function<void()> cancelNameEdit;
    std::function<void()> clearDiscardRequested;
    std::function<void()> onStartRename;
    std::function<void(Button*)> onChooseApplication;
    std::function<void()> onRefreshSize;
    std::function<void()> onStopSize;
    std::function<void()> onRequestExtendedMetadata;
    std::function<void()> onChooseFolderIcon;
  };

  struct PropertiesTabState {
    bool editingName = false;
    bool applying = false;
    bool refreshing = false;
    bool choicesLoading = false;
    bool folderScanning = false;
    const FolderSizeResult& folderResult;
    const std::optional<MetadataValues>& extendedMetadata;
    const FileManagerSettings& settings;
    bool folderIconEditable = false;
    bool folderIconBusy = false;
    bool folderIconStaged = false;
    std::optional<filemanager::folder_icons::IconAssociation> folderIconPreview;
    std::string folderIconError;
  };

  class PropertiesTabBuilder {
  public:
    static std::unique_ptr<Label> makePropertyLabel(const std::string& text, bool subdued = false);

    static void buildGeneralTab(
        Flex& body,
        PropertiesModel& model,
        const PropertiesTabState& state,
        PropertiesTabWidgets& widgets,
        const PropertiesTabCallbacks& callbacks
    );
    static void buildPermissionsTab(
        Flex& body,
        PropertiesModel& model,
        const PropertiesTabState& state,
        PropertiesTabWidgets& widgets,
        const PropertiesTabCallbacks& callbacks
    );
    static void buildDetailsTab(
        Flex& body,
        PropertiesModel& model,
        PropertiesTabWidgets& widgets,
        const PropertiesTabCallbacks& callbacks
    );
    static void buildMetadataTab(
        Flex& body,
        PropertiesModel& model,
        const PropertiesTabState& state,
        PropertiesTabWidgets& widgets,
        const PropertiesTabCallbacks& callbacks
    );
    static void buildPropertySections(
        Flex& body,
        const std::vector<PropertySection>& sections,
        PropertiesModel& model,
        PropertiesTabWidgets& widgets,
        const PropertiesTabCallbacks& callbacks
    );

  private:
    static std::unique_ptr<Input> makeNameEditor(
        PropertiesModel& model,
        const PropertiesTabState& state,
        PropertiesTabWidgets& widgets,
        const PropertiesTabCallbacks& callbacks
    );
  };
} // namespace filemanager
