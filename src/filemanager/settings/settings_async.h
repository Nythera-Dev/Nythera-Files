#pragma once

#include <functional>
#include <gio/gio.h>
#include <memory>
#include <type_traits>
#include <utility>

namespace filemanager {

  template <typename Work, typename Completion>
  void runSettingsWork(Work work, Completion complete) {
    using Result = std::invoke_result_t<Work>;
    auto* task = g_task_new(
        nullptr,
        nullptr,
        +[](GObject*, GAsyncResult* result, gpointer data) {
          const std::unique_ptr<Completion> callback(static_cast<Completion*>(data));
          std::unique_ptr<Result> value(
              static_cast<Result*>(g_task_propagate_pointer(G_TASK(result), nullptr))
          );
          (*callback)(std::move(*value));
        },
        new Completion(std::move(complete))
    );
    g_task_set_task_data(
        task,
        new Work(std::move(work)),
        +[](gpointer data) { delete static_cast<Work*>(data); }
    );
    g_task_run_in_thread(
        task,
        +[](GTask* worker, gpointer, gpointer data, GCancellable*) {
          auto* result = new Result((*static_cast<Work*>(data))());
          g_task_return_pointer(
              worker,
              result,
              +[](gpointer value) { delete static_cast<Result*>(value); }
          );
        }
    );
    g_object_unref(task);
  }

  inline void postSettingsResult(std::function<void()> callback) {
    g_idle_add_full(
        G_PRIORITY_DEFAULT,
        +[](gpointer data) -> gboolean {
          (*static_cast<std::function<void()>*>(data))();
          return G_SOURCE_REMOVE;
        },
        new std::function<void()>(std::move(callback)),
        +[](gpointer data) { delete static_cast<std::function<void()>*>(data); }
    );
  }

} // namespace filemanager
