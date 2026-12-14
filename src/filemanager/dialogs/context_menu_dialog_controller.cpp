#include "filemanager/dialogs/context_menu_dialog_controller.h"

#include "core/deferred_call.h"
#include "cursor-shape-v1-client-protocol.h"
#include "filemanager/config/file_manager_settings.h"
#include "filemanager/dialogs/modal_dialog_host.h"
#include "filemanager/interaction/file_selection_colors.h"
#include "filemanager/ui/standard_toggle.h"
#include "render/scene/input_area.h"
#include "ui/builders.h"
#include "ui/controls/label.h"
#include "ui/controls/scroll_view.h"

#include <algorithm>
#include <cmath>

namespace filemanager {
  namespace {
    struct Editor : std::enable_shared_from_this<Editor> {
      Editor(
          ModalDialogHost& dialog,
          context_menus::Layout initialLayout,
          std::vector<CustomAction> actions
      )
          : host(dialog), layout(std::move(initialLayout)), customActions(std::move(actions)) {}

      void rebuild();
      void scheduleRebuild(bool scrollToBottom = false);
      void move(std::size_t from, std::size_t to);
      std::optional<std::size_t>
      dropIndex(const Button& handle, float x, float y, bool scrollAtEdge);
      void markDestination(std::optional<std::size_t> index);

      ModalDialogHost& host;
      context_menus::Layout layout;
      std::vector<CustomAction> customActions;
      std::vector<Button*> handles;
      ScrollView* scroll = nullptr;
      Label* error = nullptr;
      std::optional<std::size_t> destination;
      bool restored = false;
      bool rebuilding = false;
    };

    void Editor::scheduleRebuild(bool scrollToBottom) {
      rebuilding = true;
      DeferredCall::callLater([weak = weak_from_this(), scrollToBottom] {
        if (const auto editor = weak.lock();
            editor && editor->scroll && !editor->host.closeQueued()) {
          editor->rebuild();
          if (scrollToBottom)
            editor->scroll->requestScrollToBottom();
          editor->host.requestLayout();
        }
      });
    }

    void Editor::move(std::size_t from, std::size_t to) {
      if (from == to || to >= layout.size() || rebuilding)
        return;
      auto row = std::move(layout[from]);
      layout.erase(layout.begin() + static_cast<std::ptrdiff_t>(from));
      layout.insert(layout.begin() + static_cast<std::ptrdiff_t>(to), std::move(row));
      scheduleRebuild();
    }

    std::optional<std::size_t>
    Editor::dropIndex(const Button& handle, float x, float y, bool scrollAtEdge) {
      float sceneX = 0.F;
      float sceneY = 0.F;
      Node::mapToScene(handle.inputArea(), x, y, sceneX, sceneY);
      const auto* viewport = scroll->viewportArea();
      float viewportX = 0.F;
      float viewportY = 0.F;
      if (!Node::mapFromScene(viewport, sceneX, sceneY, viewportX, viewportY)
          || viewportX < 0.F
          || viewportX >= viewport->width()
          || viewportY < 0.F
          || viewportY >= viewport->height())
        return std::nullopt;

      if (scrollAtEdge) {
        constexpr float edge = 24.F;
        const float distanceToBottom = viewport->height() - viewportY;
        if (viewportY < edge)
          scroll->setScrollOffset(scroll->scrollOffset() - (edge - viewportY));
        else if (distanceToBottom < edge)
          scroll->setScrollOffset(scroll->scrollOffset() + (edge - distanceToBottom));
      }

      // Pick the closest visible row centre, including its surrounding gap.
      std::optional<std::size_t> closest;
      float distance = viewport->height();
      for (std::size_t i = 0; i < handles.size(); ++i) {
        const auto* grip = handles[i];
        float gripX = 0.F;
        float gripY = 0.F;
        Node::mapToScene(grip, 0.F, 0.F, gripX, gripY);
        if (gripY + grip->height() <= sceneY - viewportY
            || gripY >= sceneY - viewportY + viewport->height())
          continue;
        const float delta = std::abs(sceneY - (gripY + grip->height() * 0.5F));
        if (delta < distance) {
          closest = i;
          distance = delta;
        }
      }
      return closest;
    }

    void Editor::markDestination(std::optional<std::size_t> index) {
      if (destination == index)
        return;
      if (destination)
        handles[*destination]->setSelected(false);
      destination = index;
      if (destination)
        handles[*destination]->setSelected(true);
    }

