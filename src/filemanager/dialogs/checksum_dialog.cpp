#include "filemanager/dialogs/checksum_dialog.h"

#include "core/input/key_modifiers.h"
#include "filemanager/admin/protected_file_operations.h"
#include "filemanager/checksum/checksum_store.h"
#include "filemanager/dialogs/modal_dialog_host.h"
#include "filemanager/interaction/file_interaction.h"
#include "filemanager/menus/menu_ids.h"
#include "filemanager/operations/file_operation_engine.h"
#include "filemanager/workspace/browser_tab.h"
#include "ui/builders.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/glyph.h"
#include "ui/controls/input.h"
#include "ui/controls/joined_action_row.h"
#include "ui/controls/label.h"
#include "ui/controls/progress_bar.h"
#include "ui/controls/select.h"
#include "ui/controls/select_popup_context.h"
#include "ui/dialogs/file_dialog_popup.h"
#include "ui/palette.h"
#include "ui/style.h"
#include "ui/typography.h"
#include "wayland/native_data_transfer.h"
#include "wayland/wayland_connection.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <gio/gio.h>
#include <iterator>
#include <vector>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace filemanager {

  namespace {
    constexpr int kCalculateChecksum = 1;
    constexpr int kCopyChecksum = 2;
    constexpr int kCloseChecksum = 3;
    constexpr int kSaveChecksum = 4;
    constexpr int kVerifyChecksum = 5;
    constexpr std::uint32_t kChecksumDialogWidth = 680;

    class HashInput final : public Input {
    public:
      HashInput() {
        auto overflow = std::make_unique<Label>();
        overflow->setText("…");
        overflow->setColor(colorSpecFromRole(ColorRole::OnSurfaceVariant));
        overflow->setVisible(false);
        m_overflow = overflow.get();
        setTrailingLabel(std::move(overflow));
      }

    private:
      void doArrange(Renderer& renderer, const LayoutRect& rect) override {
        // Match Input's default text viewport before it reserves space for the trailing label.
        constexpr float textInset = Style::spaceMd + 3.0F;
        const auto fullWidth = renderer.measureText(value(), Style::fontSizeBody).width;
        m_overflow->setVisible(!value().empty() && fullWidth > rect.width - 2.0F * textInset);
        Node::doArrange(renderer, rect);
      }

      Label* m_overflow = nullptr;
    };

  } // namespace

  struct ChecksumDialogController::ChecksumJob {
    std::filesystem::path target;
    std::filesystem::path manifest;
    std::filesystem::path database;
    checksum::Algorithm algorithm;
    Operation operation = Operation::Calculate;
    std::string expected;
    std::string persistenceError;
    bool readDatabase = false;
    checksum::ManifestWrite manifestWrite = checksum::ManifestWrite::Sidecar;
    checksum::Result result;
    std::shared_ptr<GCancellable> cancel{g_cancellable_new(), g_object_unref};
    std::atomic<int> percent{-1};
    std::optional<AdminSessionClient::OperationTransport> protectedOperation;
  };

  struct ChecksumDialogController::Request {
    ChecksumDialogController* owner;
    std::weak_ptr<bool> alive;
    std::shared_ptr<ChecksumJob> job;

    [[nodiscard]] bool isCurrent() const {
      const auto locked = alive.lock();
      return locked
          && *locked
          && owner->m_dialog
          && !owner->m_dialogHost.closeQueued()
          && owner->m_dialog->job == job;
    }
  };

  ChecksumDialogController::ChecksumDialogController(
      ModalDialogHost& dialogHost,
      NativeDataTransfer& transfer,
      WaylandConnection& wayland,
      Callbacks callbacks
  )
      : m_dialogHost(dialogHost),
        m_transfer(transfer),
        m_wayland(wayland),
        m_callbacks(std::move(callbacks)) {}

  ChecksumDialogController::~ChecksumDialogController() {
    *m_alive = false;
    dismiss();
  }

  ContextMenuControlEntry ChecksumDialogController::menuEntry(bool enabled) {
    return {.id = menu_id::kChecksum, .label = "Checksum…", .enabled = enabled};
  }

  std::optional<std::filesystem::path>
  ChecksumDialogController::eligibleTarget(const BrowserTab& tab) {
    if (!tab.capabilities().canChecksum
        || !tab.selectedPath()
        || !tab.isPathSelected(tab.selectedPath()->string())
        || tab.selectionCount() != 1
        || tab.session.loading()
        || tab.session.browsingTrash())
      return std::nullopt;
    if (tab.hasActiveAdminSession() && !userCanReadPath(*tab.selectedPath())) {
      const auto entry =
          std::ranges::find(tab.session.entries(), *tab.selectedPath(), &FileEntry::absPath);
      if (entry != tab.session.entries().end()
          && !entry->isDir
          && !entry->isSymlink
          && !entry->type.starts_with("inode/"))
        return tab.selectedPath();
      return std::nullopt;
    }
    return checksum::eligibleSelection(*tab.selectedPath(), 1, true) ? tab.selectedPath()
                                                                     : std::nullopt;
  }

  void ChecksumDialogController::showForTab(
      BrowserTab& tab,
      std::function<BrowserTab*(std::uint64_t)> findTab,
      const std::function<void()>& closeTransientUi
  ) {
    const auto target = eligibleTarget(tab);
    if (!target)
      return;
    ProtectedChecksum protectedChecksum;
    if (tab.hasActiveAdminSession() && !userCanReadPath(*target)) {
      protectedChecksum = [findTab = std::move(findTab),
                           id = tab.id,
                           generation = tab.adminSession.sessionGeneration(),
                           path = *target](
                              auto algorithm
                          ) -> std::optional<AdminSessionClient::OperationTransport> {
        auto* origin = findTab ? findTab(id) : nullptr;
        if (!origin
            || !origin->hasActiveAdminSession()
            || origin->adminSession.sessionGeneration() != generation)
          return std::nullopt;
        return origin->adminSession.runOperation(
            {.kind = file_operation_engine::Kind::ProtectedChecksum,
             .destination = path.string(),
             .contentRevision = std::to_string(static_cast<unsigned>(algorithm))},
            generation
        );
      };
    }
    if (closeTransientUi)
      closeTransientUi();
    show(*target, std::move(protectedChecksum));
  }

  void ChecksumDialogController::show(
      const std::filesystem::path& target,
      ProtectedChecksum protectedChecksum
  ) {
    if (m_dialogHost.isOpen())
      return;
    m_dialog = std::make_unique<DialogState>();
    m_dialog->target = target;
    m_dialog->protectedChecksum = std::move(protectedChecksum);
    for (const auto algorithm : checksum::manualAlgorithms) {
      auto sidecar = target;
      sidecar += checksum::sidecarExtension(algorithm);
      std::error_code error;
      if (std::filesystem::is_regular_file(sidecar, error) && !error) {
        gchar* contents = nullptr;
        gsize length = 0;
        if (g_file_get_contents(sidecar.c_str(), &contents, &length, nullptr)) {
          const std::string_view raw(contents, length);
          const auto newline = raw.find_first_of(" \t\r\n");
          auto digest = checksum::normalizeHash(raw.substr(0, newline));
          if (checksum::validHash(digest, algorithm)) {
            m_dialog->algorithm = algorithm;
            m_dialog->expectedAlgorithmKnown = true;
            m_dialog->prefilledExpected = std::move(digest);
            m_dialog->expectedSource = ExpectedSource::Sidecar;
            g_free(contents);
            break;
          }
        }
        g_free(contents);
      }
    }
    const std::unique_ptr<char, decltype(&g_free)> filename(
        g_filename_display_basename(target.c_str()),
        g_free
    );
    ModalDialogHost::CustomContent custom{
        .buildFields = [this](Flex& root, float) { buildFields(root); },
        .bindChoiceButton =
            [this](int result, Button* button) {
              if (!m_dialog)
                return;
              if (result == kCalculateChecksum) {
                m_dialog->calculate = button;
                button->setGlyph("calculator");
              } else if (result == kVerifyChecksum) {
                m_dialog->verify = button;
                button->setGlyph("file-check");
              } else if (result == kCopyChecksum) {
                m_dialog->copy = button;
                button->setGlyph("copy");
              } else if (result == kSaveChecksum) {
                m_dialog->save = button;
                button->setGlyph("device-floppy");
              }
            },
        .buildChoiceMenu = [this](int result) { return makeChoiceMenu(result); },
        .afterBuild =
            [this] {
              updateControls();
              prefillSavedChecksum();
            },
        .initialFocus = [this] -> InputArea* {
          return m_dialog && m_dialog->expectedInput ? m_dialog->expectedInput->inputArea()
                                                     : nullptr;
        },
        .onThemeUpdated =
            [this] {
              if (m_dialog && m_dialog->status) {
                const auto text = m_dialog->status->text();
                setStatus(m_dialog->statusTone, text);
              }
            },
        .interceptResponse = [this](int response) { return handleResponse(response); },
        .onBeforeClose =
            [this] {
              if (m_dialog && m_dialog->job)
                g_cancellable_cancel(m_dialog->job->cancel.get());
            },
        .onDismiss = [this] { dismiss(); },
        .hoverTooltips = true,
        .headerCloseButton = true,
        .compositorBorder = true,
        .selectDropdowns = true,
        .sizeToContent = true,
        .preferredWidth = kChecksumDialogWidth,
        .sizeStateKey = "checksum_dialog_size",
        .legacyWidthStateKey = "checksum_dialog_width",
    };
    std::vector<DialogChoice> choices{
        {"Copy", kCopyChecksum},
        {"Save Checksum", kSaveChecksum},
        {"Calculate", kCalculateChecksum},
        {"Verify", kVerifyChecksum, DialogChoiceStyle::Primary},
    };
    custom.configureHeaderCloseButton = [this](Button& button) {
      m_dialog->close = &button;
      button.setOnClick([this] { m_dialogHost.closeDialog(kCloseChecksum); });
    };
    m_dialogHost.showDialog(
        "Checksum",
        filename.get(),
        std::move(choices),
        [this](int) { dismiss(); },
        nullptr,
        std::move(custom)
    );
  }

  bool ChecksumDialogController::handleResponse(int response) {
    if (!m_dialog)
      return false;
    if (response == kCalculateChecksum || response == kVerifyChecksum) {
      start(response == kVerifyChecksum ? Operation::Verify : Operation::Calculate);
      return true;
    }
    if (response == kSaveChecksum) {
      if (m_callbacks.isPickerOpen && m_callbacks.isPickerOpen())
        return true;
      auto sidecar = m_dialog->target;
      sidecar += checksum::sidecarExtension(m_dialog->algorithm);
      save(sidecar, checksum::ManifestWrite::Sidecar);
      return true;
    }
    if (response == kCopyChecksum) {
      auto& dialog = *m_dialog;
      const auto& hash = dialog.calculated->value();
      if (hash.empty())
        return true;
      dialog.copyFeedbackTimer.stop();
      const bool copied = m_transfer.setSelection(
          {{"text/plain;charset=utf-8", hash}},
          m_wayland.lastInputSerial()
      );
      dialog.copy->setText(copied ? "✓ Copied!" : "Copy");
      if (copied) {
        dialog.copyFeedbackTimer.start(std::chrono::seconds(2), [this] {
          if (m_dialog && m_dialog->copy) {
            m_dialog->copy->setText("Copy");
            m_dialogHost.requestLayout();
          }
        });
      }
      m_dialogHost.requestLayout();
      return true;
    }
    if (response == kCloseChecksum && m_dialog->job) {
      stop();
      return true;
    }
    return false;
  }

  void ChecksumDialogController::buildFields(Flex& root) {
    auto& dialog = *m_dialog;
    const auto addLabel = [](Flex& section, std::string_view text, bool secondary = false) {
      auto label = std::make_unique<Label>();
      label->setText(text);
      label->setVisible(!text.empty());
      applyTypography(*label, secondary ? TypographyRole::SupportingText : TypographyRole::Body);
      if (secondary) {
        label->setMaxLines(0);
        label->setColor(colorSpecFromRole(ColorRole::OnSurfaceVariant));
      }
      auto* control = label.get();
      section.addChild(std::move(label));
      return control;
    };
    const auto addInput = [this](Flex& section, std::string_view placeholder, bool readOnly) {
      auto input = std::make_unique<HashInput>();
      input->setControlHeight(Style::controlHeightSm);
      input->setPlaceholder(placeholder);
      input->setReadOnly(readOnly);
      if (readOnly)
        input->setOnCopyText([this](std::string text) {
          if (m_callbacks.writeClipboardText)
            m_callbacks.writeClipboardText(std::move(text));
        });
      Input* control = input.get();
      section.addChild(std::move(input));
      return control;
    };
    auto body = ui::column({.align = FlexAlign::Stretch, .gap = Style::spaceSm});
    auto algorithms = ui::column({.align = FlexAlign::Stretch, .gap = Style::spaceXs});
    std::vector<std::string> algorithmNames;
    for (const auto algorithm : checksum::manualAlgorithms)
      algorithmNames.emplace_back(checksum::name(algorithm));
    auto algorithmSelect = std::make_unique<Select>();
    dialog.algorithmSelect = algorithmSelect.get();
    algorithmSelect->setOptions(std::move(algorithmNames));
    algorithmSelect->setControlHeight(Style::controlHeightSm);
    algorithmSelect->setNotifyOnReselect(true);
    algorithmSelect->setOnSelectionChanged([this](std::size_t index, std::string_view) {
      auto& state = *m_dialog;
      ++m_inputRevision;
      const auto algorithm = checksum::manualAlgorithms[index];
      if (!state.manifest.empty()
          || (algorithm != state.algorithm && state.expectedSource != ExpectedSource::User)) {
        state.expectedInput->setValue("");
        state.expectedSource = ExpectedSource::None;
        if (state.manifest.empty())
          state.expectedAlgorithmKnown = false;
      }
      state.algorithm = algorithm;
      resetResult();
      updateControls();
      prefillSavedChecksum();
    });
    algorithms->addChild(
        ui::row(
            {.align = FlexAlign::Center,
             .justify = FlexJustify::SpaceBetween,
             .gap = Style::spaceSm},
            ui::label(
                {.text = "Algorithm",
                 .configure = [](Label& label) { applyTypography(label, TypographyRole::Body); }}
            ),
            std::move(algorithmSelect)
        )
    );
    dialog.algorithmDescription = addLabel(*algorithms, {}, true);
    body->addChild(std::move(algorithms));
    body->addChild(
        ui::separator({
            .color = colorSpecFromRole(ColorRole::OutlineVariant),
            .orientation = SeparatorOrientation::HorizontalRule,
        })
    );
    {
      auto expected = ui::column({.align = FlexAlign::Stretch, .gap = Style::spaceXs});
      addLabel(*expected, "Expected hash");
      dialog.expectedInput = addInput(*expected, "Paste expected hash", false);
      dialog.expectedInput->setValue(dialog.prefilledExpected);
      addLabel(
          *expected,
          "If the file changes after the checksum was saved, verification will not match.",
          true
      );
      dialog.expectedInput->setOnSubmit([this](const std::string&) { start(Operation::Verify); });
      dialog.expectedInput->setOnChange([this](const std::string& value) { setInput(value); });
      dialog.expectedInput->setOnKeyEvent([this](std::uint32_t sym, std::uint32_t modifiers) {
        if (((modifiers & KeyMod::Ctrl) && (sym == XKB_KEY_v || sym == XKB_KEY_V))
            || ((modifiers & KeyMod::Shift) && sym == XKB_KEY_Insert)) {
          pasteExpected();
          return true;
        }
        return false;
      });
      auto row = std::make_unique<Flex>();
      row->setAlign(FlexAlign::Center);
      row->setGap(Style::spaceMd);
      row->setWrap(true);
      auto paste = std::make_unique<Button>();
      paste->setText("Paste Hash");
      paste->useEmbeddedAction("clipboard-text");
      paste->setOnClick([this] { pasteExpected(); });
      dialog.paste = paste.get();
      row->addChild(std::move(paste));
      auto browse = std::make_unique<Button>();
      browse->setText("Choose Manifest…");
      browse->useEmbeddedAction("folder-open");
      browse->setOnClick([this] { chooseManifest(); });
      dialog.browse = browse.get();
      row->addChild(std::move(browse));
      expected->addChild(std::move(row));
      dialog.verificationHint = addLabel(*expected, {}, true);
      body->addChild(std::move(expected));
    }
    auto result = ui::column({.align = FlexAlign::Stretch, .gap = Style::spaceXs});
    addLabel(*result, "Calculated hash");
    dialog.calculated = addInput(*result, "", true);
    auto progress = std::make_unique<ProgressBar>();
    progress->setFrameSize(0.0F, Style::spaceXs);
    progress->setProgress(0.0F);
    dialog.progress = progress.get();
    result->addChild(std::move(progress));
    auto statusRow = std::make_unique<Flex>();
    statusRow->setDirection(FlexDirection::Horizontal);
    statusRow->setAlign(FlexAlign::Center);
    statusRow->setGap(Style::spaceSm);
    statusRow->setVisible(false);
    auto statusIcon = std::make_unique<Glyph>();
    statusIcon->setGlyphSize(20.0F);
    statusIcon->setVisible(false);
    dialog.statusIcon = statusIcon.get();
    statusRow->addChild(std::move(statusIcon));
    auto status = std::make_unique<Label>();
    status->setMaxLines(0);
    status->setFlexGrow(1.0F);
    dialog.status = status.get();
    statusRow->addChild(std::move(status));
    result->addChild(std::move(statusRow));
    body->addChild(std::move(result));
    root.addChild(std::move(body));
  }

  void ChecksumDialogController::setStatus(DialogState::StatusTone tone, std::string_view text) {
    auto& dialog = *m_dialog;
    dialog.statusTone = tone;
    constexpr float kResultFontSize = 17.0F;
    const auto statusColor = [tone] -> ColorSpec {
      switch (tone) {
      case DialogState::StatusTone::Success:
        return fixedColorSpec(isResolvedLightTheme() ? hex("#16803C") : hex("#4ADE80"));
      case DialogState::StatusTone::Mismatch:
        return fixedColorSpec(isResolvedLightTheme() ? hex("#BE123C") : hex("#E53955"));
      case DialogState::StatusTone::Error:
        return colorSpecFromRole(ColorRole::Error);
      case DialogState::StatusTone::Neutral:
        return colorSpecFromRole(ColorRole::OnSurface);
      }
      return colorSpecFromRole(ColorRole::OnSurface);
    }();
    const bool prominent =
        tone == DialogState::StatusTone::Success || tone == DialogState::StatusTone::Mismatch;
    if (dialog.statusIcon) {
      if (prominent) {
        dialog.statusIcon->setGlyph(
            tone == DialogState::StatusTone::Success ? "circle-check" : "circle-x"
        );
        dialog.statusIcon->setColor(statusColor);
        dialog.statusIcon->setVisible(true);
      } else {
        dialog.statusIcon->setVisible(false);
      }
    }
    dialog.status->setFontSize(prominent ? kResultFontSize : Style::fontSizeBody);
    dialog.status->setFontWeight(prominent ? FontWeight::SemiBold : FontWeight::Normal);
    dialog.status->setColor(statusColor);
    dialog.status->setText(text);
    dialog.status->parent()->setVisible(!text.empty());
  }

  void ChecksumDialogController::chooseManifest() {
    const auto revision = ++m_inputRevision;
    auto& dialog = *m_dialog;
    FileDialogOptions options{
        .mode = FileDialogMode::Open,
        .startDirectory = dialog.target.parent_path(),
        .title = "Choose Checksum Manifest"
    };
    const std::weak_ptr<bool> alive = m_alive;
    if (!FileDialog::open(std::move(options), [this, alive, revision](auto path) {
          const auto locked = alive.lock();
          if (!locked
              || !*locked
              || !m_dialog
              || m_dialog->job
              || m_dialogHost.closeQueued()
              || revision != m_inputRevision
              || !path)
            return;
          auto& state = *m_dialog;
          state.manifest = std::move(*path);
          state.expectedSource = ExpectedSource::User;
          const auto detected = checksum::fromManifestName(state.manifest.filename().string());
          state.expectedAlgorithmKnown = detected.has_value();
          if (detected)
            state.algorithm = *detected;
          start(Operation::ReadManifest);
        })) {
      setStatus(DialogState::StatusTone::Error, "Could not open the manifest picker.");
      m_dialogHost.requestLayout();
    }
  }

  void ChecksumDialogController::pasteExpected() {
    const auto revision = ++m_inputRevision;
    m_transfer.readTextSelection(
        [this, alive = std::weak_ptr<bool>(m_alive), revision](std::optional<std::string> text) {
          const auto locked = alive.lock();
          if (!locked
              || !*locked
              || !m_dialog
              || m_dialogHost.closeQueued()
              || revision != m_inputRevision)
            return;
          auto& dialog = *m_dialog;
          if (!text
              || text->size() > 4096
              || text->contains('\0')
              || !g_utf8_validate(text->data(), static_cast<gssize>(text->size()), nullptr)) {
            setStatus(
                DialogState::StatusTone::Error,
                "The clipboard does not contain a usable checksum."
            );
            m_dialogHost.requestLayout();
            return;
          }
          dialog.expectedInput->setValue(checksum::normalizeHash(*text));
          setInput(dialog.expectedInput->value());
        }
    );
  }

  void ChecksumDialogController::setInput(std::string_view value) {
    ++m_inputRevision;
    auto& dialog = *m_dialog;
    dialog.manifest.clear();
    dialog.expectedSource = value.empty() ? ExpectedSource::None : ExpectedSource::User;
    dialog.expectedAlgorithmKnown = false;
    const auto hash = checksum::normalizeHash(value);
    if (const auto detected = checksum::fromHash(hash);
        detected && checksum::validHash(hash, *detected))
      dialog.algorithm = *detected;
    resetResult();
    updateControls();
  }

  void ChecksumDialogController::prefillSavedChecksum() {
    auto& state = *m_dialog;
    if (!state.manifest.empty()
        || state.expectedSource != ExpectedSource::None
        || !state.expectedInput->value().empty())
      return;
    struct Lookup {
      ChecksumDialogController* owner;
      std::weak_ptr<bool> alive;
      std::uint64_t revision;
      std::filesystem::path database;
      std::filesystem::path target;
      checksum::Algorithm algorithm;
      std::string expected;
    };
    GTask* task = g_task_new(
        nullptr,
        nullptr,
        [](GObject*, GAsyncResult* result, gpointer) {
          auto* completed = G_TASK(result);
          const auto& lookup = *static_cast<Lookup*>(g_task_get_task_data(completed));
          const auto alive = lookup.alive.lock();
          auto* owner = lookup.owner;
          if (!alive
              || !*alive
              || !owner->m_dialog
              || owner->m_dialogHost.closeQueued()
              || lookup.revision != owner->m_inputRevision
              || !g_task_propagate_boolean(completed, nullptr))
            return;
          auto& dialog = *owner->m_dialog;
          if (!dialog.expectedInput->value().empty())
            return;
          dialog.expectedInput->setValue(lookup.expected);
          dialog.expectedSource = ExpectedSource::Database;
          dialog.expectedAlgorithmKnown = true;
          owner->updateControls();
        },
        nullptr
    );
    g_task_set_task_data(
        task,
        new Lookup{
            this,
            m_alive,
            m_inputRevision,
            checksum::savedChecksumsPath(),
            state.target,
            state.algorithm
        },
        [](gpointer data) { delete static_cast<Lookup*>(data); }
    );
    g_task_run_in_thread(task, [](GTask* worker, gpointer, gpointer data, GCancellable*) {
      auto& lookup = *static_cast<Lookup*>(data);
      const bool found = checksum::readSavedChecksum(
          lookup.database,
          lookup.target,
          lookup.algorithm,
          nullptr,
          lookup.expected,
          nullptr
      );
      g_task_return_boolean(worker, found && !lookup.expected.empty());
    });
    g_object_unref(task);
  }

  std::unique_ptr<Button> ChecksumDialogController::makeChoiceMenu(int response) {
    if (response != kSaveChecksum)
      return nullptr;
    auto menu = std::make_unique<Button>();
    menu->setTooltip("Checksum save options");
    menu->setOnClick([this] { openSaveOptions(); });
    m_dialog->saveOptions = menu.get();
    return menu;
  }

  void ChecksumDialogController::openSaveOptions() {
    auto& state = *m_dialog;
    auto* popup = state.saveOptions->popupContext();
    if (!popup
        || !state.canSave
        || state.job
        || m_dialogHost.closeQueued()
        || (m_callbacks.isPickerOpen && m_callbacks.isPickerOpen()))
      return;
    if (popup->isSelectDropdownOpen()) {
      popup->closeSelectDropdown();
      return;
    }
    float left = 0.0F, top = 0.0F, right = 0.0F, bottom = 0.0F;
    Node::transformedBounds(state.saveOptions->parent(), left, top, right, bottom);
    const auto revision = m_inputRevision;
    popup->openSelectDropdown(
        {.anchorX = static_cast<std::int32_t>(std::lround(left)),
         .anchorY = static_cast<std::int32_t>(std::lround(top)),
         .anchorWidth = static_cast<std::int32_t>(std::lround(right - left)),
         .anchorHeight = static_cast<std::int32_t>(std::lround(bottom - top)),
         .menuWidth = right - left,
         .maxMenuWidth = Style::menuAutoMaxWidth,
         .fontSize = Style::fontSizeBody,
         .options =
             {"Create new manifest…",
              "Add to existing manifest…",
              "Add to existing manifest (All Files)…"}},
        {.onSelect = [this, alive = std::weak_ptr<bool>(m_alive), revision](std::size_t index) {
          const auto locked = alive.lock();
          if (locked
              && *locked
              && m_dialog
              && !m_dialogHost.closeQueued()
              && revision == m_inputRevision)
            chooseOutputManifest(
                index == 0 ? checksum::ManifestWrite::Create : checksum::ManifestWrite::Update,
                index == 2
            );
        }}
    );
  }

  void ChecksumDialogController::chooseOutputManifest(checksum::ManifestWrite mode, bool allFiles) {
    auto& state = *m_dialog;
    if (!state.canSave || state.job)
      return;
    const bool create = mode == checksum::ManifestWrite::Create;
    const auto extension = checksum::sidecarExtension(state.algorithm);
    FileDialogOptions options{
        .mode = create ? FileDialogMode::Save : FileDialogMode::Open,
        .startDirectory = state.target.parent_path(),
        .title = create ? "Create New Checksum Manifest" : "Add to Existing Checksum Manifest",
    };
    if (create) {
      options.defaultFilename = "checksums" + std::string(extension);
    } else if (!allFiles) {
      options.extensions.emplace_back(extension);
      if (state.algorithm == checksum::Algorithm::Blake3)
        options.extensions.emplace_back(".b3");
      if (state.algorithm == checksum::Algorithm::Xxh3_128)
        options.extensions.emplace_back(".xxh128");
    }
    const auto revision = ++m_inputRevision;
    if (!FileDialog::open(
            std::move(options),
            [this, alive = std::weak_ptr<bool>(m_alive), revision, mode](auto path) {
              const auto locked = alive.lock();
              if (locked
                  && *locked
                  && m_dialog
                  && !m_dialogHost.closeQueued()
                  && revision == m_inputRevision
                  && path)
                save(*path, mode);
            }
        )) {
      setStatus(DialogState::StatusTone::Error, "Could not open the manifest picker.");
      m_dialogHost.requestLayout();
    }
  }

  void ChecksumDialogController::save(
      const std::filesystem::path& destination,
      checksum::ManifestWrite mode
  ) {
    auto& state = *m_dialog;
    if (!state.canSave || state.job || m_dialogHost.closeQueued())
      return;
    ++m_inputRevision;
    auto job = std::make_shared<ChecksumJob>();
    job->target = state.target;
    job->manifest = destination;
    job->algorithm = state.algorithm;
    job->expected = state.calculated->value();
    job->manifestWrite = mode;
    state.job = job;
    setStatus(DialogState::StatusTone::Neutral, "Saving checksum…");
    updateControls();

    GTask* task = g_task_new(
        nullptr,
        job->cancel.get(),
        [](GObject*, GAsyncResult* result, gpointer) {
          auto* completed = G_TASK(result);
          const auto& request = *static_cast<Request*>(g_task_get_task_data(completed));
          GError* rawError = nullptr;
          const bool saved = g_task_propagate_boolean(completed, &rawError);
          const std::unique_ptr<GError, decltype(&g_error_free)> error(rawError, g_error_free);
          if (!request.isCurrent())
            return;
          auto* owner = request.owner;
          auto& dialog = *owner->m_dialog;
          dialog.job.reset();
          if (saved) {
            if (dialog.manifest.empty() && dialog.expectedSource != ExpectedSource::User) {
              dialog.expectedInput->setValue(request.job->expected);
              dialog.expectedSource = ExpectedSource::Export;
              dialog.expectedAlgorithmKnown = true;
            }
            owner->setStatus(
                DialogState::StatusTone::Success,
                request.job->manifestWrite == checksum::ManifestWrite::Sidecar
                    ? "Checksum saved."
                    : "Checksum manifest saved."
            );
          } else if (g_error_matches(error.get(), G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
            owner->setStatus(DialogState::StatusTone::Neutral, "Cancelled.");
          } else {
            owner->setStatus(
                DialogState::StatusTone::Error,
                error ? error->message : "Could not save checksum."
            );
          }
          owner->updateControls();
        },
        nullptr
    );
    g_task_set_task_data(task, new Request{this, m_alive, job}, [](gpointer data) {
      delete static_cast<Request*>(data);
    });
    g_task_run_in_thread(task, [](GTask* worker, gpointer, gpointer data, GCancellable* cancel) {
      const auto& work = *static_cast<const Request*>(data)->job;
      GError* error = nullptr;
      if (checksum::saveManifest(
              work.manifest,
              work.target,
              work.algorithm,
              work.expected,
              work.manifestWrite,
              cancel,
              &error
          ))
        g_task_return_boolean(worker, true);
      else
        g_task_return_error(worker, error);
    });
    g_object_unref(task);
  }

  void ChecksumDialogController::resetResult() {
    auto& dialog = *m_dialog;
    dialog.canSave = false;
    dialog.calculated->setValue("");
    dialog.copyFeedbackTimer.stop();
    dialog.copy->setText("Copy");
    dialog.expectedInput->setInvalid(false);
    dialog.progress->setProgress(0.0F);
    setStatus(DialogState::StatusTone::Neutral, {});
  }

  void ChecksumDialogController::updateControls() {
    auto& dialog = *m_dialog;
    const bool busy = dialog.job != nullptr;
    const auto* const selected = std::ranges::find(checksum::manualAlgorithms, dialog.algorithm);
    const auto index =
        static_cast<std::size_t>(std::distance(std::begin(checksum::manualAlgorithms), selected));
    dialog.algorithmSelect->setSelectedIndexSilently(index);
    dialog.algorithmSelect->setEnabled(!busy);
    const std::string_view description = checksum::label(dialog.algorithm);
    const bool showDescription = description != checksum::name(dialog.algorithm);
    dialog.algorithmDescription->setText(showDescription ? description : std::string_view{});
    dialog.algorithmDescription->setVisible(showDescription);
    std::string hint;
    if (!dialog.expectedAlgorithmKnown) {
      const auto inputHash = checksum::normalizeHash(dialog.expectedInput->value());
      if (checksum::validHash(inputHash, checksum::Algorithm::Sha256))
        hint = "This digest could be SHA-256 or BLAKE3. Check the selected algorithm.";
      else if (checksum::validHash(inputHash, checksum::Algorithm::Md5))
        hint = "This digest could be MD5 or XXH3-128. Check the selected algorithm.";
    }
    if (!dialog.manifest.empty()) {
      const std::unique_ptr<char, decltype(&g_free)> filename(
          g_filename_display_basename(dialog.manifest.c_str()),
          g_free
      );
      if (!hint.empty())
        hint += '\n';
      hint += filename.get();
    }
    dialog.verificationHint->setText(hint);
    dialog.verificationHint->setVisible(!hint.empty());
    dialog.expectedInput->setEnabled(!busy);
    dialog.browse->setEnabled(!busy);
    dialog.paste->setEnabled(!busy);
    dialog.calculate->setEnabled(!busy);
    dialog.verify->setEnabled(!busy);
    const bool hasResult = !dialog.calculated->value().empty();
    dialog.progress->setVisible(busy || hasResult);
    const bool copyEnabled = !busy && hasResult;
    JoinedActionRow::setActionAvailability(
        *dialog.copy,
        copyEnabled ? JoinedActionRow::Availability::Enabled : JoinedActionRow::Availability::Hidden
    );
    const bool saveEnabled = !busy && dialog.canSave;
    JoinedActionRow::setActionAvailability(
        *dialog.save,
        saveEnabled ? JoinedActionRow::Availability::Enabled : JoinedActionRow::Availability::Hidden
    );
    dialog.close->setTooltip(busy ? "Cancel checksum" : "Close Checksum");
    dialog.close->setEnabled(!busy || !g_cancellable_is_cancelled(dialog.job->cancel.get()));
    m_dialogHost.requestLayout();
  }

  void ChecksumDialogController::start(Operation operation) {
    auto& dialog = *m_dialog;
    const bool readManifest = operation == Operation::ReadManifest;
    const bool pickerOpen = m_callbacks.isPickerOpen && m_callbacks.isPickerOpen();
    if (dialog.job || m_dialogHost.closeQueued() || (pickerOpen && !readManifest))
      return;
    ++m_inputRevision;
    resetResult();
    auto job = std::make_shared<ChecksumJob>();
    job->target = dialog.target;
    job->algorithm = dialog.algorithm;
    job->operation = operation;
    if (!readManifest)
      job->database = checksum::savedChecksumsPath();
    if (operation != Operation::Calculate)
      job->manifest = dialog.manifest;
    if (!job->manifest.empty())
      dialog.expectedInput->setValue("");
    if (operation == Operation::Verify && job->manifest.empty()) {
      job->expected = checksum::normalizeHash(dialog.expectedInput->value());
      job->readDatabase =
          job->expected.empty() || dialog.expectedSource == ExpectedSource::Database;
      if (!job->readDatabase && !checksum::validHash(job->expected, job->algorithm)) {
        dialog.expectedInput->setInvalid(true);
        m_dialogHost.setFocus(dialog.expectedInput->inputArea());
        setStatus(
            DialogState::StatusTone::Error,
            std::string("Enter a valid ")
                + checksum::name(job->algorithm)
                + " hexadecimal hash or choose a manifest."
        );
        updateControls();
        return;
      }
    }

    if (!readManifest && dialog.protectedChecksum) {
      job->protectedOperation = dialog.protectedChecksum(job->algorithm);
      if (!job->protectedOperation) {
        setStatus(DialogState::StatusTone::Error, "The originating Administrator session ended.");
        updateControls();
        return;
      }
    }
    dialog.job = job;
    setStatus(
        DialogState::StatusTone::Neutral,
        job->manifest.empty() ? "Calculating… 0%" : "Reading manifest…"
    );
    updateControls();
    if (!readManifest) {
      dialog.progressTimer.startRepeating(std::chrono::milliseconds(100), [this, job] {
        if (!m_dialog
            || m_dialogHost.closeQueued()
            || g_cancellable_is_cancelled(job->cancel.get()))
          return;
        const int percent = job->percent.load(std::memory_order_relaxed);
        if (percent >= 0) {
          auto& state = *m_dialog;
          state.progress->setProgress(static_cast<float>(percent) / 100.0F);
          setStatus(
              DialogState::StatusTone::Neutral,
              "Calculating… " + std::to_string(percent) + "%"
          );
          m_dialogHost.requestLayout();
        }
      });
    }
    GTask* task = g_task_new(
        nullptr,
        job->cancel.get(),
        [](GObject*, GAsyncResult* result, gpointer) {
          auto* completed = G_TASK(result);
          const auto& request = *static_cast<const Request*>(g_task_get_task_data(completed));
          GError* rawError = nullptr;
          const bool ok = g_task_propagate_boolean(completed, &rawError);
          const std::unique_ptr<GError, decltype(&g_error_free)> error(rawError, g_error_free);
          auto* owner = request.owner;
          if (!request.isCurrent())
            return;
          auto& state = *owner->m_dialog;
          state.progressTimer.stop();
          state.job.reset();
          if (ok && request.job->operation == Operation::ReadManifest) {
            state.expectedInput->setValue(request.job->expected);
            owner->setStatus(DialogState::StatusTone::Neutral, {});
          } else if (ok) {
            state.progress->setProgress(1.0F);
            state.calculated->setValue(request.job->result.hash);
            if (request.job->operation == Operation::Verify) {
              if (!request.job->manifest.empty() || request.job->readDatabase)
                state.expectedInput->setValue(request.job->expected);
              if (request.job->readDatabase) {
                state.expectedSource = ExpectedSource::Database;
                state.expectedAlgorithmKnown = true;
              }
              const bool match = checksum::compare(request.job->result.hash, request.job->expected)
                  == checksum::Comparison::Match;
              owner->setStatus(
                  match ? DialogState::StatusTone::Success : DialogState::StatusTone::Mismatch,
                  match ? "Checksums match" : "Checksums do not match"
              );
            } else {
              state.canSave = true;
              if (request.job->persistenceError.empty()) {
                if (state.manifest.empty()
                    && (state.expectedInput->value().empty()
                        || state.expectedSource == ExpectedSource::Database
                        || state.expectedSource == ExpectedSource::Export)) {
                  state.expectedInput->setValue(request.job->result.hash);
                  state.expectedSource = ExpectedSource::Database;
                  state.expectedAlgorithmKnown = true;
                }
                owner->setStatus(DialogState::StatusTone::Success, "Checksum calculated.");
              } else {
                owner->setStatus(
                    DialogState::StatusTone::Error,
                    "Checksum calculated, but could not save it to the database. "
                        + request.job->persistenceError
                );
              }
            }
          } else if (g_error_matches(error.get(), G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
            state.progress->setProgress(0.0F);
            owner->setStatus(DialogState::StatusTone::Neutral, "Cancelled.");
          } else {
            state.progress->setProgress(0.0F);
            if (request.job->readDatabase
                && g_error_matches(error.get(), G_IO_ERROR, G_IO_ERROR_NOT_FOUND)) {
              state.expectedInput->setValue(request.job->expected);
              state.expectedSource =
                  request.job->expected.empty() ? ExpectedSource::None : ExpectedSource::Database;
              state.expectedAlgorithmKnown = !request.job->expected.empty();
            }
            owner->setStatus(
                DialogState::StatusTone::Error,
                error ? error->message : "Checksum operation failed."
            );
          }
          owner->updateControls();
        },
        nullptr
    );
    g_task_set_task_data(task, new Request{this, m_alive, job}, [](gpointer data) {
      delete static_cast<Request*>(data);
    });
    if (operation == Operation::Calculate)
      g_task_set_check_cancellable(task, false);
    g_task_run_in_thread(task, [](GTask* worker, gpointer, gpointer data, GCancellable* cancel) {
      auto& work = *static_cast<const Request*>(data)->job;
      GError* error = nullptr;
      if (work.readDatabase) {
        if (checksum::readSavedChecksum(
                work.database,
                work.target,
                work.algorithm,
                cancel,
                work.expected,
                &error
            )
            && work.expected.empty()) {
          g_set_error_literal(
              &error,
              G_IO_ERROR,
              G_IO_ERROR_NOT_FOUND,
              "There is no saved checksum for this path and algorithm. Paste a hash or choose a "
              "manifest to verify."
          );
        }
        if (error) {
          if (work.protectedOperation && work.protectedOperation->cancel)
            (void)work.protectedOperation->cancel();
          g_task_return_error(worker, error);
          return;
        }
      }
      if (!work.manifest.empty()
          && !checksum::loadExpected(
              work.manifest,
              work.target,
              work.algorithm,
              cancel,
              work.expected,
              &error
          )) {
        if (work.protectedOperation && work.protectedOperation->cancel)
          (void)work.protectedOperation->cancel();
        g_task_return_error(worker, error);
        return;
      }
      if (work.operation == Operation::ReadManifest) {
        g_task_return_boolean(worker, true);
        return;
      }
      const auto progress = [&work](std::uint64_t bytes, std::uint64_t total) {
        const int percent = total == 0
            ? 100
            : static_cast<int>(100.0 * (static_cast<double>(bytes) / static_cast<double>(total)));
        work.percent.store(percent, std::memory_order_relaxed);
      };
      const auto complete = [&] {
        if (work.operation == Operation::Calculate) {
          GError* rawError = nullptr;
          if (!checksum::storeChecksum(
                  work.database,
                  work.target,
                  work.algorithm,
                  work.result.hash,
                  cancel,
                  &rawError
              )) {
            std::unique_ptr<GError, decltype(&g_error_free)> storeError(rawError, g_error_free);
            if (g_error_matches(storeError.get(), G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
              g_task_return_error(worker, storeError.release());
              return;
            }
            work.persistenceError = storeError->message;
          }
        }
        g_task_return_boolean(worker, true);
      };
      if (work.protectedOperation) {
        while (true) {
          for (auto& frame : work.protectedOperation->waitForFrames()) {
            if (frame.kind == AdminServerFrameKind::OpProgress) {
              progress(frame.completedBytes, frame.totalBytes);
            } else if (frame.kind == AdminServerFrameKind::OpResult) {
              if (frame.status == AdminStatusCode::Ok
                  && checksum::validHash(frame.customDescription, work.algorithm)) {
                work.result.hash = std::move(frame.customDescription);
                complete();
              } else {
                g_task_return_new_error(
                    worker,
                    G_IO_ERROR,
                    frame.status == AdminStatusCode::Cancelled ? G_IO_ERROR_CANCELLED
                                                               : G_IO_ERROR_FAILED,
                    "%s",
                    frame.detail.empty() ? "Protected checksum failed." : frame.detail.c_str()
                );
              }
              return;
            }
          }
        }
      }
      if (checksum::calculate(work.target, work.algorithm, cancel, work.result, &error, progress))
        complete();
      else
        g_task_return_error(worker, error);
    });
    g_object_unref(task);
  }

  void ChecksumDialogController::stop() {
    auto& dialog = *m_dialog;
    g_cancellable_cancel(dialog.job->cancel.get());
    if (dialog.job->protectedOperation && dialog.job->protectedOperation->cancel)
      (void)dialog.job->protectedOperation->cancel();
    setStatus(DialogState::StatusTone::Neutral, "Cancelling…");
    updateControls();
  }

  void ChecksumDialogController::dismiss() {
    if (!m_dialog)
      return;
    ++m_inputRevision;
    if (m_dialog->job) {
      g_cancellable_cancel(m_dialog->job->cancel.get());
      if (m_dialog->job->protectedOperation && m_dialog->job->protectedOperation->cancel)
        (void)m_dialog->job->protectedOperation->cancel();
    }
    m_dialog.reset();
    if (m_callbacks.closePicker)
      m_callbacks.closePicker();
  }

} // namespace filemanager
