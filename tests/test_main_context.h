#pragma once

#include "test_check.h"

#include <chrono>
#include <glib.h>
#include <source_location>
#include <thread>

namespace nythera::test {

  template <typename Predicate>
  void pumpUntil(
      Predicate&& predicate,
      int timeoutMs = 5000,
      std::source_location caller = std::source_location::current()
  ) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (!predicate() && std::chrono::steady_clock::now() < deadline) {
      if (!g_main_context_iteration(nullptr, FALSE))
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (!predicate())
      g_printerr("Timed out at %s:%u\n", caller.file_name(), caller.line());
    TEST_CHECK(predicate());
    while (g_main_context_iteration(nullptr, FALSE)) {
    }
  }

  inline void drainMainContext(int rounds = 10) {
    for (int i = 0; i < rounds; ++i) {
      while (g_main_context_iteration(nullptr, FALSE)) {
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    while (g_main_context_iteration(nullptr, FALSE)) {
    }
  }

  inline void pumpMs(guint ms) {
    bool elapsed = false;
    g_timeout_add(
        ms,
        [](gpointer data) -> gboolean {
          *static_cast<bool*>(data) = true;
          return G_SOURCE_REMOVE;
        },
        &elapsed
    );
    while (!elapsed)
      g_main_context_iteration(nullptr, TRUE);
    while (g_main_context_iteration(nullptr, FALSE)) {
    }
  }

} // namespace nythera::test
