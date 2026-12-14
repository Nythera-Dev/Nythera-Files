#pragma once

#include "filemanager/navigation/address_bar.h"
#include "filemanager/workspace/tab_id.h"
#include "ui/controls/context_menu.h"

#include <memory>

class Node;
struct ContextMenuPopupRequest;

namespace filemanager {

  [[nodiscard]] ContextMenuPopupRequest addressBarMenuRequest(
      std::vector<ContextMenuControlEntry> entries,
      const Node& trigger,
      std::uint32_t serial,
      float surfaceWidth
  );

  class AddressBarMenuController {
  public:
    struct Context {
      TabId tab;
      BrowserLocation location;
      std::uint32_t inputSerial;
      bool canShowPopup;
    };

    struct Callbacks {
      std::function<std::optional<Context>()> currentContext;
      std::function<
          std::function<void()>(const BrowserLocation&, DirectorySession::ChildDirectoryResult)>
          listChildren;
      std::function<void(
          std::vector<ContextMenuControlEntry>,
          const Node&,
          std::uint32_t,
          bool,
          std::function<void(int)>
      )>
          showPopup;
      std::function<void()> closePopup;
      std::function<void(const DirectorySession::ChildDirectory&, bool smbShare)> navigate;
    };

    explicit AddressBarMenuController(Callbacks callbacks);
    ~AddressBarMenuController();
    AddressBarMenuController(const AddressBarMenuController&) = delete;
    AddressBarMenuController& operator=(const AddressBarMenuController&) = delete;

    void open(
        AddressBar& bar,
        std::optional<std::size_t> parent,
        std::optional<std::uint32_t> pointerSerial
    );
    void cancelListing();
    void close();

  private:
    struct Request;
    void invalidate();

    Callbacks m_callbacks;
    std::shared_ptr<Request> m_request;
  };

} // namespace filemanager
