#pragma once

#include "filemanager/interaction/pattern_selection.h"
#include "render/animation/animation_manager.h"

#include <functional>

class StandardToggle;
class Flex;
class Input;
class InputArea;
class Select;

namespace filemanager {

  class PatternSelectionBar {
  public:
    struct Callbacks {
      std::function<void(PatternSelection::Options)> edit;
      std::function<void()> close;
      std::function<void()> layout;
    };

    PatternSelectionBar(AnimationManager& animations, Callbacks callbacks);
    void attach(Flex& statusBar);
    void detach();
    void sync(const PatternSelection& pattern, bool animate = true);
    [[nodiscard]] InputArea* inputArea() const;

    [[nodiscard]] bool ownsFocus(const InputArea* area) const;

  private:
    void edit();
    void setHeight(float height);

    AnimationManager& m_animations;
    Callbacks m_callbacks;
    AnimationManager::Id m_animation = 0;
    Flex* m_clip = nullptr;
    Input* m_input = nullptr;
    Select* m_syntax = nullptr;
    Select* m_mode = nullptr;
    StandardToggle* m_caseSensitive = nullptr;
    float m_height = 0.0F;
    bool m_open = false;
  };

} // namespace filemanager
