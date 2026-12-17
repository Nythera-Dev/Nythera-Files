#include "filemanager/properties/properties_tab_builder.h"

#include "core/files/display_text.h"
#include "filemanager/config/file_manager_settings.h"
#include "filemanager/directory/folder_size.h"
#include "filemanager/interaction/file_interaction.h"
#include "filemanager/properties/property_scan_presentation.h"
#include "render/scene/input_area.h"
#include "ui/controls/button.h"
#include "ui/controls/checkbox.h"
#include "ui/controls/flex.h"
#include "ui/controls/image.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"
#include "ui/controls/progress_bar.h"
#include "ui/controls/select.h"
#include "ui/controls/separator.h"
#include "ui/controls/spinner.h"
#include "ui/dialogs/file_icon.h"
#include "ui/style.h"
#include "ui/typography.h"

#include <algorithm>
#include <ranges>
#include <utility>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace filemanager {
  namespace {
    constexpr float kPropertiesPencilSize = 24.0F;

    std::unique_ptr<Button> propertyPencil(const char* tooltip, const char* focusKey) {
      auto button = std::make_unique<Button>();
      button->setGlyph("pencil");
      button->setGlyphSize(14.0F);
      button->setVariant(ButtonVariant::Ghost);
      button->useForegroundHover();
      button->setControlHeight(kPropertiesPencilSize);
      button->setPadding(4.0F);
      button->setTooltip(tooltip);
      button->inputArea()->setTabFocusKey(focusKey);
      return button;
    }

    class PropertiesArtwork final : public Node {
    public:
      PropertiesArtwork(
          std::unique_ptr<FileIcon> icon,
          std::unique_ptr<Image> thumbnail,
          std::unique_ptr<Button> edit
      )
          : m_icon(addChild(std::move(icon))),
            m_thumbnail(addChild(std::move(thumbnail))),
            m_edit(edit ? addChild(std::move(edit)) : nullptr) {}

    private:
      LayoutSize doMeasure(Renderer&, const LayoutConstraints& constraints) override {
        const float extent = m_edit ? kEditOffset + kPropertiesPencilSize : kArtworkSize;
        return constraints.constrain({extent, extent});
      }

      void doLayout(Renderer& renderer) override {
        const LayoutRect artwork{0, 0, kArtworkSize, kArtworkSize};
        if (m_icon->visible())
          m_icon->arrange(renderer, artwork);
        if (m_thumbnail->visible())
          m_thumbnail->arrange(renderer, artwork);
        if (m_edit)
          m_edit->arrange(
              renderer,
              {kEditOffset, kEditOffset, kPropertiesPencilSize, kPropertiesPencilSize}
          );
      }

      static constexpr float kArtworkSize = 52.0F;
      static constexpr float kEditOffset = 36.0F;
      Node* m_icon;
      Node* m_thumbnail;
      Node* m_edit;
    };

    std::unique_ptr<Flex> makePropertySection(const std::string& text) {
      auto result = std::make_unique<Flex>();
      result->setDirection(FlexDirection::Vertical);
      result->setAlign(FlexAlign::Stretch);
      result->setGap(7.0F);
      result->setPadding(3.0F, 2.0F);
      auto title = PropertiesTabBuilder::makePropertyLabel(text);
      applyTypography(*title, TypographyRole::SectionHeading);
      title->setColor(colorSpecFromRole(ColorRole::Primary));
      result->addChild(std::move(title));
      result->addChild(std::make_unique<Separator>());
      return result;
    }

    void appendErrorNote(
        Flex& parent,
        const std::string& message,
        std::function<void()> dismiss,
        const PropertiesTabCallbacks& callbacks
    ) {
      if (message.empty())
        return;
      auto row = std::make_unique<Flex>();
      row->setDirection(FlexDirection::Horizontal);
      row->setAlign(FlexAlign::Start);
      row->setGap(6.0F);
      auto text = PropertiesTabBuilder::makePropertyLabel(message);
      text->setColor(colorSpecFromRole(ColorRole::Error));
      text->setFlexGrow(1.0F);
      text->setMaxLines(0);
      row->addChild(std::move(text));
      auto button = std::make_unique<Button>();
      button->setText("Dismiss");
      button->setVariant(ButtonVariant::Ghost);
      button->useForegroundHover();
      button->setControlHeight(Style::controlHeightSm);
      button->setOnClick([dismiss = std::move(dismiss),
                          onDirty = callbacks.markDirtyAndRequestLayout] {
        dismiss();
        if (onDirty)
          onDirty();
      });
      row->addChild(std::move(button));
      parent.addChild(std::move(row));
    }

    std::unique_ptr<Input> makeReadOnlyValue(
        const std::string& value,
        bool expanded,
        bool prominent,
        PropertiesTabWidgets& widgets,
        const PropertiesTabCallbacks& callbacks
    ) {
      auto field = std::make_unique<Input>();
      field->setValue(value.empty() ? "Unavailable" : value);
      const float fontSize = prominent ? Style::fontSizeBody : Style::fontSizeBody * 0.92F;
      field->setFontSize(fontSize);
      if (prominent)
        field->setFontWeight(FontWeight::SemiBold);
      field->setReadOnly(true);
      field->setFrameVisible(false);
      field->setHorizontalPadding(0.0F);
      field->setMinLayoutWidth(0.0F);
      field->setFlexGrow(1.0F);
      field->setMultiline(expanded);
      field->setControlHeight(Style::fontSizeBody * (expanded ? 6.0F : prominent ? 1.4F : 1.25F));
      field->setOnCopyText(callbacks.copyText);
      widgets.readOnlyInputs.emplace(field->inputArea(), field.get());
      return field;
    }

    void addPathCopyButton(
        Flex& row,
        InputArea* valueArea,
        const std::string& name,
        const std::string& value,
        const PropertiesTabCallbacks& callbacks
    ) {
      if (!callbacks.copyText || value.size() <= 48)
        return;
      auto copy = std::make_unique<Button>();
      copy->setGlyph("copy");
      copy->setGlyphSize(12.0F);
      copy->setVariant(ButtonVariant::Ghost);
      copy->useForegroundHover();
      copy->setControlHeight(24.0F);
      copy->setPadding(3.0F);
      copy->setTooltip("Copy " + name);
      copy->setOpacity(0.0F);
      copy->setTabStop(false);
      auto* copyAction = copy.get();
      valueArea->setOnEnter([copyAction](const InputArea::PointerData&) {
        copyAction->setOpacity(1.0F);
      });
      valueArea->setOnLeave([copyAction] { copyAction->setOpacity(0.0F); });
      copy->setOnEnter([copyAction] { copyAction->setOpacity(1.0F); });
      copy->setOnLeave([copyAction] { copyAction->setOpacity(0.0F); });
      copy->setOnClick([copyText = callbacks.copyText, value] { copyText(value); });
      row.addChild(std::move(copy));
    }
  } // namespace

  std::unique_ptr<Input> PropertiesTabBuilder::makeNameEditor(
      PropertiesModel& model,
      const PropertiesTabState& state,
      PropertiesTabWidgets& widgets,
      const PropertiesTabCallbacks& callbacks
  ) {
    auto editor = std::make_unique<Input>();
    editor->setValue(model.m_nameDraft);
    editor->setInvalid(!validFileName(model.m_nameDraft));
    editor->inputArea()->setTabFocusKey("properties-filename");
    const auto nameStyle = typographyStyle(TypographyRole::SectionHeading);
    editor->setFontSize(nameStyle.fontSize);
    editor->setFontWeight(nameStyle.fontWeight);
    editor->setControlHeight(Style::controlHeightSm);
    editor->setMinLayoutWidth(0.0F);
    editor->setEnabled(
        !state.applying
        && !state.refreshing
        && model.m_itemAvailable
        && model.m_path != model.m_path.root_path()
    );
    editor->setOnChange([&model, &widgets, callbacks](const std::string& draft) {
      model.m_nameDraft = draft;
      if (widgets.nameInput)
        widgets.nameInput->setInvalid(!validFileName(draft));
      if (callbacks.clearDiscardRequested)
        callbacks.clearDiscardRequested();
      if (callbacks.updateFooter)
        callbacks.updateFooter();
    });
    editor->setOnCopyText(callbacks.copyText);
    editor->setOnSubmit([callbacks](const std::string&) {
      if (callbacks.confirmRename)
        callbacks.confirmRename();
    });
    editor->setOnKeyEvent([applying = state.applying,
                           callbacks](std::uint32_t symbol, std::uint32_t) {
      if (symbol != XKB_KEY_Escape || applying)
        return false;
      if (callbacks.cancelNameEdit)
        callbacks.cancelNameEdit();
      return true;
    });
    widgets.nameInput = editor.get();
    widgets.readOnlyInputs.emplace(
        editor->inputArea(),
        editor.get()
    ); // Copy also preserves the editable filename.
    return editor;
  }

  std::unique_ptr<Label>
  PropertiesTabBuilder::makePropertyLabel(const std::string& text, bool subdued) {
    auto result = std::make_unique<Label>();
    result->setText(text);
    applyTypography(*result, subdued ? TypographyRole::SupportingText : TypographyRole::Body);
    if (subdued)
      result->setColor(colorSpecFromRole(ColorRole::OnSurfaceVariant));
    return result;
  }

  void PropertiesTabBuilder::buildGeneralTab(
      Flex& body,
      PropertiesModel& model,
      const PropertiesTabState& state,
      PropertiesTabWidgets& widgets,
      const PropertiesTabCallbacks& callbacks
  ) {
    const auto lastSection =
        std::ranges::find_if(std::views::reverse(model.m_general), [](const auto& s) {
          return !s.rows.empty();
        });
    if (lastSection == model.m_general.rend()) {
      body.addChild(makePropertyLabel("No metadata available for this item.", true));
      return;
    }
    for (const auto& sectionData : model.m_general) {
      if (sectionData.rows.empty())
        continue;
      const bool generalIdentity = sectionData.id == PropertySectionId::Identity;
      const bool generalSelection =
          model.m_multipleSelection && sectionData.id == PropertySectionId::Selection;
      if (generalIdentity || generalSelection) {
        auto identity = std::make_unique<Flex>();
        identity->setDirection(FlexDirection::Horizontal);
        identity->setAlign(FlexAlign::Center);
        identity->setGap(14.0F);
        identity->setPadding(2.0F, 2.0F);
        auto icon = std::make_unique<FileIcon>();
        if (generalSelection) {
          icon->setFallbackGlyph("copy");
        } else {
          if (state.folderIconStaged)
            icon->setDirectoryIconLookupEnabled(false);
          if (!model.m_volumeOnly) {
            icon->setFile(model.m_path, model.m_directory || model.m_symlinkToDirectory);
            if (model.m_symlink)
              icon->setSymlinkState(true);
          }
          auto names = model.m_iconNames;
          if (state.folderIconStaged && state.folderIconPreview)
            names.insert(names.begin(), state.folderIconPreview->icon);
          icon->setThemedIconNames(std::move(names));
        }
        icon->setGlyphSize(52.0F);
        widgets.icon = icon.get();
        auto thumbnail = std::make_unique<Image>();
        thumbnail->setFit(ImageFit::Contain);
        thumbnail->setVisible(false);
        widgets.headerThumbnail = thumbnail.get();
        std::unique_ptr<Button> editIcon;
        if (generalIdentity && state.folderIconEditable) {
          editIcon = propertyPencil("Change folder icon", "properties-folder-icon");
          editIcon->setEnabled(!state.folderIconBusy);
          editIcon->setZIndex(2);
          editIcon->setOnClick(callbacks.onChooseFolderIcon);
        }
        identity->addChild(
            std::make_unique<PropertiesArtwork>(
                std::move(icon),
                std::move(thumbnail),
                std::move(editIcon)
            )
        );
        const auto name =
            std::ranges::find(sectionData.rows, PropertyRowId::Name, &PropertyRow::id);
        const bool editable = generalIdentity
            && name != sectionData.rows.end()
            && !model.m_volumeOnly
            && propertyNamePresentation(model.m_path == model.m_path.root_path(), name->value)
                   .editable;
        if (editable && state.editingName) {
          auto editor = makeNameEditor(model, state, widgets, callbacks);
          editor->setFlexGrow(1.0F);
          identity->addChild(std::move(editor));
        } else if (generalSelection || name != sectionData.rows.end()) {
          auto nameRow = std::make_unique<Flex>();
          nameRow->setDirection(FlexDirection::Horizontal);
          nameRow->setAlign(FlexAlign::Center);
          nameRow->setGap(6.0F);
          nameRow->setFlexGrow(1.0F);
          const auto displayText =
              generalSelection ? model.m_displayName : sanitizeFilenameForDisplay(name->value);
          auto displayName = makePropertyLabel(displayText);
          applyTypography(*displayName, TypographyRole::SectionHeading);
          displayName->setMaxLines(1);
          displayName->setTooltip(displayText);
          widgets.filenameLabel = displayName.get();
          nameRow->addChild(std::move(displayName));
          if (editable && model.m_itemAvailable && !state.applying && !state.refreshing) {
            auto pencil = propertyPencil("Rename", "properties-filename");
            pencil->setOnClick([callbacks] {
              if (callbacks.onStartRename)
                callbacks.onStartRename();
            });
            nameRow->addChild(std::move(pencil));
          }
          identity->addChild(std::move(nameRow));
        }
        body.addChild(std::move(identity));
        if (editable)
          appendErrorNote(
              body,
              model.m_renameError,
              [&model] { model.m_renameError.clear(); },
              callbacks
          );
      }
      const bool sizeSection = sectionData.id == PropertySectionId::SizeAndStorage;
      const auto sectionTitle = sizeSection && !model.m_mountTarget && !model.m_multipleSelection
          ? "Size"
          : sectionData.title;
      auto group = makePropertySection(sectionTitle);
      if (&sectionData == &*lastSection)
        group->setPadding(3.0F, 2.0F, 0.0F, 2.0F);
      if (sizeSection && (model.m_directory || model.m_multipleSelection)) {
        auto heading = std::make_unique<Flex>();
        heading->setDirection(FlexDirection::Horizontal);
        heading->setAlign(FlexAlign::Center);
        heading->setGap(4.0F);
        auto title = makePropertyLabel(sectionTitle);
        applyTypography(*title, TypographyRole::SectionHeading);
        title->setColor(colorSpecFromRole(ColorRole::Primary));
        // The section stretches this row to its full width; let the title absorb
        // the remaining space so the scan controls stay at the far right.
        title->setFlexGrow(1.0F);
        heading->addChild(std::move(title));
        auto refresh = std::make_unique<Button>();
        refresh->setGlyph("refresh");
        refresh->setGlyphSize(14.0F);
        refresh->setVariant(ButtonVariant::Ghost);
        refresh->useForegroundHover();
        refresh->setControlHeight(26.0F);
        refresh->setPadding(5.0F);
        refresh->setTooltip(
            model.m_multipleSelection ? "Refresh selection size" : "Refresh folder size"
        );
        refresh->setEnabled(!state.folderScanning);
        refresh->setOnClick([callbacks] {
          if (callbacks.onRefreshSize)
            callbacks.onRefreshSize();
        });
        widgets.sizeRefreshButton = refresh.get();
        heading->addChild(std::move(refresh));
        auto stop = std::make_unique<Button>();
        stop->setGlyph("stop");
        stop->setGlyphSize(13.0F);
        stop->setVariant(ButtonVariant::Ghost);
        stop->useForegroundHover();
        stop->setControlHeight(26.0F);
        stop->setPadding(5.0F);
        stop->setTooltip(
            model.m_multipleSelection ? "Stop selection size calculation"
                                      : "Stop folder size calculation"
        );
        stop->setEnabled(state.folderScanning);
        stop->setOnClick([callbacks] {
          if (callbacks.onStopSize)
            callbacks.onStopSize();
        });
        widgets.sizeStopButton = stop.get();
        heading->addChild(std::move(stop));
        // Replace the standard title row while retaining the section divider.
        group->removeChild(group->children().front().get());
        group->insertChildAt(0, std::move(heading));
      }
      auto rows = std::make_unique<Flex>();
      rows->setDirection(FlexDirection::Vertical);
      rows->setAlign(FlexAlign::Stretch);
      rows->setGap(5.0F);
      for (const auto& [rowId, name, value] : sectionData.rows) {
        if (generalIdentity && rowId == PropertyRowId::Name)
          continue;
        if (rowId == PropertyRowId::ScanDetails) {
          const auto scan = propertyScanPresentation(state.folderResult);
          auto disclosure = std::make_unique<Flex>();
          disclosure->setDirection(FlexDirection::Horizontal);
          disclosure->setAlign(FlexAlign::Center);
          disclosure->setGap(8.0F);
          auto details = std::make_unique<Button>();
          details->setText(
              std::string(model.m_folderDetailsExpanded ? "▾ " : "▸ ") + "Scan details"
          );
          details->setVariant(ButtonVariant::Ghost);
          details->useForegroundHover();
          // Use the metadata label's typography, retaining the existing
          // chevron size within the same text run and button layout.
          const auto metadataLabel = makePropertyLabel("Scan details", true);
          const float chevronScale = details->label()->fontSize() / metadataLabel->fontSize();
          details->setFontSize(metadataLabel->fontSize());
          details->label()->setUseMarkup(true);
          details->setText(
              "<span size=\""
              + std::to_string(chevronScale * 100.0F)
              + "%\">"
              + (model.m_folderDetailsExpanded ? "▾ " : "▸ ")
              + "</span>Scan details"
          );
          auto typography = Button::defaultPalette(ButtonVariant::Ghost);
          for (auto* buttonState :
               {&typography.normal, &typography.hover, &typography.pressed, &typography.disabled})
            buttonState->label = colorSpecFromRole(ColorRole::OnSurfaceVariant);
          if (typography.selected)
            typography.selected->label = colorSpecFromRole(ColorRole::OnSurfaceVariant);
          details->setCustomPalette(typography);
          details->setControlHeight(Style::controlHeightSm);
          details->setContentAlign(ButtonContentAlign::Start);
          details->setOnClick([&model, callbacks] {
            model.m_folderDetailsExpanded = !model.m_folderDetailsExpanded;
            if (callbacks.markDirtyAndRequestLayout)
              callbacks.markDirtyAndRequestLayout();
          });
          disclosure->addChild(std::move(details));
          auto summary = makePropertyLabel(value, true);
          summary->setFlexGrow(1.0F);
          summary->setMinWidth(0.0F);
          summary->setMaxLines(0);
          disclosure->addChild(std::move(summary));
          rows->addChild(std::move(disclosure));
          if (model.m_folderDetailsExpanded) {
            auto diagnosticRows = std::make_unique<Flex>();
            diagnosticRows->setDirection(FlexDirection::Vertical);
            diagnosticRows->setAlign(FlexAlign::Stretch);
            diagnosticRows->setGap(5.0F);
            diagnosticRows->setPadding(0.0F, 0.0F, 0.0F, 18.0F);
            for (const auto& [diagnosticName, diagnosticValue] : scan.details) {
              auto diagnosticRow = std::make_unique<Flex>();
              diagnosticRow->setDirection(FlexDirection::Horizontal);
              diagnosticRow->setAlign(FlexAlign::Start);
              diagnosticRow->setGap(12.0F);
              auto key = makePropertyLabel(diagnosticName, true);
              key->setMinWidth(126.0F);
              key->setMaxWidth(126.0F);
              key->setMaxLines(0);
              diagnosticRow->addChild(std::move(key));
              auto diagnostic = makePropertyLabel(diagnosticValue, true);
              diagnostic->setFlexGrow(1.0F);
              diagnostic->setMinWidth(0.0F);
              diagnostic->setMaxLines(0);
              diagnosticRow->addChild(std::move(diagnostic));
              diagnosticRows->addChild(std::move(diagnosticRow));
            }
            rows->addChild(std::move(diagnosticRows));
          }
          continue;
        }

        auto row = std::make_unique<Flex>();
        row->setDirection(FlexDirection::Horizontal);
        row->setAlign(FlexAlign::Center);
        row->setGap(12.0F);
        auto key = makePropertyLabel(name, true);
        key->setMinWidth(110.0F);
        key->setMaxWidth(110.0F);
        row->addChild(std::move(key));

        const bool application = rowId == PropertyRowId::OpenWith;
        const bool prominentSize = sizeSection
            && (rowId == PropertyRowId::Size
                || rowId == PropertyRowId::FolderSize
                || rowId == PropertyRowId::LinkSize
                || rowId == PropertyRowId::TotalSize);
        auto val = makeReadOnlyValue(
            application && model.m_pendingApplication
                ? std::string(g_app_info_get_display_name(model.m_pendingApplication.get()))
                    + " (pending)"
                : value,
            false,
            prominentSize,
            widgets,
            callbacks
        );
        auto* valueArea = val->inputArea();
        row->addChild(std::move(val));
        if ((rowId == PropertyRowId::FolderSize || rowId == PropertyRowId::TotalSize)
            && state.folderScanning) {
          auto spinner = std::make_unique<Spinner>();
          spinner->setSpinnerSize(12.0F);
          spinner->setColor(colorSpecFromRole(ColorRole::OnSurfaceVariant));
          widgets.sizeSpinner = spinner.get();
          row->addChild(std::move(spinner));
        }
        if (application) {
          auto change = std::make_unique<Button>();
          change->setText("Change…");
          change->useEmbeddedAction("apps");
          change->setControlHeight(Style::controlHeightSm);
          change->setEnabled(
              !state.applying
              && !state.refreshing
              && !state.choicesLoading
              && !model.m_applications.empty()
          );
          auto* action = change.get();
          change->setOnClick([callbacks, action] {
            if (callbacks.onChooseApplication)
              callbacks.onChooseApplication(action);
          });
          row->addChild(std::move(change));
        }
        if (rowId == PropertyRowId::Location
            || rowId == PropertyRowId::FullPath
            || rowId == PropertyRowId::LinkTarget)
          addPathCopyButton(*row, valueArea, name, value, callbacks);
        rows->addChild(std::move(row));
        if (application)
          appendErrorNote(
              *rows,
              model.m_applicationError,
              [&model] { model.m_applicationError.clear(); },
              callbacks
          );
      }
      group->addChild(std::move(rows));
      if (generalIdentity && !model.m_mime.empty()) {
        auto scope = makePropertyLabel(
            "Default application changes apply to all " + model.m_mime + " items.",
            true
        );
        scope->setMaxLines(2);
        group->addChild(std::move(scope));
      }
      if (sizeSection && model.m_mountTarget && model.m_capacity >= 0) {
        auto capacity = std::make_unique<ProgressBar>();
        capacity->setProgress(model.m_capacity);
        capacity->setSize(0.0F, 8.0F);
        capacity->setRadius(4.0F);
        group->addChild(std::move(capacity));
      }
      body.addChild(std::move(group));
    }
    if (!state.folderIconError.empty()) {
      auto error = makePropertyLabel(state.folderIconError);
      error->setColor(colorSpecFromRole(ColorRole::Error));
      error->setMaxLines(0);
      body.addChild(std::move(error));
    }
  }

  void PropertiesTabBuilder::buildPermissionsTab(
      Flex& body,
      PropertiesModel& model,
      const PropertiesTabState& state,
      PropertiesTabWidgets& widgets,
      const PropertiesTabCallbacks& callbacks
  ) {
    if (model.m_permissions.empty()) {
      body.addChild(makePropertyLabel("No metadata available for this item.", true));
      return;
    }
    for (const auto& sectionData : model.m_permissions) {
      if (sectionData.rows.empty())
        continue;
      auto group = makePropertySection(sectionData.title);
      auto rows = std::make_unique<Flex>();
      rows->setDirection(FlexDirection::Vertical);
      rows->setAlign(FlexAlign::Stretch);
      rows->setGap(7.0F);
      for (const auto& [rowId, name, value] : sectionData.rows) {
        auto row = std::make_unique<Flex>();
        row->setDirection(FlexDirection::Horizontal);
        row->setAlign(FlexAlign::Center);
        row->setGap(12.0F);
        auto key = makePropertyLabel(name, true);
        key->setMinWidth(126.0F);
        key->setMaxWidth(126.0F);
        row->addChild(std::move(key));
        if (!model.m_multipleSelection
            && model.m_permissionEditable
            && sectionData.id == PropertySectionId::Ownership
            && (rowId == PropertyRowId::Owner || rowId == PropertyRowId::Group)) {
          const bool groupChoice = rowId == PropertyRowId::Group;
          const auto choices = groupChoice ? model.m_accounts.groups : model.m_accounts.users;
          const auto current = groupChoice ? model.m_gid : model.m_uid;
          const auto pending = groupChoice ? model.m_pendingGroup : model.m_pendingOwner;
          auto select = std::make_unique<Select>();
          select->setControlHeight(Style::controlHeightSm);
          select->setFlexGrow(1.0F);
          select->setFontSize(Style::fontSizeBody * 0.92F);
          std::vector<std::string> options;
          auto selected = static_cast<std::size_t>(-1);
          for (std::size_t i = 0; i < choices.size(); ++i) {
            options.push_back(
                choices[i].name
                + (groupChoice ? " (GID " : " (UID ")
                + std::to_string(choices[i].id)
                + ")"
            );
            if ((!pending.empty() && choices[i].name == pending)
                || (pending.empty() && choices[i].id == current))
              selected = i;
          }
          select->setOptions(std::move(options));
          if (selected != static_cast<std::size_t>(-1))
            select->setSelectedIndexSilently(selected);
          else {
            select->clearSelection();
            select->setPlaceholder(value);
          }
          select->setEnabled(
              model.m_permissionEditable
              && !state.applying
              && !state.refreshing
              && !state.choicesLoading
              && !choices.empty()
          );
          select->setOnSelectionChanged([&model,
                                         applying = state.applying,
                                         choices,
                                         groupChoice,
                                         current,
                                         callbacks](std::size_t index, std::string_view) {
            if (applying || index >= choices.size())
              return;
            auto& staged = groupChoice ? model.m_pendingGroup : model.m_pendingOwner;
            staged = choices[index].id == current ? "" : choices[index].name;
            model.m_recursive = false;
            if (callbacks.clearDiscardRequested)
              callbacks.clearDiscardRequested();
            if (callbacks.updatePermissionControls)
              callbacks.updatePermissionControls();
          });
          widgets.ownershipSelects[groupChoice ? 1 : 0] = select.get();
          row->addChild(std::move(select));
          rows->addChild(std::move(row));
          continue;
        }
        row->addChild(makeReadOnlyValue(value, false, false, widgets, callbacks));
        rows->addChild(std::move(row));
      }
      if (sectionData.id == PropertySectionId::Ownership) {
        if (!model.m_permissionEditable && !model.m_permissionMessage.empty()) {
          auto note = makePropertyLabel(model.m_permissionMessage, true);
          note->setMaxLines(0);
          rows->addChild(std::move(note));
        }
        if (!model.m_modeAvailable || model.m_multipleSelection)
          appendErrorNote(
              *rows,
              model.m_permissionError,
              [&model] { model.m_permissionError.clear(); },
              callbacks
          );
      }
      group->addChild(std::move(rows));
      body.addChild(std::move(group));
    }
    if (model.m_modeAvailable) {
      auto access = makePropertySection("Access permissions");
      const char* names[] = {"Owner", "Group", "Others"};
      const char* headings[] = {
          "Read",
          "Write",
          model.m_multipleSelection ? "Execute / Traverse"
              : model.m_directory   ? "Traverse"
                                    : "Execute"
      };
      auto columns = std::make_unique<Flex>();
      columns->setDirection(FlexDirection::Horizontal);
      columns->setAlign(FlexAlign::Center);
      columns->setGap(8.0F);
      auto blank = std::make_unique<Flex>();
      blank->setFlexGrow(1.0F);
      columns->addChild(std::move(blank));
      for (const auto* heading : headings) {
        auto column = std::make_unique<Flex>();
        column->setMinWidth(70);
        column->setMaxWidth(70);
        column->setJustify(FlexJustify::Center);
        column->addChild(makePropertyLabel(heading, true));
        columns->addChild(std::move(column));
      }
      access->addChild(std::move(columns));
      if (model.m_multipleSelection) {
        auto mixed = makePropertyLabel(model.m_permissionMessage, true);
        mixed->setMaxLines(0);
        access->addChild(std::move(mixed));
      }
      for (std::size_t rowIndex = 0; rowIndex < 3; ++rowIndex) {
        auto row = std::make_unique<Flex>();
        row->setDirection(FlexDirection::Horizontal);
        row->setAlign(FlexAlign::Center);
        row->setGap(8.0F);
        auto name = makePropertyLabel(names[rowIndex]);
        name->setFlexGrow(1.0F);
        row->addChild(std::move(name));
        for (std::size_t bit = 0; bit < 3; ++bit) {
          auto check = std::make_unique<Checkbox>();
          const auto mask = (4U >> bit) << ((2 - rowIndex) * 3);
          check->setOnChange([&model, mask, callbacks](bool checked) {
            model.m_editedMode = checked ? model.m_editedMode | mask : model.m_editedMode & ~mask;
            if (model.m_multipleSelection) {
              model.m_selectionTouchedMode |= mask;
              for (auto& item : model.m_selectionPermissionItems)
                item.applied = false;
            }
            if (callbacks.clearDiscardRequested)
              callbacks.clearDiscardRequested();
            if (callbacks.updatePermissionControls)
              callbacks.updatePermissionControls();
          });
          widgets.permissionChecks[rowIndex][bit] = check.get();
          auto cell = std::make_unique<Flex>();
          cell->setMinWidth(70);
          cell->setMaxWidth(70);
          cell->setJustify(FlexJustify::Center);
          cell->addChild(std::move(check));
          row->addChild(std::move(cell));
        }
        access->addChild(std::move(row));
        if (rowIndex != 2)
          access->addChild(std::make_unique<Separator>());
      }
      appendErrorNote(
          *access,
          model.m_permissionError,
          [&model] { model.m_permissionError.clear(); },
          callbacks
      );
      body.addChild(std::move(access));
    }
    if (model.m_directory && model.m_permissionEditable) {
      auto contents = makePropertySection("Apply to contents");
      auto row = std::make_unique<Flex>();
      row->setDirection(FlexDirection::Horizontal);
      row->setAlign(FlexAlign::Center);
      row->setGap(6.0F);
      auto recursive = std::make_unique<Checkbox>();
      widgets.recursiveCheck = recursive.get();
      recursive->setOnChange([&model, callbacks](bool checked) {
        model.m_recursive = checked;
        for (auto& item : model.m_selectionPermissionItems)
          if (item.directory)
            item.applied = false;
        if (callbacks.clearDiscardRequested)
          callbacks.clearDiscardRequested();
        if (callbacks.updatePermissionControls)
          callbacks.updatePermissionControls();
      });
      row->addChild(std::move(recursive));
      auto text = makePropertyLabel("Apply changes recursively to all files and folders");
      text->setFlexGrow(1.0F);
      text->setMaxLines(2);
      row->addChild(std::move(text));
      contents->addChild(std::move(row));
      body.addChild(std::move(contents));
    }
  }

  void PropertiesTabBuilder::buildDetailsTab(
      Flex& body,
      PropertiesModel& model,
      PropertiesTabWidgets& widgets,
      const PropertiesTabCallbacks& callbacks
  ) {
    buildPropertySections(body, model.m_details, model, widgets, callbacks);
  }

  void PropertiesTabBuilder::buildMetadataTab(
      Flex& body,
      PropertiesModel& model,
      const PropertiesTabState& state,
      PropertiesTabWidgets& widgets,
      const PropertiesTabCallbacks& callbacks
  ) {
    if (!model.m_metadataEntry) {
      buildPropertySections(body, {}, model, widgets, callbacks);
      return;
    }
    if (callbacks.onRequestExtendedMetadata)
      callbacks.onRequestExtendedMetadata();
    if (!state.extendedMetadata) {
      body.addChild(makePropertyLabel("Reading extended metadata…", true));
      return;
    }

    std::vector<PropertySection> sections;
    const auto append = [&](std::string_view title, ViewColumn first, ViewColumn last) {
      PropertySection group{PropertySectionId::OtherMetadata, std::string(title), {}};
      for (auto column : kViewColumns) {
        if (column < first || column > last)
          continue;
        const auto role = *metadataRole(column);
        const auto value =
            columnMetadataValue(*model.m_metadataEntry, role, &*state.extendedMetadata);
        auto text = formatColumnMetadata(value, role, state.settings.displayFormat());
        if (!text.empty())
          group.rows.push_back(
              {PropertyRowId::CustomMetadata,
               std::string(kViewColumnLabels[viewColumnIndex(column)]),
               sanitizeFilenameForDisplay(text)}
          );
      }
      if (!group.rows.empty())
        sections.push_back(std::move(group));
    };
    append("General", ViewColumn::MimeType, ViewColumn::MimeType);
    for (const auto& group : kMetadataColumnGroups)
      append(group.label, group.first, group.last);
    buildPropertySections(body, sections, model, widgets, callbacks);
  }

  void PropertiesTabBuilder::buildPropertySections(
      Flex& body,
      const std::vector<PropertySection>& sections,
      PropertiesModel& model,
      PropertiesTabWidgets& widgets,
      const PropertiesTabCallbacks& callbacks
  ) {
    if (sections.empty()) {
      body.addChild(makePropertyLabel("No metadata available for this item.", true));
      return;
    }
    for (const auto& sectionData : sections) {
      if (sectionData.rows.empty())
        continue;
      auto group = makePropertySection(sectionData.title);
      auto rows = std::make_unique<Flex>();
      rows->setDirection(FlexDirection::Vertical);
      rows->setAlign(FlexAlign::Stretch);
      rows->setGap(7.0F);
      for (const auto& [rowId, name, value] : sectionData.rows) {
        auto row = std::make_unique<Flex>();
        row->setDirection(FlexDirection::Horizontal);
        row->setAlign(FlexAlign::Center);
        row->setGap(12.0F);
        auto key = makePropertyLabel(name, true);
        const float keyWidth = sectionData.id == PropertySectionId::Identity ? 84.0F : 126.0F;
        key->setMinWidth(keyWidth);
        key->setMaxWidth(keyWidth);
        row->addChild(std::move(key));
        const bool expanded = model.m_expandedMetadata.contains(name);
        auto val = makeReadOnlyValue(value, expanded, false, widgets, callbacks);
        auto* valueArea = val->inputArea();
        row->addChild(std::move(val));
        if (value.size() > 36) {
          auto expand = std::make_unique<Button>();
          expand->setText(expanded ? "Less" : "More");
          expand->setVariant(ButtonVariant::Ghost);
          expand->useForegroundHover();
          expand->setControlHeight(Style::controlHeightSm);
          expand->setOnClick([&model, name, callbacks] {
            if (!model.m_expandedMetadata.erase(name))
              model.m_expandedMetadata.insert(name);
            if (callbacks.markDirtyAndRequestLayout)
              callbacks.markDirtyAndRequestLayout();
          });
          row->addChild(std::move(expand));
        }
        if (rowId == PropertyRowId::Location
            || rowId == PropertyRowId::FullPath
            || rowId == PropertyRowId::LinkTarget)
          addPathCopyButton(*row, valueArea, name, value, callbacks);
        rows->addChild(std::move(row));
      }
      group->addChild(std::move(rows));
      body.addChild(std::move(group));
    }
  }
} // namespace filemanager
