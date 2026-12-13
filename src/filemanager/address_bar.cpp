#include "filemanager/address_bar.h"

#include "core/files/display_text.h"
#include "filemanager/address_bar_segments.h"
#include "filemanager/file_breadcrumbs.h"
#include "filemanager/file_manager_settings.h"
#include "filemanager/file_selection_colors.h"
#include "filemanager/files_window_chrome.h"
#include "render/scene/glyph_node.h"
#include "render/scene/input_area.h"
#include "ui/controls/box.h"
#include "ui/controls/button.h"
#include "ui/controls/glyph.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <span>

namespace filemanager {
  namespace {
    constexpr float kContentGap = 8.0F;
    constexpr float kMenuHitInset = kContentGap - 1.0F;
    constexpr float kRowCenter = chrome::kToolbarHeight / 2.0F;
    constexpr float kChevronWidth = 22.0F;
    constexpr float kChevronGlyphSize = 16.0F;
    constexpr float kOverflowWidth = 26.0F;
    constexpr float kMaxCrumbWidth = 220.0F;
    constexpr float kCurrentWidth = 72.0F;
    constexpr float kSegmentGap = 4.0F;
    constexpr float kSegmentHeight = 28.0F;
    constexpr float kSegmentPadding = 10.0F;
    constexpr float kSegmentDepth = 9.0F;
    constexpr float kPathlineRowOffset = 6.0F;
    constexpr float kPathlineBottom = 5.0F;
    constexpr float kPathlineMarkerRadius = 2.5F;

    struct Cell {
      float left;
      float right;
      [[nodiscard]] float width() const { return right - left; }
    };

    // A button's viewport includes font bearings and control padding. Lay out
    // by the visible content while retaining independent pointer targets.
    Cell measureCell(Renderer& renderer, Button& button, float width, float textBaseline, float rowCenter) {
      button.arrange(renderer, {0.0F, 0.0F, width, chrome::kToolbarHeight});
      Cell cell{std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity()};
      const auto include = [&](const Node& node, float originX, const TextMetrics& ink) {
        if (ink.inkRight <= ink.inkLeft)
          return;
        const float left = node.x() + originX + ink.inkLeft;
        cell.left = std::min(cell.left, left);
        cell.right = std::max(cell.right, node.x() + originX + ink.inkRight);
      };
      if (auto* label = button.label(); label && label->visible()) {
        const auto ink = renderer.measureText(
            label->text(), label->fontSize(), label->font(), label->textWrapWidth(), 1, label->textAlign(),
            label->ellipsize()
        );
        include(*label, label->textOriginX(), ink);
        label->setTranslate(0.0F, textBaseline - label->y() - label->baselineOffset());
      }
      if (auto* glyph = button.glyph(); glyph && glyph->visible() && !glyph->children().empty()) {
        const auto* drawing = static_cast<const GlyphNode*>(glyph->children().front().get());
        auto ink = renderer.measureGlyph(drawing->codepoint(), drawing->fontSize());
        // Use the same extents as Glyph when positioning its drawing node.
        ink.inkLeft = ink.left;
        ink.inkRight = ink.right;
        ink.inkTop = ink.top;
        ink.inkBottom = ink.bottom;
        include(*glyph, drawing->x(), ink);
        const float glyphCenter = glyph->y() + drawing->y() + (ink.top + ink.bottom) * 0.5F;
        glyph->setTranslate(0.0F, rowCenter - glyphCenter);
      }
      return cell.right > cell.left ? cell : Cell{0.0F, width};
    }

    class CrumbButton final : public Button {
    public:
      void setSegmentHit(std::optional<AddressBarSegment> segment) {
        m_segment = segment;
        setClipChildren(m_segment.has_value());
      }

    private:
      bool containsLocalPoint(float x, float y, bool) const override {
        const auto& hit = *inputArea();
        return x >= hit.x()
            && x < hit.x() + hit.width()
            && y >= hit.y()
            && y < hit.y() + hit.height()
            && (!m_segment || m_segment->contains(x, y));
      }

      std::optional<AddressBarSegment> m_segment;
    };

