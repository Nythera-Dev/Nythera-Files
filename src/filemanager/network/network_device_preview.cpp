#include "filemanager/network/network_device_preview.h"

#include "filemanager/network/network_device_interaction.h"
#include "filemanager/network/network_device_presentation.h"
#include "filemanager/network/network_radial_layout.h"

#include <algorithm>
#include <string_view>
#include <ui/controls/button.h>
#include <ui/controls/flex.h>
#include <ui/controls/glyph.h>
#include <ui/controls/label.h>
#include <ui/controls/scroll_view.h>
#include <ui/palette.h>
#include <ui/style.h>

namespace filemanager::network {

  namespace {

    constexpr float kSectionInset = Style::spaceMd;

    Label* appendLabel(
        Flex& box,
        std::string_view text,
        float fontSize,
        FontWeight weight,
        ColorRole role
    ) {
      auto label = std::make_unique<Label>();
      label->setText(text);
      label->setUseMarkup(false);
      label->setFontSize(fontSize);
      label->setFontWeight(weight);
      label->setColor(colorSpecFromRole(role));
      return static_cast<Label*>(box.addChild(std::move(label)));
    }

    Flex& appendSectionContent(Flex& box, std::string_view title) {
      appendLabel(box, title, Style::fontSizeBody, FontWeight::SemiBold, ColorRole::OnSurface);
      auto content = std::make_unique<Flex>();
      content->setDirection(FlexDirection::Vertical);
      content->setAlign(FlexAlign::Stretch);
      content->setGap(Style::spaceXs);
      content->setPadding(0.0F, 0.0F, 0.0F, kSectionInset);
      return *static_cast<Flex*>(box.addChild(std::move(content)));
    }

    void appendDetailRow(Flex& box, std::string_view title, const std::string& value) {
      if (value.empty())
        return;
      auto row = std::make_unique<Flex>();
      row->setDirection(FlexDirection::Vertical);
      row->setAlign(FlexAlign::Stretch);
      row->setGap(1.0F);
      row->setPadding(4.0F, 0.0F, 4.0F, 0.0F);

      auto& content = appendSectionContent(*row, title);
      auto* val = appendLabel(content, value, 12.0F, FontWeight::Normal, ColorRole::OnSurface);
      val->setEllipsize(TextEllipsize::End);
      box.addChild(std::move(row));
    }

    [[nodiscard]] std::string
    joinStrings(const std::vector<std::string>& values, std::string_view sep = ", ") {
      std::string out;
      for (std::size_t i = 0; i < values.size(); ++i) {
        if (i > 0)
          out.append(sep);
        out.append(values[i]);
      }
      return out;
    }

    [[nodiscard]] std::string joinPorts(const std::vector<std::uint16_t>& ports) {
      std::string out;
      for (std::size_t i = 0; i < ports.size(); ++i) {
        if (i > 0)
          out.append(", ");
        out.append(std::to_string(ports[i]));
      }
      return out;
    }

    [[nodiscard]] const char* protocolIcon(net::discovery::FilesystemProtocol protocol) {
      switch (protocol) {
      case net::discovery::FilesystemProtocol::MountedLocal:
        return "folder-check";
      case net::discovery::FilesystemProtocol::Smb:
        return "folder-share";
      case net::discovery::FilesystemProtocol::Nfs:
        return "server";
      }
      return "folder";
    }

  } // namespace

  std::unique_ptr<Flex> NetworkDevicePreview::build(Callbacks callbacks, float headerHeight) {
    m_callbacks = std::move(callbacks);

    auto root = std::make_unique<Flex>();
    root->setDirection(FlexDirection::Vertical);
    root->setAlign(FlexAlign::Stretch);
    root->setGap(Style::spaceSm);
    root->setFlexGrow(1.0F);
    m_root = root.get();

    if (m_callbacks.close) {
      auto header = std::make_unique<Flex>();
      header->setAlign(FlexAlign::Center);
      header->setMinHeight(headerHeight);
      header->setMaxHeight(headerHeight);
      header->setGap(Style::spaceSm);

      auto* heading = appendLabel(
          *header,
          "Device",
          Style::fontSizeTitle,
          FontWeight::SemiBold,
          ColorRole::OnSurface
      );
      heading->setFlexGrow(1.0F);

      auto button = std::make_unique<Button>();
      button->setGlyph("x");
      button->setVariant(ButtonVariant::Ghost);
      button->useForegroundHover();
      button->setControlHeight(Style::controlHeightSm);
      button->setTooltip("Hide Preview Pane (F8)");
      button->setOnClick(m_callbacks.close);
      header->addChild(std::move(button));
      root->addChild(std::move(header));
    }

    auto scroll = std::make_unique<ScrollView>();
    scroll->setFlexGrow(1.0F);
    scroll->setViewportPaddingH(0.0F);
    scroll->setViewportPaddingV(0.0F);
    auto* body = scroll->content();
    body->setDirection(FlexDirection::Vertical);
    body->setAlign(FlexAlign::Stretch);
    body->setGap(Style::spaceSm);
    m_scroll = scroll.get();
    m_body = body;
    root->addChild(std::move(scroll));

    rebuildBody();
    return root;
  }

