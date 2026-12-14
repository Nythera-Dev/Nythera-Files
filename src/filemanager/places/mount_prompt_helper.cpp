#include "filemanager/places/mount_prompt_helper.h"

#include <algorithm>

namespace filemanager {
  namespace {

    void handleAskPassword(
        GMountOperation* operation,
        const MountPromptCallbacks& callbacks,
        GAskPasswordFlags flags,
        std::string user,
        std::string domain,
        unsigned step
    ) {
      auto prompt = std::shared_ptr<GMountOperation>(
          G_MOUNT_OPERATION(g_object_ref(operation)),
          g_object_unref
      );
      if (step == 0 && (flags & G_ASK_PASSWORD_NEED_USERNAME) && callbacks.onTextPrompt) {
        callbacks.onTextPrompt(
            "Mount authentication",
            "Username (leave blank to use " + user + ")",
            false,
            [prompt, callbacks, flags, user, domain](auto value) {
              if (!value) {
                g_mount_operation_reply(prompt.get(), G_MOUNT_OPERATION_ABORTED);
                return;
              }
              handleAskPassword(
                  prompt.get(),
                  callbacks,
                  flags,
                  value->empty() ? user : *value,
                  domain,
                  1
              );
            }
        );
        return;
      }
      if (step <= 1 && (flags & G_ASK_PASSWORD_NEED_DOMAIN) && callbacks.onTextPrompt) {
        callbacks.onTextPrompt(
            "Mount authentication",
            "Domain (leave blank to use " + domain + ")",
            false,
            [prompt, callbacks, flags, user, domain](auto value) {
              if (!value) {
                g_mount_operation_reply(prompt.get(), G_MOUNT_OPERATION_ABORTED);
                return;
              }
              handleAskPassword(
                  prompt.get(),
                  callbacks,
                  flags,
                  user,
                  value->empty() ? domain : *value,
                  2
              );
            }
        );
        return;
      }
      g_mount_operation_set_username(operation, user.c_str());
      g_mount_operation_set_domain(operation, domain.c_str());
      g_mount_operation_set_password_save(operation, G_PASSWORD_SAVE_NEVER);
      if ((flags & G_ASK_PASSWORD_NEED_PASSWORD) && callbacks.onTextPrompt) {
        callbacks.onTextPrompt("Mount authentication", "Password", true, [prompt](auto value) {
          if (!value) {
            g_mount_operation_reply(prompt.get(), G_MOUNT_OPERATION_ABORTED);
            return;
          }
          g_mount_operation_set_password(prompt.get(), value->c_str());
          std::fill(value->begin(), value->end(), '\0');
          g_mount_operation_reply(prompt.get(), G_MOUNT_OPERATION_HANDLED);
        });
      } else if (flags & G_ASK_PASSWORD_NEED_PASSWORD) {
        g_mount_operation_reply(operation, G_MOUNT_OPERATION_ABORTED);
      } else {
        g_mount_operation_reply(operation, G_MOUNT_OPERATION_HANDLED);
      }
    }

  } // namespace

  std::shared_ptr<GMountOperation> createMountPromptOperation(MountPromptCallbacks callbacks) {
    auto state = std::make_shared<MountPromptCallbacks>(std::move(callbacks));
    GMountOperation* raw = g_mount_operation_new();
    std::shared_ptr<GMountOperation> prompt(raw, g_object_unref);
    g_object_set_data_full(
        G_OBJECT(raw),
        "nythera-mount-prompt-state",
        new std::shared_ptr<MountPromptCallbacks>(state),
        [](gpointer data) { delete static_cast<std::shared_ptr<MountPromptCallbacks>*>(data); }
    );

    g_signal_connect(
        raw,
        "ask-password",
        G_CALLBACK((+[](GMountOperation* op,
                        const char*,
                        const char* user,
                        const char* domain,
                        GAskPasswordFlags flags,
                        gpointer data) {
          const auto* cb = static_cast<std::shared_ptr<MountPromptCallbacks>*>(data);
          // The base handler would queue an UNHANDLED reply before the dialog closes.
          g_signal_stop_emission_by_name(op, "ask-password");
          handleAskPassword(op, **cb, flags, user ? user : "", domain ? domain : "", 0);
        })),
        g_object_get_data(G_OBJECT(raw), "nythera-mount-prompt-state")
    );

    g_signal_connect(
        raw,
        "ask-question",
        G_CALLBACK((+[](GMountOperation* op,
                        const char* message,
                        const char* const* choices,
                        gpointer data) {
          g_signal_stop_emission_by_name(op, "ask-question");
          const auto* cb = static_cast<std::shared_ptr<MountPromptCallbacks>*>(data);
          auto retained =
              std::shared_ptr<GMountOperation>(G_MOUNT_OPERATION(g_object_ref(op)), g_object_unref);
          if (!(*cb)->onShowDialog) {
            g_mount_operation_reply(op, G_MOUNT_OPERATION_ABORTED);
            return;
          }
          std::vector<std::pair<std::string, int>> actions;
          for (int i = 0; choices && choices[i]; ++i)
            actions.emplace_back(choices[i], i);
          (*cb)->onShowDialog(
              "Device operation",
              message ? message : "Choose an action",
              std::move(actions),
              [retained](int choice) {
                if (choice < 0)
                  g_mount_operation_reply(retained.get(), G_MOUNT_OPERATION_ABORTED);
                else {
                  g_mount_operation_set_choice(retained.get(), choice);
                  g_mount_operation_reply(retained.get(), G_MOUNT_OPERATION_HANDLED);
                }
              }
          );
        })),
        g_object_get_data(G_OBJECT(raw), "nythera-mount-prompt-state")
    );

    // Busy-device requests never offer to force removal or terminate processes.
    g_signal_connect(
        raw,
        "show-processes",
        G_CALLBACK((+[](GMountOperation* op, const char*, GArray*, const char* const*, gpointer) {
          g_signal_stop_emission_by_name(op, "show-processes");
          g_object_set_data(G_OBJECT(op), "nythera-busy", GINT_TO_POINTER(1));
          g_mount_operation_reply(op, G_MOUNT_OPERATION_ABORTED);
        })),
        nullptr
    );

    return prompt;
  }

} // namespace filemanager