    void styleCrumb(Button& button, AddressBarStyle style, bool current = false, bool tip = false) {
      const bool segmented = style == AddressBarStyle::ChevronSegments;
      const bool pathlineCurrent = style == AddressBarStyle::Pathline && current;
      button.setVariant(
          segmented             ? ButtonVariant::Embedded
              : pathlineCurrent ? ButtonVariant::TabActive
                                : ButtonVariant::Ghost
      );
      button.setHoverSuppressed(segmented && current);
      if (segmented || pathlineCurrent) {
        const auto primary = colorSpecFromRole(ColorRole::Primary);
        const auto normal = pathlineCurrent ? primary
            : tip                           ? clearColorSpec()
            : current                       ? kFilledPrimarySelectionText
                                            : colorSpecFromRole(ColorRole::OnSurface);
        const auto active = segmented && current ? kFilledPrimarySelectionText : primary;
        button.setCustomPalette({
            .normal = {.label = normal},
            .hover = {.label = active},
            .pressed = {.label = active},
            .disabled = {.label = scaleAlpha(normal, Style::disabledForegroundAlpha)},
        });
      }
    }

    std::unique_ptr<Button> crumbButton() {
      auto button = std::make_unique<CrumbButton>();
      button->setParticipatesInLayout(false);
      button->setVariant(ButtonVariant::Ghost);
      button->useForegroundHover();
      button->setControlHeight(chrome::kToolbarHeight);
      button->setPadding(0.0F);
      return button;
    }
  } // namespace

  class AddressBarPathline final : public Node {
  public:
    AddressBarPathline() {
      setParticipatesInLayout(false);
      setHitTestVisible(false);
      setZIndex(-1);
      auto rail = std::make_unique<Box>();
      rail->setFill(colorSpecFromRole(ColorRole::OutlineVariant));
      rail->setRadius(0.5F);
      m_rail = static_cast<Box*>(addChild(std::move(rail)));
    }

    void setMarkers(std::span<const float> centers, float railY) {
      m_rail->setVisible(!centers.empty());
      if (!centers.empty()) {
        constexpr float singleMarkerHalfSpan = 8.0F;
        const float extension = centers.size() == 1 ? singleMarkerHalfSpan : 0.0F;
        const float left = std::max(0.0F, centers.front() - extension);
        const float right = std::min(width(), centers.back() + extension);
        m_rail->setPosition(left, railY - 0.5F);
        m_rail->setFrameSize(std::max(0.0F, right - left), 1.0F);
      }
      while (children().size() <= centers.size()) {
        auto marker = std::make_unique<Box>();
        marker->setRadius(kPathlineMarkerRadius);
        marker->setFrameSize(2.0F * kPathlineMarkerRadius, 2.0F * kPathlineMarkerRadius);
        addChild(std::move(marker));
      }
      for (std::size_t i = 0; i + 1 < children().size(); ++i) {
        auto& marker = static_cast<Box&>(*children()[i + 1]);
        marker.setVisible(i < centers.size());
        if (i >= centers.size())
          continue;
        marker.setPosition(centers[i] - kPathlineMarkerRadius, railY - kPathlineMarkerRadius);
        marker.setFill(colorSpecFromRole(i + 1 == centers.size() ? ColorRole::Primary : ColorRole::OnSurfaceVariant));
      }
    }

  private:
    Box* m_rail = nullptr;
  };

  std::vector<AddressBarCrumb> addressBarCrumbs(const DirectorySession& session) {
    std::vector<AddressBarCrumb> result;
    for (const auto& crumb : fileBreadcrumbs(session.path())) {
      std::string_view glyph;
      if (crumb.path == "/")
        glyph = "folder-root";
      else if (isNetworkTabPath(crumb.path) || !smbServerHost(crumb.path.native()).empty())
        glyph = "network";
      else if (crumb.path == "trash:/")
        glyph = "trash";
      else if (isRecentTabPath(crumb.path))
        glyph = "history";
      result.push_back({crumb.label, crumb.path, glyph, crumb.path == "/"});
    }
    if (!result.empty() && session.browsingArchive()) {
      result.back().target.archiveDirectory = "";
      result.back().glyph = "file-zip";
      std::filesystem::path prefix;
      for (const auto& part : std::filesystem::path(*session.archiveDirectory())) {
        if (part.empty())
          continue;
        prefix /= part;
        result.push_back({part.native(), {session.path(), prefix.native()}, {}});
      }
    }
    for (std::size_t i = 0; i + 1 < result.size(); ++i)
      result[i].listChildren = session.canListChildDirectories(result[i].target);
    return result;
  }