  void NetworkDevicePreview::detach() {
    m_root = nullptr;
    m_scroll = nullptr;
    m_body = nullptr;
  }

  void NetworkDevicePreview::setDevice(
      std::optional<net::discovery::DiscoveredDevice> device,
      const std::vector<net::discovery::AdapterInfo>& adapters,
      bool enumeratingSmb,
      const std::string& statusMessage
  ) {
    m_device = std::move(device);
    m_adapters = adapters;
    m_enumeratingSmb = enumeratingSmb;
    m_statusMessage = statusMessage;
    rebuildBody();
  }

  void NetworkDevicePreview::rebuildBody() {
    if (m_body == nullptr)
      return;

    while (!m_body->children().empty()) {
      m_body->removeChild(m_body->children().back().get());
    }

    if (!m_device.has_value()) {
      auto* empty = appendLabel(
          *m_body,
          "Select a network device to inspect",
          Style::fontSizeBody,
          FontWeight::Normal,
          ColorRole::OnSurfaceVariant
      );
      empty->setTextAlign(TextAlign::Center);
      m_body->markLayoutDirty();
      return;
    }

    const auto& dev = *m_device;

    // Device header card
    auto summary = std::make_unique<Flex>();
    summary->setDirection(FlexDirection::Vertical);
    summary->setAlign(FlexAlign::Stretch);
    summary->setGap(6.0F);
    summary->setPadding(kSectionInset);
    summary->setStyleRadius(10.0F);
    summary->setFill(colorSpecFromRole(ColorRole::SurfaceContainer, 0.85F));
    summary->setBorder(colorSpecFromRole(ColorRole::OutlineVariant, 0.50F), 1.0F);

    auto titleRow = std::make_unique<Flex>();
    titleRow->setDirection(FlexDirection::Horizontal);
    titleRow->setAlign(FlexAlign::Center);
    titleRow->setGap(8.0F);

    auto icon = std::make_unique<Glyph>();
    icon->setGlyph(deviceKindIcon(dev.kind, dev.isGateway));
    icon->setGlyphSize(22.0F);
    icon->setColor(colorSpecFromRole(ColorRole::OnSurface));
    titleRow->addChild(std::move(icon));

    auto titleCol = std::make_unique<Flex>();
    titleCol->setDirection(FlexDirection::Vertical);
    titleCol->setAlign(FlexAlign::Stretch);
    titleCol->setFlexGrow(1.0F);
    titleCol->setGap(2.0F);

    auto* title = appendLabel(
        *titleCol,
        dev.displayName.empty() ? dev.id : dev.displayName,
        14.0F,
        FontWeight::SemiBold,
        ColorRole::OnSurface
    );
    title->setEllipsize(TextEllipsize::End);

    std::string subtitleText = deviceKindLabel(dev.kind);
    if (dev.isGateway)
      subtitleText += " • Gateway";
    subtitleText += " • " + adapterBadgeText(dev, m_adapters);
    auto* subtitle = appendLabel(
        *titleCol,
        subtitleText,
        11.0F,
        FontWeight::Normal,
        ColorRole::OnSurfaceVariant
    );
    subtitle->setEllipsize(TextEllipsize::End);

    titleRow->addChild(std::move(titleCol));
    summary->addChild(std::move(titleRow));
    m_body->addChild(std::move(summary));

    // Management page action for identified infrastructure
    if (dev.managementUrl.has_value() && !dev.managementUrl->empty()) {
      auto mgmtBtn = std::make_unique<Button>();
      mgmtBtn->setVariant(ButtonVariant::Primary);
      mgmtBtn->setText("Open Management Page");
      mgmtBtn->setGlyph("external-link");
      mgmtBtn->setTooltip(*dev.managementUrl);
      const std::string url = *dev.managementUrl;
      mgmtBtn->setOnClick([this, url] {
        if (m_callbacks.openManagementUrl)
          m_callbacks.openManagementUrl(url);
      });
      m_body->addChild(std::move(mgmtBtn));
    }

    // Filesystem destinations
    const bool hasSmbDest = std::ranges::any_of(dev.destinations, [](const auto& d) {
      return d.protocol == net::discovery::FilesystemProtocol::Smb;
    });
    const bool canBrowseSmb = !hasSmbDest
        && canBrowseSmbShares(dev)
        && (!dev.ipv4Addresses.empty() || !dev.hostnames.empty());
    if (!dev.destinations.empty() || canBrowseSmb) {
      auto& content = appendSectionContent(*m_body, "Destinations");
      for (const auto& dest : dev.destinations) {
        auto destBtn = std::make_unique<Button>();
        destBtn->setVariant(ButtonVariant::Outline);
        destBtn->setContentAlign(ButtonContentAlign::Start);
        destBtn->setPadding(8.0F, 10.0F, 8.0F, 10.0F);
        destBtn->setStyleRadius(8.0F);

        auto row = std::make_unique<Flex>();
        row->setDirection(FlexDirection::Horizontal);
        row->setAlign(FlexAlign::Center);
        row->setFlexGrow(1.0F);
        row->setGap(8.0F);

        auto destIcon = std::make_unique<Glyph>();
        destIcon->setGlyph(protocolIcon(dest.protocol));
        destIcon->setGlyphSize(16.0F);
        destIcon->setColor(colorSpecFromRole(ColorRole::Primary));
        row->addChild(std::move(destIcon));

        auto col = std::make_unique<Flex>();
        col->setDirection(FlexDirection::Vertical);
        col->setAlign(FlexAlign::Stretch);
        col->setFlexGrow(1.0F);
        col->setGap(1.0F);

        auto* label = appendLabel(
            *col,
            dest.label.empty() ? dest.uri : dest.label,
            12.5F,
            FontWeight::Medium,
            ColorRole::OnSurface
        );
        label->setEllipsize(TextEllipsize::End);
        const std::string sub =
            dest.mountedPath.empty() ? dest.uri : ("Mounted: " + dest.mountedPath);
        auto* subLabel =
            appendLabel(*col, sub, 10.5F, FontWeight::Normal, ColorRole::OnSurfaceVariant);
        subLabel->setEllipsize(TextEllipsize::End);
        row->addChild(std::move(col));

        destBtn->addChild(std::move(row));
        destBtn->setOnClick([this, dest] {
          if (m_callbacks.openDestination)
            m_callbacks.openDestination(dest);
        });
        content.addChild(std::move(destBtn));
      }

      if (canBrowseSmb) {
        auto smbBtn = std::make_unique<Button>();
        smbBtn->setVariant(ButtonVariant::Ghost);
        smbBtn->setContentAlign(ButtonContentAlign::Start);
        smbBtn->setText(m_enumeratingSmb ? "Checking SMB Shares..." : "Browse SMB Shares");
        smbBtn->setGlyph("folder-search");
        smbBtn->setEnabled(!m_enumeratingSmb);
        smbBtn->setOnClick([this, dev] {
          if (m_callbacks.browseSmbShares)
            m_callbacks.browseSmbShares(dev);
        });
        content.addChild(std::move(smbBtn));
      }
    }

    if (!m_statusMessage.empty()) {
      auto* status = appendLabel(
          *m_body,
          m_statusMessage,
          11.0F,
          FontWeight::Normal,
          ColorRole::OnSurfaceVariant
      );
      status->setEllipsize(TextEllipsize::End);
    }

    // Metadata details
    appendDetailRow(*m_body, "Hostnames", joinStrings(dev.hostnames));
    appendDetailRow(*m_body, "IPv4 Addresses", joinStrings(dev.ipv4Addresses));
    appendDetailRow(*m_body, "IPv6 Addresses", joinStrings(dev.ipv6Addresses));
    appendDetailRow(*m_body, "MAC Addresses", joinStrings(dev.macAddresses));
    appendDetailRow(*m_body, "Adapters", joinStrings(dev.adapters));
    appendDetailRow(*m_body, "Services", joinStrings(dev.avahiServices));
    appendDetailRow(*m_body, "Ports", joinPorts(dev.openPorts));
    appendDetailRow(*m_body, "Notes", joinStrings(dev.metadataNotes));

    m_body->markLayoutDirty();
    if (m_scroll != nullptr) {
      m_scroll->markLayoutDirty();
    }
  }

} // namespace filemanager::network
