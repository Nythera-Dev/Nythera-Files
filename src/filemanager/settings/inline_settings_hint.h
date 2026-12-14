#pragma once

#include "ui/builders.h"
#include "ui/controls/flex.h"
#include "ui/controls/label.h"
#include "ui/style.h"

#include <functional>
#include <linux/input-event-codes.h>
#include <string_view>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace filemanager {

  class InlineSettingsHint : public Flex {
  public:
    explicit InlineSettingsHint(std::function<void()> openSettings) {
      setAlign(FlexAlign::Center);
      setGap(Style::spaceXs);
      setWrap(true);
      addChild(
          ui::label({
              .out = &m_message,
              .fontSize = Style::fontSizeCaption,
              .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
          })
      );
      auto link = ui::label({
          .out = &m_link,
          .text = "see Settings",
          .fontSize = Style::fontSizeCaption,
          .color = colorSpecFromRole(ColorRole::Primary),
      });
      if (openSettings) {
        link->setHitTestVisible(true);
        link->setAcceptedButtons(InputArea::buttonMask(BTN_LEFT));
        link->setPropagateEvents(false);
        link->setFocusable(true);
        link->setTabStop(true);
        link->setOnClick([openSettings](const InputArea::PointerData&) { openSettings(); });
        link->setOnKeyDown([openSettings = std::move(openSettings)](const InputArea::KeyData& key) {
          if (!key.repeat
              && (key.sym == XKB_KEY_Return
                  || key.sym == XKB_KEY_KP_Enter
                  || key.sym == XKB_KEY_space))
            openSettings();
        });
      }
      addChild(std::move(link));
      setMessage({});
    }

    bool setMessage(std::string_view message) {
      const bool show = !message.empty();
      const bool changed = visible() != show;
      setVisible(show);
      setParticipatesInLayout(show);
      return m_message->setText(message) || changed;
    }

    [[nodiscard]] const Label& message() const { return *m_message; }
    [[nodiscard]] Label& settingsLink() const { return *m_link; }

  private:
    Label* m_message = nullptr;
    Label* m_link = nullptr;
  };

} // namespace filemanager
