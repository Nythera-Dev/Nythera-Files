#include "filemanager/picker/service.h"

#include "app/main_loop.h"
#include "app/timer_poll_source.h"
#include "config/config_poll_source.h"
#include "core/input/key_symbols.h"
#include "core/input/keybind_matcher.h"
#include "core/timer_manager.h"
#include "filemanager/app/gio_poll_source.h"
#include "filemanager/picker/picker_window.h"
#include "filemanager/picker/portal.h"
#include "i18n/i18n_service.h"
#include "ui/controls/input.h"
#include "ui/style.h"
#include "wayland/key_repeat_poll_source.h"

#include <chrono>
#include <clocale>
#include <memory>
#include <vector>

namespace filemanager::picker {
  int runService() {
    std::setlocale(LC_ALL, "");
    std::setlocale(LC_NUMERIC, "C");
    i18n::Service::instance().init();
    Style::setRtl(i18n::Service::instance().rtl());
    PickerEnvironment env;
    Input::setReadlineShortcutsEnabled(env.settings.readlineShortcuts());
    const auto validate = [](std::uint32_t sym, std::uint32_t mods) {
      return !mods && KeySymbol::isEnter(sym);
    };
    Input::setValidateKeyMatcher(validate);
    KeybindMatcher::setMatcher(KeybindAction::Validate, validate);
    KeybindMatcher::setMatcher(KeybindAction::TabNext, [](std::uint32_t sym, std::uint32_t mods) {
      return !mods && sym == XKB_KEY_Tab;
    });
    KeybindMatcher::setMatcher(
        KeybindAction::TabPrevious,
        [](std::uint32_t sym, std::uint32_t mods) {
          return (sym == XKB_KEY_ISO_Left_Tab && (!mods || mods == KeyMod::Shift))
              || (sym == XKB_KEY_Tab && mods == KeyMod::Shift);
        }
    );
    std::vector<std::unique_ptr<PickerWindow>> windows;
    Timer idle;
    bool idleExpired = false;
    FileChooserService service([&](FileChooserRequest request,
                                   std::shared_ptr<FileChooserCall> call) {
      idle.stop();
      idleExpired = false;
      windows.push_back(std::make_unique<PickerWindow>(env, std::move(request), std::move(call)));
    });
    env.places.setChangedCallback([&] {
      for (auto& window : windows)
        window->refreshPlaces();
    });
    env.settings.setReloadCallback([&](const auto&) {
      for (auto& window : windows)
        window->reloadAddressBarSettings();
    });
    auto thumbnailUpdates = env.thumbnails.subscribePendingUpload([&] {
      for (auto& window : windows)
        window->redraw();
    });
    env.wayland.setPointerEventCallback([&](const PointerEvent& event) {
      if (event.type == PointerEvent::Type::Button && event.pressed) {
        for (auto& window : windows)
          window->newInput(event.serial);
      }
      for (auto& window : windows) {
        if (window->pointer(event))
          break;
      }
    });
    env.wayland.setKeyboardEventCallback([&](const KeyboardEvent& event) {
      if (event.pressed && !event.repeat) {
        for (auto& window : windows)
          window->newInput(env.wayland.lastInputSerial());
      }
      for (auto& window : windows) {
        if (window->ownsKeyboard(env.wayland.lastKeyboardSurface())) {
          window->keyboard(event);
          break;
        }
      }
    });
    GioPollSource gio;
    FileWatchPollSource fileWatch(env.watcher);
    TimerPollSource timers;
    KeyRepeatPollSource repeat(env.wayland);
    bool quitting = false;
    MainLoop loop(
        env.wayland,
        [&] {
          return std::vector<PollSource*>{
              &gio,
              &env.applicationTheme.pollSource(),
              &env.httpPoll,
              &env.settings,
              &fileWatch,
              &timers,
              &repeat,
              &env.thumbnails
          };
        },
        [&] {
          std::erase_if(windows, [](const auto& window) { return window->closed(); });
          if (quitting)
            return env.workers == 0;
          if (service.awaitingRequest() || !windows.empty() || env.workers != 0)
            return false;
          // The frontend can queue a new request directly after closing the last
          // one, while its proxy still addresses the current D-Bus owner.
          if (!idleExpired && !idle.active())
            idle.start(std::chrono::seconds(1), [&] { idleExpired = true; });
          return idleExpired;
        },
        [&] {
          env.wayland.setPointerEventCallback({});
          env.wayland.setKeyboardEventCallback({});
          env.places.setChangedCallback({});
          env.settings.setReloadCallback({});
          windows.clear();
        },
        [&] {
          quitting = true;
          for (auto& window : windows)
            window->stop();
        }
    );
    loop.run();
    return 0;
  }
} // namespace filemanager::picker
