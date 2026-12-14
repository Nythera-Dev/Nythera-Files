#include "filemanager/navigation/address_bar.h"

#include "core/files/display_text.h"
#include "filemanager/config/file_manager_settings.h"
#include "filemanager/interaction/file_selection_colors.h"
#include "filemanager/navigation/address_bar_segments.h"
#include "filemanager/navigation/file_breadcrumbs.h"
#include "filemanager/window/files_window_chrome.h"
#include "render/scene/glyph_node.h"
#include "render/scene/input_area.h"
#include "ui/controls/action_reveal.h"
#include "ui/controls/box.h"
#include "ui/controls/button.h"
#include "ui/controls/glyph.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <span>
#include <utility>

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
    constexpr float kPathlineMarkerHitRadius = 8.0F;

    struct Cell {
      float left;
      float right;
      [[nodiscard]] float width() const { return right - left; }
    };

    // A button's viewport includes font bearings and control padding. Lay out
    // by the visible content while retaining independent pointer targets.
    Cell measureCell(
        Renderer& renderer,
        Button& button,
        float width,
        float textBaseline,
        float rowCenter
    ) {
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
            label->text(),
            label->fontSize(),
            label->font(),
            label->textWrapWidth(),
            1,
            label->textAlign(),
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

      void addMarkerHit(const std::function<void()>& navigate) {
        auto marker = std::make_unique<InputArea>();
        marker->setParticipatesInLayout(false);
        marker->setVisible(false);
        marker->setHitShape(InputArea::HitShape::Circle);
        marker->setCursorShape(inputArea()->cursorShape());
        marker->setAcceptedScrollDirections(0);
        marker->setFrameSize(2.0F * kPathlineMarkerHitRadius, 2.0F * kPathlineMarkerHitRadius);
        marker->setOnClick([navigate](const auto&) { navigate(); });
        m_markerHit = static_cast<InputArea*>(addChild(std::move(marker)));
      }

      [[nodiscard]] InputArea* markerHit() const { return m_markerHit; }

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
      InputArea* m_markerHit = nullptr;
    };

    void styleCrumb(Button& button, AddressBarStyle style, bool current = false, bool tip = false) {
      const bool segmented = style == AddressBarStyle::ChevronSegments;
      const bool pathlineCurrent = style == AddressBarStyle::Pathline && current;
      const bool precisionCurrent =
          style == AddressBarStyle::Precision && current && button.label();
      button.setVariant(
          segmented                                 ? ButtonVariant::Embedded
              : pathlineCurrent || precisionCurrent ? ButtonVariant::TabActive
                                                    : ButtonVariant::Ghost
      );
      button.setHoverSuppressed(segmented && current);
      if (precisionCurrent) {
        auto colors = Button::defaultPalette(ButtonVariant::Ghost);
        colors.normal.label = colorSpecFromRole(ColorRole::Primary);
        if (Style::embeddedControls()) {
          colors.hover = {.label = colors.normal.label};
          colors.pressed = colors.hover;
        }
        button.setCustomPalette(colors);
      } else if (segmented || pathlineCurrent) {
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

    std::unique_ptr<CrumbButton> crumbButton() {
      auto button = std::make_unique<CrumbButton>();
      button->setParticipatesInLayout(false);
      button->setVariant(ButtonVariant::Ghost);
      button->useForegroundHover();
      button->setControlHeight(chrome::kToolbarHeight);
      button->setPadding(0.0F);
      return button;
    }

    // The address bar arranges the trail's children at their normal ink positions.
    // ActionReveal owns the viewport and reveals this whole group as one unit.
    class TrailContent final : public Node {
      void doLayout(Renderer&) override {}
    };

    void moveControl(Button& button, Node& destination) {
      destination.addChild(button.parent()->removeChild(&button));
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

    void setMarkers(
        std::span<const float> centers,
        float railY,
        bool current = true,
        bool continuing = false,
        std::optional<float> lead = std::nullopt
    ) {
      m_rail->setVisible(!centers.empty());
      if (!centers.empty()) {
        constexpr float singleMarkerHalfSpan = 8.0F;
        const float extension =
            centers.size() == 1 && !continuing && !lead ? singleMarkerHalfSpan : 0.0F;
        const float left = lead.value_or(std::max(0.0F, centers.front() - extension));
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
        marker.setFill(colorSpecFromRole(
            current && i + 1 == centers.size() ? ColorRole::Primary : ColorRole::OnSurfaceVariant
        ));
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

  AddressBar::AddressBar(Actions actions)
      : m_actions(std::move(actions)), m_style(AddressBarStyle::Precision) {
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
    finishTrail();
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
      const bool current =
          i + 1 == m_crumbs.size() || (m_trail && !m_trail->entering && i + 1 == m_controls.size());
      styleCrumb(*control.label, m_style, current);
      if (auto* marker = static_cast<CrumbButton&>(*control.label).markerHit())
        marker->setVisible(!m_showPath && m_style == AddressBarStyle::Pathline);
      if (control.separator)
        styleCrumb(*control.separator, m_style, false, true);
    }
  }

  void AddressBar::showPath(bool visible) {
    finishTrail();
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

  Button* AddressBar::addMenuButton(
      std::string_view glyph,
      const std::string& tooltip,
      std::optional<std::size_t> parent
  ) {
    auto button = crumbButton();
    button->setGlyph(glyph);
    button->setGlyphSize(parent ? kChevronGlyphSize : 17.0F);
    button->setTooltip(tooltip);
    if (!tooltip.empty() && m_actions.openMenu) {
      button->setOnClick([this, parent] { m_actions.openMenu(parent, std::nullopt); });
      button->inputArea()->setOnClick([this, parent](const auto& event) {
        m_actions.openMenu(parent, event.serial);
      });
    } else {
      button->setTabStop(false);
      button->setHitTestVisible(false);
    }
    return static_cast<Button*>(addChild(std::move(button)));
  }

  Button* AddressBar::addSeparator(std::size_t index) {
    if (index + 1 == m_crumbs.size())
      return nullptr;
    const auto& crumb = m_crumbs[index];
    auto* separator = addMenuButton(
        "chevron-right",
        crumb.listChildren ? "Show folders in " + sanitizeFilenameForDisplay(crumb.label)
                           : std::string{},
        index
    );
    separator->setVisible(false);
    return separator;
  }

  void AddressBar::appendCrumb(std::size_t index) {
    const auto& crumb = m_crumbs[index];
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
    if (index + 1 == m_crumbs.size() && button->label())
      button->label()->setFontWeight(FontWeight::SemiBold);
    const auto navigate = [this, target = crumb.target] {
      if (m_actions.navigate)
        m_actions.navigate(target);
    };
    button->setOnClick(navigate);
    if (m_actions.navigate)
      button->addMarkerHit(navigate);
    button->setVisible(false);
    auto* labelButton = static_cast<Button*>(addChild(std::move(button)));
    m_controls.push_back({labelButton, addSeparator(index)});
  }

  void AddressBar::startTrail(std::size_t first, bool entering) {
    auto content = std::make_unique<TrailContent>();
    Trail trail{
        .reveal = nullptr,
        .content = content.get(),
        .first = first,
        .hiddenAncestors = m_hiddenAncestors,
        .entering = entering
    };
    if (m_style == AddressBarStyle::ChevronSegments)
      trail.segments = static_cast<AddressBarSegments*>(
          content->addChild(std::make_unique<AddressBarSegments>())
      );
    else
      trail.pathline = static_cast<AddressBarPathline*>(
          content->addChild(std::make_unique<AddressBarPathline>())
      );

    if (trail.pathline && m_controls[first - 1].separator)
      moveControl(*m_controls[first - 1].separator, *content);
    for (std::size_t i = first; i < m_controls.size(); ++i) {
      moveControl(*m_controls[i].label, *content);
      if (m_controls[i].separator)
        moveControl(*m_controls[i].separator, *content);
    }
    auto reveal = std::make_unique<ActionReveal>(std::move(content), !entering);
    reveal->setParticipatesInLayout(false);
    trail.reveal = static_cast<ActionReveal*>(addChild(std::move(reveal)));
    m_trail = trail;
    trail.reveal->setRevealed(entering);
  }

  void AddressBar::finishTrail() {
    if (!m_trail)
      return;
    const Trail trail = *m_trail;
    m_trail.reset();
    auto& pivot = m_controls[trail.first - 1];
    if (trail.entering) {
      if (trail.pathline && pivot.separator)
        moveControl(*pivot.separator, *this);
      for (std::size_t i = trail.first; i < m_controls.size(); ++i) {
        moveControl(*m_controls[i].label, *this);
        if (m_controls[i].separator)
          moveControl(*m_controls[i].separator, *this);
      }
    } else {
      if (auto* separator = std::exchange(pivot.separator, nullptr); separator && !trail.pathline)
        removeChild(separator);
      m_controls.resize(trail.first);
    }
    removeChild(trail.reveal);
  }

  void AddressBar::setCrumbs(std::vector<AddressBarCrumb> crumbs) {
    if (m_crumbs == crumbs)
      return;
    finishTrail();

    const auto common =
        std::ranges::mismatch(m_crumbs, crumbs, [](const auto& oldCrumb, const auto& newCrumb) {
          return oldCrumb.target == newCrumb.target
              && oldCrumb.label == newCrumb.label
              && oldCrumb.glyph == newCrumb.glyph
              && oldCrumb.iconOnly == newCrumb.iconOnly;
        });
    const auto first = static_cast<std::size_t>(common.in1 - m_crumbs.begin());
    const bool entering = m_crumbs.size() < crumbs.size();
    const bool prefixChange =
        m_crumbs.size() != crumbs.size() && first == std::min(m_crumbs.size(), crumbs.size());
    const bool animate = m_style != AddressBarStyle::Precision
        && !m_showPath
        && animationManager()
        && prefixChange
        && first > 0
        && m_controls[first - 1].label->visible();
    if (animate) {
      const auto oldCrumbs = std::exchange(m_crumbs, std::move(crumbs));
      for (std::size_t i = 0; i + 1 < first; ++i) {
        if (oldCrumbs[i].listChildren != m_crumbs[i].listChildren) {
          if (m_controls[i].separator)
            removeChild(m_controls[i].separator);
          m_controls[i].separator = addSeparator(i);
        }
      }

      auto& pivot = m_controls[first - 1];
      if (pivot.label->label())
        pivot.label->label()->setFontWeight(entering ? FontWeight::Normal : FontWeight::SemiBold);
      if (entering) {
        pivot.separator = addSeparator(first - 1);
        for (std::size_t i = first; i < m_crumbs.size(); ++i)
          appendCrumb(i);
      }
      startTrail(first, entering);
    } else {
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
      for (std::size_t i = 0; i < m_crumbs.size(); ++i)
        appendCrumb(i);
    }
    syncPresentation();
    markLayoutDirty();
  }

  const Button* AddressBar::menuTrigger(std::optional<std::size_t> parent) const {
    if (parent && (*parent >= m_crumbs.size() || *parent + 1 == m_crumbs.size()))
      return nullptr;
    const auto* button = parent ? m_controls[*parent].separator : m_overflow;
    if (button
        && m_trail
        && button->parent() == m_trail->content
        && !m_trail->reveal->hitTestVisible())
      return nullptr;
    return button && button->visible() ? button : nullptr;
  }

  void AddressBar::doArrange(Renderer& renderer, const LayoutRect& rect) {
    if (m_trail && m_trail->reveal->progress() == (m_trail->entering ? 1.0F : 0.0F))
      finishTrail();
    Flex::doArrange(renderer, rect);
    if (m_showPath)
      return;

    m_editArea->setSize(width(), height());
    const float available = std::max(0.0F, width() - paddingLeft() - paddingRight());
    if (m_controls.empty() || available == 0.0F) {
      finishTrail();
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
    const float textBaseline =
        rowCenter + (font.capHeight > 0.0F ? font.capHeight : -font.top - font.bottom) * 0.5F;
    const auto overflow =
        measureCell(renderer, *m_overflow, kOverflowWidth, textBaseline, rowCenter);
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
      const auto label =
          measureCell(renderer, *control.label, naturalWidth, textBaseline, rowCenter);
      if (layout.empty() && !segmented)
        fullWidth = std::max(0.0F, label.left);
      const auto separator = control.separator
          ? measureCell(renderer, *control.separator, kChevronWidth, textBaseline, rowCenter)
          : Cell{};
      layout.push_back({label, separator});
      fullWidth +=
          label.width() + decoration + (control.separator ? nextCrumb(layout.back()) : 0.0F);
    }

    const float overflowSpan = overflow.width()
        + (segmented ? decoration + kSegmentGap : std::max(0.0F, overflow.left) + kContentGap);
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
    // If overflow changes the visible prefix, let the normal layout reflow the whole row.
    if (m_trail && m_hiddenAncestors != m_trail->hiddenAncestors) {
      finishTrail();
      doArrange(renderer, rect);
      return;
    }
    if (currentBudget < layout.back().label.width())
      layout.back().label =
          measureCell(renderer, *m_controls.back().label, currentBudget, textBaseline, rowCenter);

    float x = paddingLeft();
    const float y = std::floor((height() - chrome::kToolbarHeight) / 2.0F);
    const float railY = height() - kPathlineBottom;
    const float hitHeight = pathline
        ? std::clamp(railY - kPathlineMarkerRadius - y, 0.0F, chrome::kToolbarHeight)
        : chrome::kToolbarHeight;
    float trailX = 0.0F;
    const auto inTrail = [this](const Button& button) {
      return m_trail && button.parent() == m_trail->content;
    };
    const auto placeControl = [&](Button& button,
                                  Cell cell,
                                  float inkX,
                                  float hitLeft,
                                  float hitRight,
                                  std::optional<AddressBarSegment> shape) {
      const float buttonX = inkX - cell.left;
      button.setPosition(buttonX - (inTrail(button) ? trailX : 0.0F), y);
      button.inputArea()->setPosition(hitLeft - buttonX, 0.0F);
      button.inputArea()->setSize(hitRight - hitLeft, hitHeight);
      if (shape) {
        shape->x -= buttonX;
        shape->y -= button.y();
      }
      auto& crumb = static_cast<CrumbButton&>(button);
      crumb.setSegmentHit(shape);
      for (const auto& child : button.children()) {
        if (child.get() != button.inputArea() && child.get() != crumb.markerHit())
          child->setHitTestVisible(false);
      }
    };
    const auto placePrecision = [&](Button& button, Cell cell, float before, float after) {
      placeControl(button, cell, x, x - before, x + cell.width() + after, std::nullopt);
      x += cell.width() + kContentGap;
    };
    std::vector<AddressBarSegment> segments;
    std::vector<AddressBarSegment> trailSegments;
    std::vector<float> markerCenters;
    std::vector<float> trailCenters;
    if (segmented)
      segments.reserve(m_controls.size() - m_hiddenAncestors + (showOverflow ? 1U : 0U));
    if (pathline)
      markerCenters.reserve(m_controls.size() - m_hiddenAncestors);
    const auto placeSegment =
        [&](Button& button, Cell cell, Button* menu, Cell menuCell, bool current) {
          const bool notched = !segments.empty() || !trailSegments.empty();
          const float left = x - (notched ? segmentDepth : 0.0F);
          const float right = x + cell.width() + decoration;
          AddressBarSegment shape{
              left,
              y + (chrome::kToolbarHeight - kSegmentHeight) * 0.5F,
              right - left,
              kSegmentHeight,
              segmentDepth,
              notched,
              current
          };
          const bool moving = inTrail(button);
          if (moving && trailSegments.empty())
            trailX = left;
          const float split = menu ? right - segmentDepth - segmentPadding * 0.75F : right;
          placeControl(button, cell, x + segmentPadding, left, split, shape);
          if (menu)
            placeControl(
                *menu,
                menuCell,
                (split + right - menuCell.width()) * 0.5F,
                split,
                right,
                shape
            );
          if (moving) {
            shape.x -= trailX;
            trailSegments.push_back(shape);
          } else {
            segments.push_back(shape);
          }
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
      if (segmented && menu && (!menu->hitTestVisible() || i + 1 == m_crumbs.size()))
        menu = nullptr;
      control.label->setVisible(visible);
      if (control.separator)
        control.separator->setVisible(visible && menu != nullptr);
      if (!visible)
        continue;
      if (segmented) {
        placeSegment(
            *control.label,
            layout[i].label,
            menu,
            layout[i].separator,
            i == last || i + 1 == m_crumbs.size()
        );
      } else {
        if (pathline) {
          const float center = x + layout[i].label.width() * 0.5F;
          if (m_trail && i + 1 == m_trail->first)
            trailX = center;
          if (inTrail(*control.label))
            trailCenters.push_back(center - trailX);
          else
            markerCenters.push_back(center);
        }
        const float before = i == 0 && !showOverflow ? x - paddingLeft() : 0.0F;
        placePrecision(*control.label, layout[i].label, before, 0.0F);
        if (pathline) {
          if (auto* marker = static_cast<CrumbButton&>(*control.label).markerHit()) {
            const float center =
                inTrail(*control.label) ? trailCenters.back() : markerCenters.back();
            marker->setPosition(
                center - control.label->x() - kPathlineMarkerHitRadius,
                railY - y - kPathlineMarkerHitRadius
            );
          }
        }
        if (menu)
          placePrecision(*menu, layout[i].separator, kMenuHitInset, kMenuHitInset);
      }
    }
    m_segments->setSize(width(), height());
    m_segments->setSegments(std::move(segments));
    if (pathline) {
      m_pathline->setSize(width(), height());
      m_pathline
          ->setMarkers(markerCenters, railY, !m_trail || !m_trail->entering, m_trail.has_value());
    }
    if (m_trail) {
      const float end = x - (segmented ? kSegmentGap : kContentGap);
      const float markerEdge =
          trailCenters.empty() ? 0.0F : trailCenters.back() + kPathlineMarkerRadius;
      const float trailWidth = std::max(markerEdge, end - trailX);
      m_trail->content->setFrameSize(trailWidth, height());
      if (auto* shapes = m_trail->segments) {
        shapes->setSize(trailWidth, height());
        shapes->setSegments(std::move(trailSegments));
      } else {
        m_trail->pathline->setSize(trailWidth, height());
        m_trail->pathline->setMarkers(trailCenters, railY, true, false, 0.0F);
      }
      const float visibleWidth = m_trail->reveal->measure(renderer, {}).width;
      m_trail->reveal->arrange(renderer, {trailX, 0.0F, visibleWidth, height()});
    }
  }
} // namespace filemanager
