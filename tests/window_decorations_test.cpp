#include "config/config_service.h"
#include "filemanager/config/file_manager_settings.h"
#include "filemanager/window/window_decorations.h"
#include "test_isolation.h"

#include <filesystem>
#include <fstream>
#include <string>

namespace {

  namespace fs = std::filesystem;
  using filemanager::DesktopDecorationPolicy;
  using filemanager::FileManagerSettings;
  using filemanager::WindowDecorationsMode;

  void testDesktopDetection() {
    TEST_CHECK(
        filemanager::detectDesktopDecorationPolicy({.xdgCurrentDesktop = "KDE"})
        == DesktopDecorationPolicy::PreferServerSide
    );
    TEST_CHECK(
        filemanager::detectDesktopDecorationPolicy({.xdgSessionDesktop = "plasma"})
        == DesktopDecorationPolicy::PreferServerSide
    );
    TEST_CHECK(
        filemanager::detectDesktopDecorationPolicy({.xdgCurrentDesktop = "GNOME"})
        == DesktopDecorationPolicy::PreferClientSide
    );
    TEST_CHECK(
        filemanager::detectDesktopDecorationPolicy({.xdgCurrentDesktop = "ubuntu:GNOME"})
        == DesktopDecorationPolicy::PreferClientSide
    );
    TEST_CHECK(
        filemanager::detectDesktopDecorationPolicy(
            {.umbrielSocket = "/run/user/1000/umbriel-wayland-0.sock"}
        )
        == DesktopDecorationPolicy::Frameless
    );
    TEST_CHECK(
        filemanager::detectDesktopDecorationPolicy({.hyprlandSignature = "sig"})
        == DesktopDecorationPolicy::Frameless
    );
    TEST_CHECK(
        filemanager::detectDesktopDecorationPolicy({.niriSocket = "/run/user/1000/niri.sock"})
        == DesktopDecorationPolicy::Frameless
    );
    TEST_CHECK(
        filemanager::detectDesktopDecorationPolicy({.swaySocket = "/run/user/1000/sway.sock"})
        == DesktopDecorationPolicy::Frameless
    );
    TEST_CHECK(
        filemanager::detectDesktopDecorationPolicy({.xdgCurrentDesktop = "niri"})
        == DesktopDecorationPolicy::Frameless
    );
    TEST_CHECK(
        filemanager::detectDesktopDecorationPolicy({}) == DesktopDecorationPolicy::Frameless
    );
  }

