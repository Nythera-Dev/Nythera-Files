#include "filemanager/dialogs/compression_dialog_controller.h"

#include "core/files/display_text.h"
#include "filemanager/interaction/file_interaction.h"
#include "filemanager/settings/inline_settings_hint.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"
#include "ui/controls/scroll_view.h"
#include "ui/controls/select.h"
#include "ui/dialogs/file_dialog.h"
#include "ui/style.h"

#include <algorithm>
#include <array>

namespace filemanager {

  CompressionDialogController::CompressionDialogController(
      ModalDialogHost& modalDialog,
      TabManager& tabs,
      FileOperationManager& operations,
      Callbacks callbacks
  )
      : m_modalDialog(modalDialog),
        m_tabs(tabs),
        m_operations(operations),
        m_callbacks(std::move(callbacks)) {}

  void CompressionDialogController::shutdown() noexcept { m_shutdown = true; }

  void CompressionDialogController::show(
      std::vector<std::string> sources,
      const std::string& baseName,
      bool canGzip
  ) {
#ifdef NYTHERA_FILES_ARCHIVES
    using namespace filemanager::archive_backend;
    if (m_shutdown || m_modalDialog.isOpen())
      return;
    struct Form {
      Format format = Format::TarGzip;
      Method method = Method::Default;
      Level level = Level::Balanced;
      bool open = true;
      bool settingsOpen = false;
      bool passwordsOpen = false;
      Input *destination = nullptr, *name = nullptr, *password = nullptr, *confirmation = nullptr;
      Label *suffix = nullptr, *error = nullptr;
      Flex *methods = nullptr, *levels = nullptr, *passwords = nullptr;
      ScrollView* scroll = nullptr;
      Button *settingsToggle = nullptr, *passwordToggle = nullptr;
      filemanager::InlineSettingsHint* dependencyHint = nullptr;
      Select* methodSelect = nullptr;
      std::vector<Method> methodOptions;
      std::vector<std::pair<Level, Button*>> levelButtons;
      std::string output;
      EncryptionOptions options;
    };
    const auto form = std::make_shared<Form>();
    constexpr std::array formatNames{
        std::pair{Format::TarGzip, "TAR.GZ"},
        std::pair{Format::Zip, "ZIP"},
        std::pair{Format::SevenZip, "7z"},
        std::pair{Format::Tar, "TAR"},
        std::pair{Format::TarXz, "TAR.XZ"},
        std::pair{Format::TarZstd, "TAR.ZST"},
        std::pair{Format::TarBzip2, "TAR.BZ2"},
        std::pair{Format::Gzip, "Gzip"},
    };
    const auto available = capabilities();
    const auto writable = [available, canGzip](Format format) {
      const auto it = std::ranges::find(available, format, &Capability::format);
      return it != available.end() && it->create && (format != Format::Gzip || canGzip);
    };
    if (!writable(form->format)) {
      const auto* const it =
          std::ranges::find_if(formatNames, [&](const auto& item) { return writable(item.first); });
      if (it == formatNames.end())
        return;
      form->format = it->first;
    }
    auto sortedFormats = formatNames;
    std::ranges::sort(sortedFormats, {}, [](const auto& item) {
      return std::string_view(item.second);
    });
    const auto initial = m_tabs.activeTab().session.path();
    const auto tabId = m_tabs.activeTabId();
    const auto navigation = m_tabs.activeTab().session.navigationGeneration();
    const auto setShown = [](Node* node, bool shown) {
      node->setVisible(shown);
      node->setParticipatesInLayout(shown);
    };
    const auto encryptionAvailable = [](Format format) {
      return format == Format::Zip ? canEncryptZip()
                                   : format == Format::SevenZip && sevenZipProgram().has_value();
    };
    const auto showError = [this, form, setShown](std::string_view message) {
      form->error->setText(message);
      setShown(form->error, !message.empty());
      m_modalDialog.requestLayout();
    };
    const auto fittedHeight = [form](float height) {
      return height - form->scroll->contentViewportHeight() + form->scroll->content()->height();
    };
    const auto refreshMethods = [form] {
      constexpr std::array methodNames{
          std::pair{Method::Copy, "Copy"},
          std::pair{Method::Deflate, "Deflate"},
          std::pair{Method::Lzma, "LZMA"},
          std::pair{Method::Lzma2, "LZMA2"},
          std::pair{Method::Store, "Store"},
      };
      std::vector<std::string> options;
      form->methodOptions.clear();
      if (form->format == Format::Zip || form->format == Format::SevenZip) {
        for (const auto& [method, label] : methodNames) {
          if (canWriteMethod(form->format, method)) {
            form->methodOptions.push_back(method);
            options.emplace_back(label);
          }
        }
      }
      form->methodSelect->setOptions(std::move(options));
      const auto defaultMethod = form->format == Format::Zip ? Method::Deflate : Method::Lzma2;
      const auto selected = std::ranges::find(form->methodOptions, defaultMethod);
      if (selected != form->methodOptions.end())
        form->methodSelect->setSelectedIndexSilently(
            static_cast<std::size_t>(selected - form->methodOptions.begin())
        );
      else
        form->methodSelect->clearSelection();
    };
    const auto sync = [this, form, setShown, encryptionAvailable] {
      form->suffix->setText(extension(form->format));
      setShown(form->methods, form->settingsOpen && !form->methodOptions.empty());
      setShown(form->levels, form->settingsOpen);
      const bool usesLevel = form->format != Format::Tar
          && form->method != Method::Store
          && form->method != Method::Copy;
      for (const auto& [level, button] : form->levelButtons) {
        button->setEnabled(usesLevel);
        button->setVariant(form->level == level ? ButtonVariant::Primary : ButtonVariant::Outline);
      }
      const bool encryption = encryptionAvailable(form->format);
      form->passwordToggle->setEnabled(encryption);
      form->dependencyHint->setMessage(
          form->format == Format::SevenZip && !encryption ? "Encrypted 7z unavailable —" : ""
      );
      setShown(form->passwords, encryption && form->passwordsOpen);
      form->settingsToggle->setGlyph(form->settingsOpen ? "chevron-down" : "chevron-right");
      form->passwordToggle->setGlyph(form->passwordsOpen ? "chevron-down" : "chevron-right");
      m_modalDialog.requestLayout();
    };
    m_modalDialog.showDialog(
        "Compress To…",
        {},
        {{"Cancel", 0, filemanager::DialogChoiceStyle::Cancel},
         {"Compress", 1, filemanager::DialogChoiceStyle::Primary}},
        [this, form, sources = std::move(sources), tabId, navigation](int result) mutable {
          const auto* tab = m_tabs.findTab(tabId);
          if (result == 1
              && m_callbacks.isWindowOpen()
              && tab
              && tab->session.navigationGeneration() == navigation
              && !tab->hasActiveAdminSession())
            m_operations.compress(
                std::move(sources),
                std::move(form->output),
                form->format,
                form->level,
                std::move(form->options)
            );
        },
        m_callbacks.mainSurface(),
        filemanager::ModalDialogHost::CustomContent{
            .buildFields =
                [=, this](Flex& root, float width) {
                  auto scroll = std::make_unique<ScrollView>();
                  scroll->setFlexGrow(1);
                  scroll->setViewportPaddingH(0);
                  scroll->setViewportPaddingV(0);
                  form->scroll = scroll.get();
                  auto& content = *scroll->content();
                  content.setGap(Style::spaceSm);
                  content.setAlign(FlexAlign::Stretch);
                  auto label = [](Flex& box, std::string_view text) {
                    auto node = std::make_unique<Label>();
                    node->setText(text);
                    return static_cast<Label*>(box.addChild(std::move(node)));
                  };
                  auto row = [](Flex& box, bool wrap = false) {
                    auto node = std::make_unique<Flex>();
                    node->setAlign(FlexAlign::Center);
                    node->setGap(Style::spaceXs);
                    node->setWrap(wrap);
                    return static_cast<Flex*>(box.addChild(std::move(node)));
                  };
                  auto input = [](Flex& box,
                                  std::string_view value,
                                  std::string_view placeholder,
                                  bool secret = false) {
                    auto node = std::make_unique<Input>();
                    node->setPasswordMode(secret);
                    node->setPlaceholder(placeholder);
                    node->setValue(value);
                    return static_cast<Input*>(box.addChild(std::move(node)));
                  };
                  auto button = [](Flex& box, std::string_view text, std::function<void()> action) {
                    auto node = std::make_unique<Button>();
                    node->setText(text);
                    node->setControlHeight(Style::controlHeightSm);
                    node->setVariant(ButtonVariant::Outline);
                    node->setOnClick(std::move(action));
                    return static_cast<Button*>(box.addChild(std::move(node)));
                  };
                  const auto field = [&](std::string_view title) -> Flex& {
                    auto group = std::make_unique<Flex>();
                    group->setDirection(FlexDirection::Vertical);
                    group->setAlign(FlexAlign::Stretch);
                    group->setGap(Style::spaceXs);
                    label(*group, title);
                    return *static_cast<Flex*>(content.addChild(std::move(group)));
                  };
                  auto& destRow = *row(field("Destination"));
                  form->destination = input(destRow, initial.native(), "Destination folder");
                  form->destination->setFlexGrow(1);
                  auto* browse = button(destRow, "Browse…", [form, initial, showError] {
                    const std::filesystem::path current(form->destination->value());
                    if (!FileDialog::open(
                            {.mode = FileDialogMode::SelectFolder,
                             .startDirectory = current.is_absolute() ? current : initial,
                             .title = "Choose archive destination"},
                            [form](auto location) {
                              if (form->open && location)
                                form->destination->setValue(location->native());
                            }
                        ))
                      showError("Could not open the destination picker.");
                  });
                  browse->setControlHeight(Style::controlHeight);
                  auto& nameRow = *row(field("Archive name"));
                  form->name = input(
                      nameRow,
                      filemanager::sanitizeFilenameForDisplay(baseName),
                      "Archive name"
                  );
                  form->name->setFlexGrow(1);
                  form->suffix = label(nameRow, {});
                  auto formatSelect = std::make_unique<Select>();
                  std::vector<std::string> options;
                  std::vector<Format> formats;
                  for (const auto& [format, title] : sortedFormats) {
                    if (!writable(format))
                      continue;
                    formats.push_back(format);
                    options.emplace_back(title);
                  }
                  formatSelect->setOptions(std::move(options));
                  formatSelect->setSelectedIndexSilently(
                      static_cast<std::size_t>(
                          std::ranges::find(formats, form->format) - formats.begin()
                      )
                  );
                  formatSelect->setOnSelectionChanged([form,
                                                       formats = std::move(formats),
                                                       refreshMethods,
                                                       sync](std::size_t index, auto) {
                    const auto format = formats[index];
                    if (form->format == format)
                      return;
                    form->format = format;
                    form->method = Method::Default;
                    form->password->setValue("");
                    form->confirmation->setValue("");
                    form->passwordsOpen = false;
                    refreshMethods();
                    sync();
                  });
                  field("Format").addChild(std::move(formatSelect));
                  form->settingsToggle =
                      button(*row(content), "Compression settings", [form, sync] {
                        form->settingsOpen = !form->settingsOpen;
                        sync();
                      });
                  form->settingsToggle->setContentAlign(ButtonContentAlign::Start);
                  form->methods = &field("Compression method");
                  auto methodSelect = std::make_unique<Select>();
                  methodSelect->setOnSelectionChanged([form, sync](std::size_t index, auto) {
                    form->method = form->methodOptions[index];
                    sync();
                  });
                  form->methodSelect =
                      static_cast<Select*>(form->methods->addChild(std::move(methodSelect)));
                  refreshMethods();
                  form->levels = &field("Compression level");
                  auto& levelRow = *row(*form->levels, true);
                  for (const auto& [level, title] : std::array{
                           std::pair{Level::Fast, "Fast"},
                           std::pair{Level::Balanced, "Normal"},
                           std::pair{Level::Maximum, "Maximum"}
                       }) {
                    form->levelButtons.emplace_back(
                        level,
                        button(levelRow, title, [form, level, sync] {
                          form->level = level;
                          sync();
                        })
                    );
                  }
                  form->passwordToggle = button(*row(content), "Password protection", [form, sync] {
                    form->passwordsOpen = !form->passwordsOpen;
                    if (!form->passwordsOpen) {
                      form->password->setValue("");
                      form->confirmation->setValue("");
                    }
                    sync();
                  });
                  form->passwordToggle->setContentAlign(ButtonContentAlign::Start);
                  form->dependencyHint = static_cast<filemanager::InlineSettingsHint*>(
                      content.addChild(std::make_unique<filemanager::InlineSettingsHint>([this] {
                        m_callbacks.openOptionalDependencies();
                      }))
                  );
                  auto passwords = std::make_unique<Flex>();
                  passwords->setDirection(FlexDirection::Vertical);
                  passwords->setAlign(FlexAlign::Stretch);
                  passwords->setGap(Style::spaceXs);
                  form->passwords = static_cast<Flex*>(content.addChild(std::move(passwords)));
                  form->password = input(*form->passwords, {}, "Password", true);
                  form->confirmation = input(*form->passwords, {}, "Confirm password", true);
                  form->error = label(content, {});
                  form->error->setColor(colorSpecFromRole(ColorRole::Error));
                  form->error->setMaxWidth(width - 56);
                  form->error->setMaxLines(2);
                  setShown(form->error, false);
                  root.addChild(std::move(scroll));
                  sync();
                },
            .initialFocus = [form] { return form->name ? form->name->inputArea() : nullptr; },
            .onPrepareLayout =
                [this, fittedHeight](Renderer&) {
                  m_modalDialog.setCompactHeight(
                      fittedHeight(static_cast<float>(m_modalDialog.surface()->height()))
                  );
                },
            .onInitialLayout =
                [fittedHeight](Renderer&, float height, std::optional<float>& compactHeight) {
                  compactHeight = fittedHeight(height);
                  return true;
                },
            .interceptResponse =
                [form, encryptionAvailable, showError](int result) {
                  if (result != 1)
                    return false;
                  const auto reject = [&](std::string_view message) {
                    showError(message);
                    return true;
                  };
                  if (!form->destination || !form->name)
                    return true;
                  const std::filesystem::path destination(form->destination->value());
                  auto name = form->name->value();
                  const auto suffix = extension(form->format);
                  if (name.ends_with(suffix))
                    name.resize(name.size() - suffix.size());
                  if (!destination.is_absolute())
                    return reject("Choose an absolute destination folder.");
                  if (!filemanager::validFileName(name) || name.contains('\\'))
                    return reject("Enter a valid archive name.");
                  const auto& password = form->password->value();
                  if (form->passwordsOpen && encryptionAvailable(form->format)) {
                    if (password.empty() || password != form->confirmation->value())
                      return reject("Enter matching passwords.");
                    if (form->format == Format::SevenZip
                        && password.find_first_of("\r\n") != std::string::npos)
                      return reject("7z passwords cannot contain line breaks.");
                    form->options.password = password;
                  }
                  form->options.method = form->method;
                  form->output = (destination / (name + std::string(suffix))).native();
                  return false;
                },
            .onDismiss =
                [this, form] {
                  form->open = false;
                  if (form->password) {
                    form->password->setValue("");
                    form->confirmation->setValue("");
                  }
                  if (m_callbacks.isDestinationPickerOpen())
                    m_callbacks.closeDestinationPicker();
                },
            .fillContent = true,
            .usePreferredInitialHeight = true,
            .headerCloseButton = true,
            .compositorBorder = true,
            .compactHeightMode = true,
            .selectDropdowns = true,
            .rememberSize = false,
            .preferredWidth = 480,
            .preferredHeight = 640,
            .minWidth = 420,
        }
    );
#else
    (void)sources;
    (void)baseName;
    (void)canGzip;
#endif
  }

} // namespace filemanager
