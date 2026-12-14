#pragma once

#include "filemanager/directory/directory_session.h"
#include "ui/controls/flex.h"

#include <functional>
#include <optional>
#include <vector>

class ActionReveal;
class Button;
class Input;
class InputArea;

namespace filemanager {

  enum class AddressBarStyle : std::uint8_t;
  class AddressBarPathline;
  class AddressBarSegments;

  struct AddressBarCrumb {
    std::string label;
    BrowserLocation target;
    std::string_view glyph;
    bool iconOnly = false;
    bool listChildren = false;

    bool operator==(const AddressBarCrumb&) const = default;
  };

  [[nodiscard]] std::vector<AddressBarCrumb> addressBarCrumbs(const DirectorySession& session);

  // A separator's index is that of its parent crumb. The overflow trigger has no index.
  class AddressBar final : public Flex {
  public:
    struct Actions {
      std::function<void(const BrowserLocation&)> navigate;
      std::function<void()> edit;
      // Pointer activation carries the press serial. Keyboard activation uses the current key
      // serial.
      std::function<void(std::optional<std::size_t>, std::optional<std::uint32_t>)> openMenu;
    };

    explicit AddressBar(Actions actions = {});

    [[nodiscard]] Input& editor() const { return *m_editor; }
    [[nodiscard]] bool showingPath() const { return m_showPath; }
    [[nodiscard]] AddressBarStyle style() const { return m_style; }
    void showPath(bool visible);
    void setStyle(AddressBarStyle style);
    void setCrumbs(std::vector<AddressBarCrumb> crumbs);
    [[nodiscard]] const auto& crumbs() const { return m_crumbs; }
    [[nodiscard]] std::size_t hiddenAncestors() const { return m_hiddenAncestors; }
    [[nodiscard]] const Button* menuTrigger(std::optional<std::size_t> parent) const;

  private:
    struct Controls {
      Button* label = nullptr;
      Button* separator = nullptr;
    };

    struct Trail {
      ActionReveal* reveal;
      Node* content;
      AddressBarSegments* segments = nullptr;
      AddressBarPathline* pathline = nullptr;
      std::size_t first;
      std::size_t hiddenAncestors;
      bool entering;
    };

    void doArrange(Renderer& renderer, const LayoutRect& rect) override;
    void syncPresentation();
    void appendCrumb(std::size_t index);
    Button* addSeparator(std::size_t index);
    void startTrail(std::size_t first, bool entering);
    void finishTrail();
    Button* addMenuButton(
        std::string_view glyph,
        const std::string& tooltip,
        std::optional<std::size_t> parent
    );

    Actions m_actions;
    AddressBarStyle m_style;
    AddressBarSegments* m_segments = nullptr;
    AddressBarPathline* m_pathline = nullptr;
    Input* m_editor = nullptr;
    InputArea* m_editArea = nullptr;
    Button* m_overflow = nullptr;
    std::vector<AddressBarCrumb> m_crumbs;
    std::vector<Controls> m_controls;
    std::optional<Trail> m_trail;
    std::size_t m_hiddenAncestors = 0;
    bool m_showPath = false;
  };

} // namespace filemanager
