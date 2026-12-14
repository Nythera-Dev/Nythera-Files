#include "filemanager/app/file_manager_bus.h"

#include "filemanager/app/instance_coordinator.h"

#include <utility>

namespace filemanager {
  namespace {
    constexpr auto kInterface = "org.freedesktop.FileManager1";
    constexpr auto kObjectPath = "/org/freedesktop/FileManager1";
    constexpr auto kIntrospection = R"xml(
<node>
  <interface name="org.freedesktop.FileManager1">
    <method name="ShowFolders">
      <arg type="as" direction="in"/>
      <arg type="s" direction="in"/>
    </method>
    <method name="ShowItems">
      <arg type="as" direction="in"/>
      <arg type="s" direction="in"/>
    </method>
  </interface>
</node>
)xml";
  } // namespace

  FileManagerBus::~FileManagerBus() { stop(); }

  bool FileManagerBus::isDefaultDirectoryHandler() {
    g_autoptr(GAppInfo) app = g_app_info_get_default_for_type("inode/directory", FALSE);
    const std::string_view id = app && g_app_info_get_id(app) ? g_app_info_get_id(app) : "";
    return id == "dev.nythera.FileManager.desktop" || id == "dev.nythera.Files.Dev.desktop";
  }

  bool FileManagerBus::start(GDBusConnection* connection, OpenPaths callback) {
    static constexpr GDBusInterfaceVTable vtable{
        .method_call = [](GDBusConnection*,
                          const char*,
                          const char*,
                          const char*,
                          const char* method,
                          GVariant* parameters,
                          GDBusMethodInvocation* invocation,
                          gpointer data) {
          auto& self = *static_cast<FileManagerBus*>(data);
          const bool reveal = std::string_view(method) == "ShowItems";
          g_autofree const gchar** uris = nullptr;
          const gchar* token = nullptr;
          g_variant_get(parameters, "(^a&s&s)", &uris, &token);
          std::vector<std::filesystem::path> paths;
          for (auto* uri = uris; *uri; ++uri) {
            g_autofree gchar* host = nullptr;
            g_autofree gchar* filename = g_filename_from_uri(*uri, &host, nullptr);
            if (!filename || (host && *host && g_ascii_strcasecmp(host, "localhost") != 0))
              continue;
            auto path = std::filesystem::path(filename).lexically_normal();
            if (path != path.root_path() && !path.has_filename())
              path = path.parent_path();
            if (path.is_absolute())
              paths.push_back(std::move(path));
          }
          if (paths.empty() && *uris) {
            g_dbus_method_invocation_return_error_literal(
                invocation,
                G_DBUS_ERROR,
                G_DBUS_ERROR_INVALID_ARGS,
                "No supported local file URIs"
            );
            return;
          }
          const std::string_view activationToken =
              InstanceCoordinator::isValidActivationToken(token) ? token : "";
          if (!paths.empty() && !self.m_openPaths(reveal, paths, activationToken)) {
            g_dbus_method_invocation_return_error_literal(
                invocation,
                G_DBUS_ERROR,
                G_DBUS_ERROR_FAILED,
                "No requested location could be opened"
            );
            return;
          }
          g_dbus_method_invocation_return_value(invocation, nullptr);
        },
    };
    g_autoptr(GDBusNodeInfo) info = g_dbus_node_info_new_for_xml(kIntrospection, nullptr);
    m_registration = g_dbus_connection_register_object(
        connection,
        kObjectPath,
        info->interfaces[0],
        &vtable,
        this,
        nullptr,
        nullptr
    );
    if (!m_registration)
      return false;
    m_openPaths = std::move(callback);
    m_connection = G_DBUS_CONNECTION(g_object_ref(connection));
    // Let an existing provider finish using the name. The bus grants it to us when released.
    m_nameOwner = g_bus_own_name_on_connection(
        connection,
        kInterface,
        G_BUS_NAME_OWNER_FLAGS_NONE,
        nullptr,
        nullptr,
        nullptr,
        nullptr
    );
    return true;
  }

  void FileManagerBus::stop() {
    if (m_nameOwner)
      g_bus_unown_name(std::exchange(m_nameOwner, 0));
    if (m_registration)
      g_dbus_connection_unregister_object(m_connection, std::exchange(m_registration, 0));
    g_clear_object(&m_connection);
  }
} // namespace filemanager
