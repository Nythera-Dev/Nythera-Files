#include "filemanager/dialogs/progress_window.h"

#include "config/appearance.h"
#include "core/files/display_text.h"
#include "filemanager/config/file_manager_settings.h"
#include "filemanager/operations/file_operation_manager.h"
#include "render/render_context.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/label.h"
#include "ui/palette.h"
#include "ui/style.h"
#include "ui/typography.h"
#include "wayland/wayland_connection.h"

#include <algorithm>
#include <filesystem>
#include <gio/gio.h>
#include <sstream>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace filemanager {

  namespace {

    std::string progressSummary(const std::vector<FileOperationManager::Operation>& operations) {
      std::ostringstream summary;
      std::size_t active = 0;
      for (const auto& operation : operations)
        active += operation.finished ? 0U : 1U;
      summary << active << (active == 1 ? " active operation" : " active operations");
      std::size_t shown = 0;
      for (const auto& operation : operations) {
        if (operation.finished)
          continue;
        if (shown == 4) {
          summary << "\n…and " << (active - shown) << " more active operations";
          break;
        }
        const auto name = std::filesystem::path(
                              operation.source.empty() ? operation.destination : operation.source
        )
                              .filename()
                              .string();
        const auto displayName =
            name.empty() ? std::string("Working") : sanitizeFilenameForDisplay(name);
        summary << "\n" << displayName << " — " << operation.status;
        if (operation.fraction > 0.0)
          summary << " (" << static_cast<int>(operation.fraction * 100.0) << "%)";
        ++shown;
      }
      return summary.str();
    }
  } // namespace

  ProgressWindow::ProgressWindow(
      WaylandConnection& wayland,
      RenderContext& renderContext,
      const FileManagerSettings& settings,
      FileOperationManager& operations,
      std::function<void(ToplevelSurface*)> onRequestQuit
  )
      : m_wayland(wayland),
        m_settings(settings),
        m_operations(operations),
        m_onRequestQuit(std::move(onRequestQuit)),
        m_window(
            wayland,
            renderContext,
            ui::DetachedWindowConfig{
                .title = "Nythera Files — Operations",
                .appId = "dev.nythera.FileManager.Progress",
                .initialSize = {560, 340},
                .minimumSize = {480, 260},
                .maximumSize = ui::WindowSize{640, 440},
                .resizable = false,
                .maximizable = false,
                .applyFrameSurface = true,
                .transparencyMode = settings.transparencyMode(),
                .padding = 16.0F,
                .gap = 8.0F,
                .borderColor = colorSpecFromRole(
                    ColorRole::Primary,
                    0.55F /* palette-alpha-exception: The progress dialog uses a muted accent rim
                             over its glass backdrop. No palette role matches this blend. */
                ),
                .borderWidth = Style::borderWidth,
                .onClose =
                    [this] {
                      struct ProgressCloseRequest {
                        ProgressWindow* self;
                        std::weak_ptr<bool> alive;
                      };
                      g_idle_add(
                          [](gpointer context) -> gboolean {
                            std::unique_ptr<ProgressCloseRequest> request(
                                static_cast<ProgressCloseRequest*>(context)
                            );
                            if (const auto locked = request->alive.lock(); locked && *locked) {
                              request->self->close();
                              request->self->sync(
                                  request->self->m_lastParent,
                                  request->self->m_backgroundConflictPending
                              );
                            }
                            return G_SOURCE_REMOVE;
                          },
                          new ProgressCloseRequest{this, m_alive}
                      );
                    },
                .onRefresh =
                    [this](Renderer*) {
                      if (m_label != nullptr) {
                        m_label->setText(progressSummary(m_operations.operations()));
                      }
                    },
                .beforeKeyEvent =
                    [this](const KeyboardEvent& event) {
                      if (event.pressed
                          && !event.repeat
                          && event.modifiers == 0U
                          && (event.sym == XKB_KEY_Escape || event.sym == XKB_KEY_Delete)) {
                        m_wayland.stopKeyRepeat();
                        for (const auto& operation : m_operations.operations()) {
                          if (!operation.finished) {
                            m_operations.cancel(operation.id);
                          }
                        }
                        return true;
                      }
                      return false;
                    },
            }
        ) {}

  ProgressWindow::~ProgressWindow() {
    *m_alive = false;
    close();
  }

  void ProgressWindow::close() {
    m_window.shutdown();
    m_root.reset();
    m_heading = nullptr;
    m_label = nullptr;
    m_cancelButton = nullptr;
  }

  void ProgressWindow::buildContent() {
    m_root = std::make_unique<Flex>();
    m_root->setDirection(FlexDirection::Vertical);
    m_root->setAlign(FlexAlign::Stretch);

    auto heading = std::make_unique<Label>();
    heading->setText("FILE OPERATIONS");
    applyTypography(*heading, TypographyRole::PageHeading);
    heading->setColor(colorSpecFromRole(ColorRole::Primary));
    heading->setHitTestVisible(false);
    m_heading = m_root->addChild(std::move(heading));

    auto label = std::make_unique<Label>();
    applyTypography(*label, TypographyRole::SupportingText);
    label->setText(progressSummary(m_operations.operations()));
    label->setMaxWidth(600.0F);
    label->setMaxLines(12);
    label->setFlexGrow(1.0F);
    m_label = label.get();
    m_root->addChild(std::move(label));

    auto cancel = std::make_unique<Button>();
    cancel->setText("Cancel active operations");
    cancel->setVariant(ButtonVariant::Outline);
    cancel->setOnClick([this] {
      for (const auto& operation : m_operations.operations()) {
        if (!operation.finished) {
          m_operations.cancel(operation.id);
        }
      }
    });
    m_cancelButton = cancel.get();
    m_root->addChild(std::move(cancel));

    auto quit = std::make_unique<Button>();
    quit->setText("Quit and stop operations…");
    quit->setVariant(ButtonVariant::Ghost);
    quit->useForegroundHover();
    quit->setOnClick([this] {
      if (m_onRequestQuit) {
        m_onRequestQuit(m_window.surface());
      }
    });
    m_root->addChild(std::move(quit));
  }

  void ProgressWindow::sync(ToplevelSurface* parent, bool backgroundConflictPending) {
    m_lastParent = parent;
    m_backgroundConflictPending = backgroundConflictPending;
    if (!m_wayland.isConnected()) {
      return;
    }
    const bool visibleJob =
        std::ranges::any_of(m_operations.operations(), [](const auto& operation) {
          return !operation.finished && operation.progressRevealed;
        });
    const bool needFallback =
        visibleJob && (!m_operations.hasJobService() || backgroundConflictPending);
    if (!needFallback) {
      close();
      return;
    }
    m_window.setTransparencyMode(m_settings.transparencyMode());
    if (m_window.isOpen()) {
      if (m_label != nullptr) {
        m_label->setText(progressSummary(m_operations.operations()));
      }
      m_window.requestLayout();
      return;
    }
    m_window.setParent(parent);
    buildContent();
    if (!m_window.show(m_root.get())) {
      m_root.reset();
      m_heading = nullptr;
      m_label = nullptr;
      m_cancelButton = nullptr;
      return;
    }
    m_window.setHeaderNode(m_heading);
    if (m_cancelButton != nullptr) {
      m_window.input().setFocus(m_cancelButton->inputArea());
    }
  }

  void ProgressWindow::handlePointer(const PointerEvent& event) {
    (void)m_window.onPointerEvent(event);
  }

  void ProgressWindow::handleKeyboard(const KeyboardEvent& event) {
    (void)m_window.onKeyboardEvent(event);
  }

} // namespace filemanager