  AddressBar::AddressBar(Actions actions) : m_actions(std::move(actions)), m_style(AddressBarStyle::Precision) {
    chrome::styleLocationBar(*this);
    setMinHeight(chrome::kToolbarHeight + paddingTop() + paddingBottom());
    setClipChildren(true);
    m_segments = static_cast<AddressBarSegments*>(addChild(std::make_unique<AddressBarSegments>()));
    m_pathline = static_cast<AddressBarPathline*>(addChild(std::make_unique<AddressBarPathline>()));

    auto editArea = std::make_unique<InputArea>();
    editArea->setParticipatesInLayout(false);
    editArea->setOnClick([this](const auto&) {
      if (m_actions.edit)
        m_actions.edit();
    });
    m_editArea = static_cast<InputArea*>(addChild(std::move(editArea)));

    auto input = std::make_unique<Input>();
    input->setFlexGrow(1.0F);
    m_editor = static_cast<Input*>(addChild(std::move(input)));

    m_overflow = addMenuButton("dots", "Show hidden ancestors", std::nullopt);
    showPath(false);
  }

  void AddressBar::setStyle(AddressBarStyle style) {
    if (m_style == style)
      return;
    m_style = style;
    syncPresentation();
    markLayoutDirty();
  }

  void AddressBar::syncPresentation() {
    if (!m_showPath && m_style != AddressBarStyle::Precision) {
      clearFill();
      clearBorder();
    } else {
      chrome::styleLocationBar(*this);
    }
    m_segments->setVisible(!m_showPath && m_style == AddressBarStyle::ChevronSegments);
    m_pathline->setVisible(!m_showPath && m_style == AddressBarStyle::Pathline);
    styleCrumb(*m_overflow, m_style);
    for (std::size_t i = 0; i < m_controls.size(); ++i) {
      const auto& control = m_controls[i];
      styleCrumb(*control.label, m_style, i + 1 == m_controls.size());
      if (control.separator)
        styleCrumb(*control.separator, m_style, false, true);
    }
  }

  void AddressBar::showPath(bool visible) {
    m_showPath = visible;
    syncPresentation();
    m_editor->setVisible(visible);
    m_editor->setParticipatesInLayout(visible);
    m_editArea->setVisible(!visible);
    for (const auto& control : m_controls) {
      control.label->setVisible(false);
      if (control.separator)
        control.separator->setVisible(false);
    }
    m_overflow->setVisible(false);
    markLayoutDirty();
  }

  Button*
  AddressBar::addMenuButton(std::string_view glyph, const std::string& tooltip, std::optional<std::size_t> parent) {
    auto button = crumbButton();
    button->setGlyph(glyph);
    button->setGlyphSize(parent ? kChevronGlyphSize : 17.0F);
    button->setTooltip(tooltip);
    if (!tooltip.empty() && m_actions.openMenu) {
      button->setOnClick([this, parent] { m_actions.openMenu(parent, std::nullopt); });
      button->inputArea()->setOnClick([this, parent](const auto& event) { m_actions.openMenu(parent, event.serial); });
    } else {
      button->setTabStop(false);
      button->setHitTestVisible(false);
    }
    return static_cast<Button*>(addChild(std::move(button)));
  }

  void AddressBar::setCrumbs(std::vector<AddressBarCrumb> crumbs) {
    if (m_crumbs == crumbs)
      return;
    for (const auto& control : m_controls) {
      removeChild(control.label);
      if (control.separator)
        removeChild(control.separator);
    }
    m_controls.clear();
    m_segments->setSegments({});
    m_pathline->setMarkers({}, 0.0F);
    m_hiddenAncestors = 0;
    m_overflow->setVisible(false);
    m_crumbs = std::move(crumbs);
    for (std::size_t i = 0; i < m_crumbs.size(); ++i) {
      const auto& crumb = m_crumbs[i];
      auto button = crumbButton();
      const auto label = sanitizeFilenameForDisplay(crumb.label);
      if (!crumb.iconOnly) {
        button->setText(label);
        // The first text label applies Lib's default text-button dimensions.
        button->setControlHeight(chrome::kToolbarHeight);
        button->setPadding(0.0F);
      }
      if (!crumb.glyph.empty())
        button->setGlyph(crumb.glyph);
      if (crumb.iconOnly) {
        button->setGlyphSize(18.0F);
        button->setMinWidth(chrome::kToolbarHeight);
        button->setContentAlign(ButtonContentAlign::End);
      }
      button->setTooltip(crumb.iconOnly ? "Filesystem root (/)" : label);
      button->setMaxWidth(kMaxCrumbWidth);
      if (i + 1 == m_crumbs.size() && button->label())
        button->label()->setFontWeight(FontWeight::SemiBold);
      button->setOnClick([this, target = crumb.target] {
        if (m_actions.navigate)
          m_actions.navigate(target);
      });
      button->setVisible(false);
      auto* labelButton = static_cast<Button*>(addChild(std::move(button)));
      auto* separator = i + 1 < m_crumbs.size()
          ? addMenuButton("chevron-right", crumb.listChildren ? "Show folders in " + label : std::string{}, i)
          : nullptr;
      if (separator)
        separator->setVisible(false);
      m_controls.push_back({labelButton, separator});
    }
    syncPresentation();
    markLayoutDirty();
  }

