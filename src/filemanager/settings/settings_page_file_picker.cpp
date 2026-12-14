#include "filemanager/settings/preference_rows.h"

namespace filemanager {
  void buildFilePickerSettingsPage(Flex& parent, const SettingsPageContext& ctx) {
    const auto prefs = ctx.settings.pickerPreferences();
    auto& card = *addPreferenceCard(parent, "File Picker", "folder-open", ctx);
    choicePreference(
        card,
        ctx,
        "Starting folder",
        "An application-supplied folder takes precedence.",
        {"files", "picker_start_last"},
        {"Home", "Last accepted folder"},
        {false, true},
        prefs.startLast,
        &FileManagerSettings::setPickerStartLast
    );
    choicePreference(
        card,
        ctx,
        "View",
        {},
        {"files", "picker_view"},
        {"List", "Grid", "Column"},
        {PickerView::List, PickerView::Grid, PickerView::Column},
        prefs.view,
        &FileManagerSettings::setPickerView
    );
    choicePreference(
        card,
        ctx,
        "Sort by",
        {},
        {"files", "picker_sort_field"},
        {"Name", "Size", "Modified", "Created", "Accessed", "Type"},
        {FileDialogSortField::Name,
         FileDialogSortField::Size,
         FileDialogSortField::Modified,
         FileDialogSortField::Created,
         FileDialogSortField::Accessed,
         FileDialogSortField::Type},
        prefs.sortField,
        &FileManagerSettings::setPickerSortField
    );
    togglePreference(
        card,
        ctx,
        "Descending",
        {},
        {"files", "picker_descending"},
        prefs.descending,
        &FileManagerSettings::setPickerDescending
    );
    togglePreference(
        card,
        ctx,
        "Show hidden files",
        {},
        {"files", "picker_hidden"},
        prefs.hidden,
        &FileManagerSettings::setPickerHidden
    );
    choicePreference(
        card,
        ctx,
        "Zoom",
        {},
        {"files", "picker_zoom"},
        {"80%", "100%", "125%", "150%"},
        {80, 100, 125, 150},
        prefs.zoom,
        &FileManagerSettings::setPickerZoom
    );
    togglePreference(
        card,
        ctx,
        "Preview pane",
        {},
        {"files", "picker_preview"},
        prefs.preview,
        &FileManagerSettings::setPickerPreview
    );
  }
} // namespace filemanager