  void testResolutionMatrix() {
    // Auto on KDE Plasma: requests server-side; hides client strip when server provides it, falls
    // back otherwise.
    {
      const auto withServer = filemanager::resolveWindowDecorations(
          WindowDecorationsMode::Auto,
          DesktopDecorationPolicy::PreferServerSide,
          ToplevelDecorationMode::ServerSide
      );
      TEST_CHECK(withServer.requestedPreference == ToplevelDecorationPreference::ServerSide);
      TEST_CHECK(!withServer.showClientDecorationStrip);

      const auto withoutServer = filemanager::resolveWindowDecorations(
          WindowDecorationsMode::Auto,
          DesktopDecorationPolicy::PreferServerSide,
          ToplevelDecorationMode::ClientSide
      );
      TEST_CHECK(withoutServer.requestedPreference == ToplevelDecorationPreference::ServerSide);
      TEST_CHECK(withoutServer.showClientDecorationStrip);
    }

    // Auto on GNOME: requests client-side and shows Files strip unless compositor forces
    // server-side.
    {
      const auto client = filemanager::resolveWindowDecorations(
          WindowDecorationsMode::Auto,
          DesktopDecorationPolicy::PreferClientSide,
          ToplevelDecorationMode::ClientSide
      );
      TEST_CHECK(client.requestedPreference == ToplevelDecorationPreference::ClientSide);
      TEST_CHECK(client.showClientDecorationStrip);

      const auto forcedServer = filemanager::resolveWindowDecorations(
          WindowDecorationsMode::Auto,
          DesktopDecorationPolicy::PreferClientSide,
          ToplevelDecorationMode::ServerSide
      );
      TEST_CHECK(forcedServer.requestedPreference == ToplevelDecorationPreference::ClientSide);
      TEST_CHECK(!forcedServer.showClientDecorationStrip);
    }

    // Auto on tiling compositors: frameless, requests client-side and hides Files strip.
    {
      const auto tiling = filemanager::resolveWindowDecorations(
          WindowDecorationsMode::Auto,
          DesktopDecorationPolicy::Frameless,
          ToplevelDecorationMode::Unknown
      );
      TEST_CHECK(tiling.requestedPreference == ToplevelDecorationPreference::ClientSide);
      TEST_CHECK(!tiling.showClientDecorationStrip);
    }

    // On: requests server-side; shows Files strip only when compositor does not provide
    // server-side.
    {
      const auto onServer = filemanager::resolveWindowDecorations(
          WindowDecorationsMode::On,
          DesktopDecorationPolicy::Frameless,
          ToplevelDecorationMode::ServerSide
      );
      TEST_CHECK(onServer.requestedPreference == ToplevelDecorationPreference::ServerSide);
      TEST_CHECK(!onServer.showClientDecorationStrip);

      const auto onClient = filemanager::resolveWindowDecorations(
          WindowDecorationsMode::On,
          DesktopDecorationPolicy::Frameless,
          ToplevelDecorationMode::ClientSide
      );
      TEST_CHECK(onClient.requestedPreference == ToplevelDecorationPreference::ServerSide);
      TEST_CHECK(onClient.showClientDecorationStrip);
    }

    // Off: requests client-side and keeps Files strip hidden even if compositor enforces
    // server-side.
    {
      const auto off = filemanager::resolveWindowDecorations(
          WindowDecorationsMode::Off,
          DesktopDecorationPolicy::PreferServerSide,
          ToplevelDecorationMode::ServerSide
      );
      TEST_CHECK(off.requestedPreference == ToplevelDecorationPreference::ClientSide);
      TEST_CHECK(!off.showClientDecorationStrip);
    }
  }

  void testPreferencePersistenceAndSchema() {
    const nythera::test::ScopedTestEnv env({.prefix = "files-window-decorations"});
    ConfigService shell(ConfigService::SettingsAccess::InheritanceOnly);
    {
      FileManagerSettings settings(shell);
      TEST_CHECK(settings.windowDecorationsMode() == WindowDecorationsMode::Auto);
      TEST_CHECK(settings.setWindowDecorationsMode(WindowDecorationsMode::On));
      TEST_CHECK(settings.windowDecorationsMode() == WindowDecorationsMode::On);
      TEST_CHECK(settings.setWindowDecorationsMode(WindowDecorationsMode::Off));
      TEST_CHECK(settings.windowDecorationsMode() == WindowDecorationsMode::Off);
    }

    {
      FileManagerSettings reopened(shell);
      TEST_CHECK(reopened.windowDecorationsMode() == WindowDecorationsMode::Off);
      TEST_CHECK(reopened.setWindowDecorationsMode(WindowDecorationsMode::Auto));
      TEST_CHECK(reopened.windowDecorationsMode() == WindowDecorationsMode::Auto);
    }

    const fs::path badConfigPath = env.config() / "nythera" / "files" / "config.toml";
    fs::create_directories(badConfigPath.parent_path());
    {
      std::ofstream out(badConfigPath);
      TEST_CHECK(out << "[files]\nwindow_decorations = \"bogus\"\n");
    }
    bool sawProblem = false;
    FileManagerSettings invalid(shell);
    invalid.setProblemCallback([&](const auto&, const auto&) { sawProblem = true; });
    TEST_CHECK(sawProblem);
    TEST_CHECK(invalid.windowDecorationsMode() == WindowDecorationsMode::Auto);
  }

} // namespace

int main() {
  testDesktopDetection();
  testResolutionMatrix();
  testPreferencePersistenceAndSchema();
  return 0;
}