  const Button* AddressBar::menuTrigger(std::optional<std::size_t> parent) const {
    if (parent && *parent >= m_controls.size())
      return nullptr;
    const auto* button = parent ? m_controls[*parent].separator : m_overflow;
    return button && button->visible() ? button : nullptr;
  }

  void AddressBar::doArrange(Renderer& renderer, const LayoutRect& rect) {
    Flex::doArrange(renderer, rect);
    if (m_showPath)
      return;

    m_editArea->setSize(width(), height());
    const float available = std::max(0.0F, width() - paddingLeft() - paddingRight());
    if (m_controls.empty() || available == 0.0F) {
      m_segments->setSegments({});
      m_pathline->setMarkers({}, 0.0F);
      m_hiddenAncestors = 0;
      m_overflow->setVisible(false);
      for (const auto& control : m_controls) {
        control.label->setVisible(false);
        if (control.separator)
          control.separator->setVisible(false);
      }
      return;
    }

    struct CrumbLayout {
      Cell label;
      Cell separator;
    };
    const auto last = m_controls.size() - 1;
    const bool pathline = m_style == AddressBarStyle::Pathline;
    const float rowCenter = kRowCenter - (pathline ? kPathlineRowOffset : 0.0F);
    // Align the font's cap-height band to the icon axis. Ascenders and descenders
    // should change the outline of a name without shifting its baseline.
    const auto font = renderer.measureFont(Style::fontSizeBody);
    const float textBaseline = rowCenter + (font.capHeight > 0.0F ? font.capHeight : -font.top - font.bottom) * 0.5F;
    const auto overflow = measureCell(renderer, *m_overflow, kOverflowWidth, textBaseline, rowCenter);
    const bool segmented = m_style == AddressBarStyle::ChevronSegments;
    const float segmentDepth = std::min(kSegmentDepth, available * 0.25F);
    const float segmentPadding = std::min(kSegmentPadding, available * 0.15F);
    const float decoration = segmented ? 2.0F * segmentPadding + segmentDepth : 0.0F;
    const auto nextCrumb = [&](const CrumbLayout& crumb) {
      return segmented ? kSegmentGap : crumb.separator.width() + 2.0F * kContentGap;
    };
    std::vector<CrumbLayout> layout;
    layout.reserve(m_controls.size());
    float fullWidth = 0.0F;
    for (const auto& control : m_controls) {
      const float naturalWidth = std::ceil(control.label->measure(renderer, {}).width);
      const auto label = measureCell(renderer, *control.label, naturalWidth, textBaseline, rowCenter);
      if (layout.empty() && !segmented)
        fullWidth = std::max(0.0F, label.left);
      const auto separator = control.separator
          ? measureCell(renderer, *control.separator, kChevronWidth, textBaseline, rowCenter)
          : Cell{};
      layout.push_back({label, separator});
      fullWidth += label.width() + decoration + (control.separator ? nextCrumb(layout.back()) : 0.0F);
    }

    const float overflowSpan =
        overflow.width() + (segmented ? decoration + kSegmentGap : std::max(0.0F, overflow.left) + kContentGap);
    m_hiddenAncestors = 0;
    float currentBudget = std::min(available - decoration, layout.back().label.width());
    const bool showOverflow = fullWidth > available && last > 0 && available > overflowSpan;
    if (fullWidth > available && last > 0) {
      m_hiddenAncestors = last;
      if (showOverflow) {
        const float minCurrent = std::min(kCurrentWidth, currentBudget);
        float ancestorBudget = available - overflowSpan - minCurrent;
        while (m_hiddenAncestors > 1) {
          const auto& previous = layout[m_hiddenAncestors - 1];
          const float span = previous.label.width() + decoration + nextCrumb(previous);
          if (span > ancestorBudget)
            break;
          --m_hiddenAncestors;
          ancestorBudget -= span;
        }
        currentBudget = std::min(currentBudget, std::max(0.0F, minCurrent + ancestorBudget));
      }
    }
    if (currentBudget < layout.back().label.width())
      layout.back().label = measureCell(renderer, *m_controls.back().label, currentBudget, textBaseline, rowCenter);

    float x = paddingLeft();
    const float y = std::floor((height() - chrome::kToolbarHeight) / 2.0F);
    const float railY = height() - kPathlineBottom;
    const float hitHeight =
        pathline ? std::clamp(railY - kPathlineMarkerRadius - y, 0.0F, chrome::kToolbarHeight) : chrome::kToolbarHeight;
    const auto placeControl = [&](Button& button, Cell cell, float inkX, float hitLeft, float hitRight,
                                  std::optional<AddressBarSegment> shape) {
      button.setPosition(inkX - cell.left, y);
      button.inputArea()->setPosition(hitLeft - button.x(), 0.0F);
      button.inputArea()->setSize(hitRight - hitLeft, hitHeight);
      if (shape) {
        shape->x -= button.x();
        shape->y -= button.y();
      }
      static_cast<CrumbButton&>(button).setSegmentHit(shape);
      for (const auto& child : button.children()) {
        if (child.get() != button.inputArea())
          child->setHitTestVisible(false);
      }
    };
    const auto placePrecision = [&](Button& button, Cell cell, float before, float after) {
      placeControl(button, cell, x, x - before, x + cell.width() + after, std::nullopt);
      x += cell.width() + kContentGap;
    };
    std::vector<AddressBarSegment> segments;
    std::vector<float> markerCenters;
    if (segmented)
      segments.reserve(m_controls.size() - m_hiddenAncestors + (showOverflow ? 1U : 0U));
    if (pathline)
      markerCenters.reserve(m_controls.size() - m_hiddenAncestors);
    const auto placeSegment = [&](Button& button, Cell cell, Button* menu, Cell menuCell, bool current) {
      const bool notched = !segments.empty();
      const float left = x - (notched ? segmentDepth : 0.0F);
      const float right = x + cell.width() + decoration;
      const AddressBarSegment shape{left,         y + (chrome::kToolbarHeight - kSegmentHeight) * 0.5F,
                                    right - left, kSegmentHeight,
                                    segmentDepth, notched,
                                    current};
      const float split = menu ? right - segmentDepth - segmentPadding * 0.75F : right;
      placeControl(button, cell, x + segmentPadding, left, split, shape);
      if (menu)
        placeControl(*menu, menuCell, (split + right - menuCell.width()) * 0.5F, split, right, shape);
      segments.push_back(shape);
      x = right + kSegmentGap;
    };

    m_overflow->setVisible(showOverflow);
    if (showOverflow && segmented) {
      placeSegment(*m_overflow, overflow, nullptr, {}, false);
    } else if (showOverflow) {
      const float inset = std::max(0.0F, overflow.left);
      x += inset;
      placePrecision(*m_overflow, overflow, inset, kMenuHitInset);
    } else if (!segmented && m_hiddenAncestors == 0 && fullWidth <= available) {
      x += std::max(0.0F, layout.front().label.left);
    }
    for (std::size_t i = 0; i < m_controls.size(); ++i) {
      const auto& control = m_controls[i];
      const bool visible = i >= m_hiddenAncestors;
      auto* menu = control.separator;
      if (segmented && (!m_crumbs[i].listChildren || !m_actions.openMenu))
        menu = nullptr;
      control.label->setVisible(visible);
      if (control.separator)
        control.separator->setVisible(visible && menu != nullptr);
      if (!visible)
        continue;
      if (segmented) {
        placeSegment(*control.label, layout[i].label, menu, layout[i].separator, i == last);
      } else {
        if (pathline)
          markerCenters.push_back(x + layout[i].label.width() * 0.5F);
        const float before = i == 0 && !showOverflow ? x - paddingLeft() : 0.0F;
        placePrecision(*control.label, layout[i].label, before, 0.0F);
        if (menu)
          placePrecision(*menu, layout[i].separator, kMenuHitInset, kMenuHitInset);
      }
    }
    m_segments->setSize(width(), height());
    m_segments->setSegments(std::move(segments));
    if (pathline) {
      m_pathline->setSize(width(), height());
      m_pathline->setMarkers(markerCenters, railY);
    }
  }
} // namespace filemanager
