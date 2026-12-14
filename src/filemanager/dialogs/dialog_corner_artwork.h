#pragma once

#include "ui/controls/flex.h"
#include "ui/dialogs/dialog_background_artwork.h"

#include <memory>

namespace filemanager {
  class DialogCornerArtwork {
  public:
    void attach(Flex& root) {
      auto top =
          std::make_unique<DialogBackgroundArtwork>("top-left-diagonals.svg", 126.0F, 78.27F);
      m_top = top.get();
      root.addChild(std::move(top));
      auto bottom =
          std::make_unique<DialogBackgroundArtwork>("bottom-right-contour.svg", 78.0F, 46.0F);
      m_bottom = bottom.get();
      root.addChild(std::move(bottom));
    }

    void layout(Renderer& renderer, const Flex& root, float footerTop) {
      m_top->setPosition(2.0F, 2.0F);
      m_top->load(renderer);
      const float x = root.width() - m_bottom->width() - 7.0F;
      const float y = footerTop - m_bottom->height() - 5.0F;
      m_bottom->setVisible(x >= 2.0F && y >= 2.0F);
      m_bottom->setPosition(x, y);
      if (m_bottom->visible())
        m_bottom->load(renderer);
    }

  private:
    DialogBackgroundArtwork* m_top = nullptr;
    DialogBackgroundArtwork* m_bottom = nullptr;
  };
} // namespace filemanager
