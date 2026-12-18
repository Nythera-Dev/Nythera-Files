#include "filemanager/network/network_device_preview.h"

#include "filemanager/network/network_device_interaction.h"
#include "filemanager/network/network_device_presentation.h"
#include "filemanager/network/network_radial_layout.h"
#include "ui/typography.h"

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

    Label*
    appendLabel(Flex& box, std::string_view text, TypographyRole typography, ColorRole role) {
      auto label = std::make_unique<Label>();
      label->setText(text);
      label->setUseMarkup(false);
      applyTypography(*label, typography);
      label->setColor(colorSpecFromRole(role));
      return static_cast<Label*>(box.addChild(std::move(label)));
    }

    Flex& appendSectionContent(Flex& box, std::string_view title) {
      appendLabel(box, title, TypographyRole::SectionHeading, ColorRole::OnSurface);
      auto content = std::make_unique<Flex>();
      content->setDirection(FlexDirection::Vertical);
      content->setAlign(FlexAlign::Stretch);
      content->setGap(Style::spaceXs);
      content->setPadding(0.0F, 0.0F, 0.0F, kSectionInset);
      return *static_cast<Flex*>(box.addChild(std::move(content)));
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

    auto root = m_frame.build({
        .title = "Device",
        .closeTooltip = "Hide Preview Pane (F8)",
        .headerHeight = headerHeight,
        .bodyGap = Style::spaceSm,
        .includeEmptyLabel = true,
        .includeFooter = false,
        .styleAsPane = false,
        .onClose = m_callbacks.close,
    });
    m_frame.setEmptyMessage("Select a network device to inspect");
    if (!m_callbacks.close && m_frame.header()) {
      m_frame.header()->setVisible(false);
      m_frame.header()->setParticipatesInLayout(false);
    }
    root->setFlexGrow(1.0F);
    if (auto* body = m_frame.body()) {
      body->setAlign(FlexAlign::Stretch);
      auto content = std::make_unique<Flex>();
      content->setDirection(FlexDirection::Vertical);
      content->setAlign(FlexAlign::Stretch);
      content->setGap(Style::spaceSm);
      m_content = static_cast<Flex*>(body->addChild(std::move(content)));
    }

    rebuildBody();
    return root;
  }

  void NetworkDevicePreview::detach() {
    m_frame.detach();
    m_content = nullptr;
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
    if (m_content == nullptr)
      return;

    while (!m_content->children().empty()) {
      m_content->removeChild(m_content->children().back().get());
    }

    const bool hasDevice = m_device.has_value();
    m_frame.showEmpty(!hasDevice);
    m_content->setVisible(hasDevice);
    m_content->setParticipatesInLayout(hasDevice);
    if (!hasDevice) {
      m_content->markLayoutDirty();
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
        TypographyRole::Body,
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
        TypographyRole::SupportingText,
        ColorRole::OnSurfaceVariant
    );
    subtitle->setEllipsize(TextEllipsize::End);

    titleRow->addChild(std::move(titleCol));
    summary->addChild(std::move(titleRow));
    m_content->addChild(std::move(summary));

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
      m_content->addChild(std::move(mgmtBtn));
    }

    // Filesystem destinations
    const bool hasSmbDest = std::ranges::any_of(dev.destinations, [](const auto& d) {
      return d.protocol == net::discovery::FilesystemProtocol::Smb;
    });
    const bool canBrowseSmb = !hasSmbDest
        && canBrowseSmbShares(dev)
        && (!dev.ipv4Addresses.empty() || !dev.hostnames.empty());
    if (!dev.destinations.empty() || canBrowseSmb) {
      auto& content = appendSectionContent(*m_content, "Destinations");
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
            TypographyRole::Body,
            ColorRole::OnSurface
        );
        label->setEllipsize(TextEllipsize::End);
        const std::string sub =
            dest.mountedPath.empty() ? dest.uri : ("Mounted: " + dest.mountedPath);
        auto* subLabel =
            appendLabel(*col, sub, TypographyRole::SupportingText, ColorRole::OnSurfaceVariant);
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
          *m_content,
          m_statusMessage,
          TypographyRole::SupportingText,
          ColorRole::OnSurfaceVariant
      );
      status->setEllipsize(TextEllipsize::End);
    }

    // Metadata details
    std::vector<ui::PreviewDetail> details;
    const auto addDetail = [&](std::string label, std::string value) {
      if (!value.empty())
        details.push_back({.label = std::move(label), .value = std::move(value)});
    };
    addDetail("Hostnames", joinStrings(dev.hostnames));
    addDetail("IPv4 Addresses", joinStrings(dev.ipv4Addresses));
    addDetail("IPv6 Addresses", joinStrings(dev.ipv6Addresses));
    addDetail("MAC Addresses", joinStrings(dev.macAddresses));
    addDetail("Adapters", joinStrings(dev.adapters));
    addDetail("Services", joinStrings(dev.avahiServices));
    addDetail("Ports", joinPorts(dev.openPorts));
    addDetail("Notes", joinStrings(dev.metadataNotes));
    if (!details.empty()) {
      auto detailsBox = std::make_unique<Flex>();
      detailsBox->setDirection(FlexDirection::Vertical);
      detailsBox->setAlign(FlexAlign::Stretch);
      detailsBox->setGap(Style::spaceXs);
      const float width = m_content->width() > 0.0F ? m_content->width() : 280.0F;
      ui::buildPreviewDetails(*detailsBox, details, width);
      m_content->addChild(std::move(detailsBox));
    }

    m_content->markLayoutDirty();
    if (auto* scroll = m_frame.scrollView()) {
      scroll->markLayoutDirty();
    }
  }

} // namespace filemanager::network
