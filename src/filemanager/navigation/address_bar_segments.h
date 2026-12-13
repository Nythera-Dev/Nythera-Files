#pragma once

#include "render/scene/custom_draw_node.h"

#include <vector>

namespace filemanager {

  struct AddressBarSegment {
    float x;
    float y;
    float width;
    float height;
    float depth;
    bool notched;
    bool current;

    [[nodiscard]] bool contains(float pointX, float pointY) const;
    bool operator==(const AddressBarSegment&) const = default;
  };

  class AddressBarSegments final : public CustomDrawNode {
  public:
    AddressBarSegments();
    void setSegments(std::vector<AddressBarSegment> segments);
    void draw(RenderBackend& backend, const CustomDrawContext& context) const override;

  private:
    std::vector<AddressBarSegment> m_segments;
  };

} // namespace filemanager