    void Editor::rebuild() {
      auto* content = scroll->content();
      markDestination(std::nullopt);
      if (!content->children().empty())
        host.setFocus(nullptr);
      while (!content->children().empty())
        content->removeChild(content->children().back().get());
      handles.assign(layout.size(), nullptr);
      rebuilding = false;
      for (std::size_t i = 0; i < layout.size(); ++i) {
        const auto& entry = layout[i];
        const bool separator = entry.action.empty();
        auto grip = ui::button({
            .out = &handles[i],
            .glyph = "grip-vertical",
            .variant = ButtonVariant::Ghost,
            .tooltip = "Drag to reorder",
            .onPress =
                [this, i](float x, float y, bool pressed) {
                  if (rebuilding)
                    return;
                  if (pressed) {
                    markDestination(i);
                  } else {
                    const auto drop = dropIndex(*handles[i], x, y, false);
                    markDestination(std::nullopt);
                    if (drop)
                      move(i, *drop);
                  }
                },
            .onPointerMotion =
                [this, i](float x, float y) {
                  if (handles[i]->pressed() && !rebuilding)
                    markDestination(dropIndex(*handles[i], x, y, true));
                },
        });
        grip->setSelectedForeground(kFilledPrimarySelectionText);
        grip->setTabStop(false);
        grip->setCursorShape(WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_GRAB);
        grip->inputArea()->setOnCancel([this] { markDestination(std::nullopt); });
        auto row = ui::row(
            {.align = FlexAlign::Center, .gap = Style::spaceXs},
            std::move(grip),
            ui::label({
                .text = separator ? "Separator"
                                  : context_menus::actionLabel(entry.action, customActions),
                .color = colorSpecFromRole(
                    separator ? ColorRole::OnSurfaceVariant : ColorRole::OnSurface
                ),
                .maxLines = 1,
                .flexGrow = 1.F,
            })
        );
        if (separator) {
          row->addChild(
              ui::button({
                  .text = "Remove",
                  .variant = ButtonVariant::Ghost,
                  .onClick =
                      [this, i] {
                        if (rebuilding)
                          return;
                        layout.erase(layout.begin() + static_cast<std::ptrdiff_t>(i));
                        scheduleRebuild();
                      },
                  .configure = &Button::useForegroundHover,
              })
          );
        } else {
          row->addChild(makeStandardToggle({
              .checked = entry.shown,
              .size = StandardToggleSize::Compact,
              .onChange = [this, i](bool shown) {
                if (!rebuilding)
                  layout[i].shown = shown;
              },
          }));
        }
        row->addChild(
            ui::button({
                .glyph = "chevron-up",
                .enabled = i > 0,
                .variant = ButtonVariant::Ghost,
                .tooltip = "Move up",
                .onClick = [this, i] { move(i, i - 1); },
                .configure = &Button::useForegroundHover,
            })
        );
        row->addChild(
            ui::button({
                .glyph = "chevron-down",
                .enabled = i + 1 < layout.size(),
                .variant = ButtonVariant::Ghost,
                .tooltip = "Move down",
                .onClick = [this, i] { move(i, i + 1); },
                .configure = &Button::useForegroundHover,
            })
        );
        content->addChild(std::move(row));
      }
    }
  } // namespace

  ContextMenuDialogController::ContextMenuDialogController(
      ModalDialogHost& host,
      FileManagerSettings& settings
  )
      : m_host(host), m_settings(settings) {}

  void ContextMenuDialogController::edit(
      ToplevelSurface* parent,
      context_menus::Menu menu,
      IntegrationDialogController::Save save
  ) {
    if (m_host.isOpen())
      return;
    const auto original = m_settings.contextMenuLayout(menu);
    auto customActions = m_settings.customActions();
    const auto defaults = context_menus::defaults(menu, customActions);
    const auto baseline = context_menus::editableLayout(original, defaults);
    const auto editor = std::make_shared<Editor>(m_host, baseline, std::move(customActions));
    m_host.showDialog(
        std::string(context_menus::info(menu).label) + " Context Menu",
        "Drag rows to reorder them. Turn actions off to hide them.",
        {{"Cancel", 0, DialogChoiceStyle::Cancel}, {"Save", 1, DialogChoiceStyle::Primary}},
        {},
        parent,
        ModalDialogHost::CustomContent{
            .buildFields =
                [editor, defaults](Flex& root, float) {
                  root.addChild(
                      ui::row(
                          {.align = FlexAlign::Center, .gap = Style::spaceSm},
                          ui::button({
                              .text = "Add Separator",
                              .variant = ButtonVariant::Outline,
                              .onClick =
                                  [editor] {
                                    if (editor->rebuilding)
                                      return;
                                    editor->layout.emplace_back();
                                    editor->scheduleRebuild(true);
                                  },
                          }),
                          ui::button({
                              .text = "Restore Defaults",
                              .variant = ButtonVariant::Ghost,
                              .onClick =
                                  [editor, defaults] {
                                    editor->restored = true;
                                    editor->layout = defaults;
                                    editor->scheduleRebuild();
                                    editor->scroll->requestScrollToOffset(0.F);
                                  },
                              .configure = &Button::useForegroundHover,
                          })
                      )
                  );
                  auto scroll = std::make_unique<ScrollView>();
                  scroll->setFlexGrow(1.F);
                  scroll->setCardStyle();
                  scroll->content()->setGap(Style::spaceXs);
                  scroll->content()->setAlign(FlexAlign::Stretch);
                  editor->scroll = scroll.get();
                  root.addChild(std::move(scroll));
                  root.addChild(ui::label({.out = &editor->error, .maxLines = 3}));
                  editor->rebuild();
                },
            .interceptResponse =
                [this, editor, menu, original, baseline, defaults, save = std::move(save)](
                    int response
                ) {
                  if (response != 1 || (editor->layout == baseline && !editor->restored))
                    return false;
                  if (m_settings.contextMenuLayout(menu) != original) {
                    editor->error->setText(
                        "This menu changed while you were editing. Reopen it to edit the current "
                        "layout."
                    );
                  } else if (save([&](FileManagerSettings& settings) {
                               return editor->layout == defaults
                                   ? settings.resetContextMenuLayout(menu)
                                   : settings.saveContextMenuLayout(menu, editor->layout);
                             })) {
                    return false;
                  } else {
                    editor->error->setText(m_settings.lastSaveError());
                  }
                  m_host.requestLayout();
                  return true;
                },
            .onDismiss = [editor] { editor->scroll = nullptr; },
            .fillContent = true,
            .usePreferredInitialHeight = true,
            .hoverTooltips = true,
            .rememberSize = false,
            .preferredWidth = 610,
            .preferredHeight = 610,
            .minWidth = 470,
            .minHeight = 370,
        }
    );
  }
} // namespace filemanager
