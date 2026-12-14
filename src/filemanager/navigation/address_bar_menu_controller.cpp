#include "filemanager/navigation/address_bar_menu_controller.h"

#include "core/files/display_text.h"
#include "filemanager/directory/file_sort.h"
#include "filemanager/navigation/file_breadcrumbs.h"
#include "ui/controls/button.h"
#include "ui/controls/context_menu_popup.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace filemanager {

  ContextMenuPopupRequest addressBarMenuRequest(
      std::vector<ContextMenuControlEntry> entries,
      const Node& trigger,
      std::uint32_t serial,
      float surfaceWidth
  ) {
    float left{}, top{}, right{}, bottom{};
    Node::transformedBounds(&trigger, left, top, right, bottom);
    return {
        .entries = std::move(entries),
        .maxMenuWidth = surfaceWidth,
        .maxVisible = 12,
        .anchor =
            {static_cast<std::int32_t>(std::lround(left)),
             static_cast<std::int32_t>(std::lround(top)),
             static_cast<std::int32_t>(std::lround(right - left)),
             static_cast<std::int32_t>(std::lround(bottom - top))},
        .inputSerial = serial,
        .fitAvailableHeight = true,
    };
  }

  struct AddressBarMenuController::Request {
    std::function<void()> cancel;
    bool active = true;
    bool completed = false;
  };

  AddressBarMenuController::AddressBarMenuController(Callbacks callbacks)
      : m_callbacks(std::move(callbacks)) {}

  AddressBarMenuController::~AddressBarMenuController() { invalidate(); }

  void AddressBarMenuController::invalidate() {
    if (const auto request = std::exchange(m_request, {})) {
      request->active = false;
      if (auto cancel = std::exchange(request->cancel, {}))
        cancel();
    }
  }

  void AddressBarMenuController::cancelListing() {
    if (m_request && !m_request->completed)
      invalidate();
  }

  void AddressBarMenuController::close() {
    invalidate();
    m_callbacks.closePopup();
  }

  void AddressBarMenuController::open(
      AddressBar& bar,
      std::optional<std::size_t> parent,
      std::optional<std::uint32_t> pointerSerial
  ) {
    const auto origin = m_callbacks.currentContext();
    if (!origin || !bar.menuTrigger(parent))
      return;
    close();

    using Children = DirectorySession::ChildDirectories;
    const auto& crumbs = bar.crumbs();
    const auto serial = pointerSerial.value_or(origin->inputSerial);
    const bool keyboard = !pointerSerial;
    const auto hiddenAncestors = bar.hiddenAncestors();
    const bool smbShare = parent && !smbServerHost(crumbs[*parent].target.path.native()).empty();
    const auto pending = std::make_shared<Request>();
    m_request = pending;

    auto show = [this,
                 token = std::weak_ptr<Request>(pending),
                 &bar,
                 parent,
                 origin = *origin,
                 serial,
                 keyboard,
                 hiddenAncestors,
                 smbShare](Children children, bool ok) {
      const auto request = token.lock();
      if (!request || !request->active || std::exchange(request->completed, true))
        return;
      request->cancel = {};

      const auto current = m_callbacks.currentContext();
      if (!current
          || !current->canShowPopup
          || current->tab != origin.tab
          || current->location != origin.location
          || current->inputSerial != serial
          || (!parent && hiddenAncestors != bar.hiddenAncestors()))
        return;
      const auto* trigger = bar.menuTrigger(parent);
      if (!trigger)
        return;

      if (parent) {
        std::ranges::sort(children, [](const auto& left, const auto& right) {
          const auto leftKey = fileSortKey(left.label);
          const auto rightKey = fileSortKey(right.label);
          return leftKey != rightKey ? leftKey < rightKey : left.target.path < right.target.path;
        });
      }
      std::vector<ContextMenuControlEntry> rows;
      if (!ok || children.empty()) {
        rows.push_back(
            {.id = -1, .label = ok ? "No folders" : "Could not list folders", .enabled = false}
        );
      } else {
        for (std::size_t i = 0; i < children.size(); ++i) {
          rows.push_back(
              {.id = static_cast<int>(i),
               .label = sanitizeFilenameForDisplay(children[i].label),
               .actionGlyph = "folder"}
          );
        }
      }
      m_callbacks.showPopup(
          std::move(rows),
          *trigger,
          serial,
          keyboard,
          [this, token, origin, smbShare, children = std::move(children)](int id) {
            const auto selectedRequest = token.lock();
            if (!selectedRequest
                || !selectedRequest->active
                || id < 0
                || static_cast<std::size_t>(id) >= children.size())
              return;
            const auto activationContext = m_callbacks.currentContext();
            if (activationContext
                && activationContext->tab == origin.tab
                && activationContext->location == origin.location)
              m_callbacks.navigate(children[static_cast<std::size_t>(id)], smbShare);
          }
      );
    };

    if (parent) {
      auto cancel = m_callbacks.listChildren(crumbs[*parent].target, std::move(show));
      // Archive and some remote listings can complete before returning a cancellation handle.
      if (!pending->completed) {
        if (pending->active)
          pending->cancel = std::move(cancel);
        else if (cancel)
          cancel();
      }
    } else {
      Children ancestors;
      for (std::size_t i = 0; i < hiddenAncestors; ++i)
        ancestors.push_back({crumbs[i].label, crumbs[i].target});
      show(std::move(ancestors), true);
    }
  }

} // namespace filemanager
