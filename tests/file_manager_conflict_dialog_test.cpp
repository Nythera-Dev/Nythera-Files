#include "filemanager/app/file_manager.h"
#include "filemanager/dialogs/conflict_dialog_controller.h"
#include "render/scene/input_area.h"
#include "test_isolation.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"
#include "ui/dialogs/file_icon.h"
#include "util/file_utils.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <gio/gio.h>
#include <linux/input-event-codes.h>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

class FileManagerTestAccess {
public:
  static bool waitFor(const std::function<bool()>& pred) {
    struct Wait {
      const std::function<bool()>& pred;
      GMainLoop* loop;
      bool matched = false;
      std::chrono::steady_clock::time_point deadline =
          std::chrono::steady_clock::now() + std::chrono::seconds(5);
    } wait{pred, g_main_loop_new(nullptr, false)};
    g_timeout_add(
        1,
        [](gpointer data) -> gboolean {
          auto& state = *static_cast<Wait*>(data);
          state.matched = state.pred();
          if (state.matched || std::chrono::steady_clock::now() >= state.deadline) {
            g_main_loop_quit(state.loop);
            return G_SOURCE_REMOVE;
          }
          return G_SOURCE_CONTINUE;
        },
        &wait
    );
    g_main_loop_run(wait.loop);
    g_main_loop_unref(wait.loop);
    return wait.matched;
  }

  static std::string readFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
  }

  static void writeFile(const std::filesystem::path& path, const std::string& content) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << content;
    TEST_CHECK(out.good());
  }

  static void collectLabels(const Node* node, std::vector<std::string>& out) {
    if (node == nullptr)
      return;
    if (const auto* label = dynamic_cast<const Label*>(node))
      out.push_back(label->text());
    for (const auto& child : node->children())
      collectLabels(child.get(), out);
  }

  template <typename Control> static const Control* findControl(const Node& node) {
    if (const auto* control = dynamic_cast<const Control*>(&node))
      return control;
    for (const auto& child : node.children()) {
      if (const auto* control = findControl<Control>(*child))
        return control;
    }
    return nullptr;
  }

  static void buildKeepBothDialog(
      filemanager::ModalDialogHost& dialog,
      const FileManager::ConflictDialogData& data,
      std::function<void(int, std::string)> respond
  ) {
    dialog.m_presentToplevelForTest = [](auto&, auto*, auto) {};
    dialog.m_conflictController->present(data, false, nullptr, std::move(respond));
  }

  static bool rejectsName(filemanager::ModalDialogHost& dialog, std::string_view name) {
    dialog.m_conflictController->m_alternativeNameInput->setValue(name);
    dialog.closeDialog(2);
    return dialog.m_conflictController->m_alternativeNameInput->invalid() && !dialog.m_closeQueued;
  }

  static void run(const nythera::test::ScopedTestEnv& env) {
    TEST_CHECK(nythera::test::isPathWithinRoot(FileUtils::stateDir(), env.root()));
    TEST_CHECK(nythera::test::isPathWithinRoot(FileUtils::configDir(), env.root()));
    {
      GError* busError = nullptr;
      GDBusConnection* bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &busError);
      TEST_CHECK(bus == nullptr);
      g_clear_error(&busError);
    }

    const auto& root = env.work();
    {
      FileManager manager(root.string());
      auto& dialog = manager.m_modalDialog;
      dialog.m_presentToplevelForTest = [](auto&, auto*, auto) {};
      using filemanager::DialogChoiceStyle;
      using filemanager::DialogStyle;
      bool discarded = true;
      dialog.showDialog(
          "Custom warning",
          "Test warning",
          {{"Dismiss", 0, DialogChoiceStyle::Cancel},
           {"Remove", 1, DialogChoiceStyle::Destructive}},
          [&](int) { discarded = false; },
          nullptr,
          std::nullopt,
          DialogStyle::Warning
      );
      TEST_CHECK(dialog.m_deleteWarning);
      const auto& pair = dialog.m_footer->children().back()->children().back();
      TEST_CHECK(pair->children().size() == 2);
      auto* dismiss = dynamic_cast<Button*>(pair->children().front().get());
      auto* remove = dynamic_cast<Button*>(pair->children().back().get());
      TEST_CHECK(dismiss && dialog.focusedArea() == dismiss->inputArea());
      TEST_CHECK(remove && remove->variant() == ButtonVariant::DestructiveCapsule);
      dialog.closeDialog(1);
      dialog.forceCloseImmediate();

      std::optional<int> response;
      dialog.showDialog("Permanently delete?", "Plain dialog", {{"Delete", 1}}, [&](int choice) {
        response = choice;
      });
      TEST_CHECK(!dialog.m_deleteWarning);
      const auto& plainButtons = dialog.m_footer->children().back()->children();
      auto* plain = dynamic_cast<Button*>(plainButtons.back().get());
      TEST_CHECK(
          plain
          && plain->variant() == ButtonVariant::SingleActionCapsule
          && plain->hasBackgroundFill()
      );
      dialog.closeDialog(1);
      TEST_CHECK(waitFor([&] { return response.has_value(); }));
      TEST_CHECK(discarded && *response == 1);
    }

    // 1. Display sanitization escapes control chars and Unicode bidi overrides while keeping normal
    // Unicode.
    {
      const std::string sanitized = FileManager::sanitizeConflictDisplayText(
          "evil\n\nFolder\r\t\xE2\x80\xAE"
          "fdp.exe | résumé 日本語 🚀"
      );
      TEST_CHECK(!sanitized.contains('\n'));
      TEST_CHECK(!sanitized.contains('\r'));
      TEST_CHECK(sanitized.contains("\\n\\nFolder\\r\\t"));
      TEST_CHECK(sanitized.contains("<U+202E>"));
      TEST_CHECK(sanitized.contains("résumé 日本語 🚀"));
    }

    const auto srcDir = root / "src";
    const auto dstDir = root / "dst";
    std::filesystem::create_directory(srcDir);
    std::filesystem::create_directory(dstDir);

    // Adversarial filename with double newlines, carriage return, fake "Folder" metadata,
    // fake path text, Unicode bidi override (U+202E), and delimiter-like characters.
    const std::string evilName = "report\n\nFolder\r\nfake-dest-path | \xE2\x80\xAE"
                                 "txt.sh";
    const std::string unicodeName = "café\nline2\r·日本語.txt";

    // 2. Structured conflict data and buildDialog() card verification + Replace decision.
    {
      const auto srcFile = srcDir / evilName;
      const auto dstFile = dstDir / evilName;
      writeFile(srcFile, "NEW_EVIL_CONTENT");
      writeFile(dstFile, "OLD_EVIL_CONTENT");

      FileManager manager(dstDir.string());
      std::optional<FileManager::ConflictDialogData> captured;
      bool dialogChecksOk = true;
      manager.m_modalDialog.m_conflictController->m_conflictDialogHook =
          [&](const FileManager::ConflictDialogData& data, bool, const auto& respond) {
            captured = data;
            // Build the actual dialog widget tree from the structured conflict data to verify no
            // card corruption.
            buildKeepBothDialog(manager.m_modalDialog, data, [](int, const std::string&) {});
            dialogChecksOk = dialogChecksOk && manager.m_modalDialog.m_cards.size() == 2;
            std::vector<std::string> incomingLabels;
            std::vector<std::string> existingLabels;
            if (manager.m_modalDialog.m_cards.size() == 2) {
              collectLabels(manager.m_modalDialog.m_cards[0], incomingLabels);
              collectLabels(manager.m_modalDialog.m_cards[1], existingLabels);
            }
            dialogChecksOk = dialogChecksOk
                && !incomingLabels.empty()
                && incomingLabels.front() == "INCOMING ITEM";
            dialogChecksOk = dialogChecksOk
                && !existingLabels.empty()
                && existingLabels.front() == "EXISTING DESTINATION";
            if (!incomingLabels.empty()) {
              dialogChecksOk = dialogChecksOk
                  && incomingLabels.back().contains(
                      FileManager::sanitizeConflictDisplayText(srcFile.string())
                  );
            }
            if (!existingLabels.empty()) {
              dialogChecksOk = dialogChecksOk
                  && existingLabels.back().contains(
                      FileManager::sanitizeConflictDisplayText(dstFile.string())
                  );
              dialogChecksOk = dialogChecksOk && !existingLabels.back().contains('\r');
              dialogChecksOk = dialogChecksOk && !existingLabels.back().contains("\n\n");
            }
            manager.m_modalDialog.forceCloseImmediate();

            respond(1, {}); // Replace
            return true;
          };

      const auto opId = manager.m_operations.copy({srcFile.string()}, dstDir.string());
      TEST_CHECK(opId != 0);
      TEST_CHECK(waitFor([&] {
        const auto ops = manager.m_operations.operations();
        return !ops.empty() && ops.back().id == opId && ops.back().finished;
      }));

      TEST_CHECK(dialogChecksOk);
      TEST_CHECK(captured.has_value());
      TEST_CHECK(captured->kind == FileManager::ConflictDialogKind::File);
      TEST_CHECK(captured->incoming.name == evilName);
      TEST_CHECK(captured->incoming.path == srcFile);
      TEST_CHECK(!captured->incoming.isDirectory);
      TEST_CHECK(captured->existing.name == evilName);
      TEST_CHECK(captured->existing.path == dstFile);
      TEST_CHECK(!captured->existing.isDirectory);
      TEST_CHECK(readFile(dstFile) == "NEW_EVIL_CONTENT");
    }

    // 3. Skip decision leaves the exact adversarial destination untouched.
    {
      const auto srcFile = srcDir / evilName;
      const auto dstFile = dstDir / evilName;
      writeFile(srcFile, "SHOULD_NOT_OVERWRITE");
      writeFile(dstFile, "KEEP_ME");

      FileManager manager(dstDir.string());
      bool namesMatched = true;
      manager.m_modalDialog.m_conflictController->m_conflictDialogHook =
          [&](const FileManager::ConflictDialogData& data, bool, const auto& respond) {
            namesMatched = namesMatched
                && data.incoming.path.filename().string() == data.existing.path.filename().string();
            respond(3, {}); // Skip
            return true;
          };

      const auto opId = manager.m_operations.copy({srcFile.string()}, dstDir.string());
      TEST_CHECK(opId != 0);
      TEST_CHECK(waitFor([&] {
        const auto ops = manager.m_operations.operations();
        return !ops.empty() && ops.back().id == opId && ops.back().finished;
      }));
      TEST_CHECK(namesMatched);
      TEST_CHECK(readFile(dstFile) == "KEEP_ME");
    }

    // 4. Rename (Keep Both) decision with explicit alternative name preserves existing destination.
    {
      const auto srcFile = srcDir / evilName;
      const auto dstFile = dstDir / evilName;
      const auto renamedDst = dstDir / "renamed-safe.txt";
      const auto occupied = dstDir / "occupied.txt";
      writeFile(srcFile, "RENAMED_PAYLOAD");
      writeFile(dstFile, "ORIGINAL_PAYLOAD");
      writeFile(occupied, "KEEP_OCCUPIED");

      FileManager manager(dstDir.string());
      bool rejectedNames = false;
      manager.m_modalDialog.m_conflictController->m_conflictDialogHook =
          [&](const FileManager::ConflictDialogData& data, bool, auto respond) {
            auto& dialog = manager.m_modalDialog;
            buildKeepBothDialog(dialog, data, std::move(respond));
            rejectedNames = rejectsName(dialog, "../escape")
                && rejectsName(dialog, occupied.filename().string());
            dialog.m_conflictController->m_alternativeNameInput->setValue(
                renamedDst.filename().string()
            );
            dialog.closeDialog(2);
            return true;
          };

      const auto opId = manager.m_operations.copy({srcFile.string()}, dstDir.string());
      TEST_CHECK(opId != 0);
      TEST_CHECK(waitFor([&] {
        const auto ops = manager.m_operations.operations();
        return !ops.empty() && ops.back().id == opId && ops.back().finished;
      }));
      TEST_CHECK(rejectedNames);
      TEST_CHECK(readFile(dstFile) == "ORIGINAL_PAYLOAD");
      TEST_CHECK(std::filesystem::exists(renamedDst));
      TEST_CHECK(readFile(renamedDst) == "RENAMED_PAYLOAD");
    }

    // The executor captures the conflict before the GUI loses path access.
    // The existing dialog submits a lexical name, then the executor checks it.
    {
      const auto protectedDir = root / "protected";
      std::filesystem::create_directory(protectedDir);
      const auto srcFile = srcDir / "protected.txt";
      const auto dstFile = protectedDir / srcFile.filename();
      const auto occupied = protectedDir / "occupied.txt";
      writeFile(srcFile, "INCOMING LARGER");
      writeFile(dstFile, "old");
      writeFile(occupied, "KEEP_OCCUPIED");
      std::filesystem::last_write_time(
          dstFile,
          std::filesystem::last_write_time(srcFile) - std::chrono::hours(1)
      );

      FileManager manager(dstDir.string());
      auto& dialog = manager.m_modalDialog;
      using filemanager::ConflictPathAccess;
      const auto resolve = dialog.makeConflictResolver(ConflictPathAccess::ExecutorOnly);
      manager.m_operations.setConflictResolver([&, resolve](
                                                   const auto& source,
                                                   const auto& destination,
                                                   bool hasRemaining,
                                                   const auto& metadata,
                                                   GCancellable* cancellable
                                               ) {
        if (::chmod(protectedDir.c_str(), 0000) != 0)
          return FileOperationManager::ConflictDecision{};
        const auto restore =
            nythera::test::makeScopeExit([&] { ::chmod(protectedDir.c_str(), 0700); });
        return resolve(source, destination, hasRemaining, metadata, cancellable);
      });
      std::optional<FileManager::ConflictDialogData> captured;
      bool accessDenied = false;
      bool iconUsesMetadataOnly = false;
      bool suggested = false;
      bool rejected = false;
      bool accepted = false;
      dialog.m_conflictController->m_conflictDialogHook =
          [&](const FileManager::ConflictDialogData& data, bool, auto respond) {
            captured = data;
            std::error_code error;
            const bool visible = std::filesystem::exists(occupied, error);
            accessDenied = !visible && error == std::errc::permission_denied;
            buildKeepBothDialog(dialog, data, std::move(respond));
            const auto* icon = findControl<FileIcon>(*dialog.m_cards.back());
            iconUsesMetadataOnly = icon && !icon->allowFilesystemQueries();
            const auto* suggest =
                findControl<Button>(*dialog.m_conflictController->m_alternativeNameInput->parent());
            if (suggest) {
              auto* area = suggest->inputArea();
              area->setSize(10.0F, 10.0F);
              const auto click = [&] {
                area->dispatchPress(1.0F, 1.0F, BTN_LEFT, true);
                area->dispatchPress(1.0F, 1.0F, BTN_LEFT, false);
              };
              click();
              suggested = dialog.m_conflictController->m_alternativeNameInput->value()
                  == "protected (copy).txt";
              click();
              suggested = suggested
                  && dialog.m_conflictController->m_alternativeNameInput->value()
                      == "protected (copy 2).txt";
            }
            rejected = rejectsName(dialog, "..") && rejectsName(dialog, "folder/name");
            dialog.m_conflictController->m_alternativeNameInput->setValue(
                occupied.filename().string()
            );
            dialog.closeDialog(2);
            accepted = dialog.m_closeQueued;
            return true;
          };

      const auto opId = manager.m_operations.copy({srcFile.string()}, protectedDir.string());
      TEST_CHECK(opId != 0);
      TEST_CHECK(waitFor([&] { return manager.m_operations.operations().back().finished; }));
      TEST_CHECK(captured.has_value());
      TEST_CHECK(accessDenied || ::geteuid() == 0);
      TEST_CHECK(captured->pathAccess == ConflictPathAccess::ExecutorOnly);
      TEST_CHECK(captured->kind == FileManager::ConflictDialogKind::File);
      TEST_CHECK(captured->existing.path == dstFile);
      TEST_CHECK(captured->existing.metadata.contains("3 bytes · Modified"));
      TEST_CHECK(captured->comparisonSummary == "Incoming file is larger · Incoming item is newer");
      TEST_CHECK(iconUsesMetadataOnly);
      TEST_CHECK(suggested);
      TEST_CHECK(rejected);
      TEST_CHECK(accepted);
      const auto& operation = manager.m_operations.operations().back();
      TEST_CHECK(!operation.succeeded && !operation.mutated);
      TEST_CHECK(
          operation.status.starts_with("The alternative name already exists in the destination")
      );
      TEST_CHECK(readFile(dstFile) == "old");
      TEST_CHECK(readFile(occupied) == "KEEP_OCCUPIED");
    }

    // 5. Apply to All (Replace all = choice 11) resolves multiple adversarial conflicts with one
    // prompt.
    {
      const auto src1 = srcDir / evilName;
      const auto dst1 = dstDir / evilName;
      const auto src2 = srcDir / unicodeName;
      const auto dst2 = dstDir / unicodeName;
      writeFile(src1, "BATCH_NEW_1");
      writeFile(dst1, "BATCH_OLD_1");
      writeFile(src2, "BATCH_NEW_2");
      writeFile(dst2, "BATCH_OLD_2");

      FileManager manager(dstDir.string());
      int prompts = 0;
      bool sawRemaining = true;
      manager.m_modalDialog.m_conflictController->m_conflictDialogHook =
          [&](const FileManager::ConflictDialogData&, bool hasRemaining, const auto& respond) {
            ++prompts;
            sawRemaining = sawRemaining && hasRemaining;
            respond(11, {}); // Replace + Apply to All
            return true;
          };

      const auto opId = manager.m_operations.copy({src1.string(), src2.string()}, dstDir.string());
      TEST_CHECK(opId != 0);
      TEST_CHECK(waitFor([&] {
        const auto ops = manager.m_operations.operations();
        return !ops.empty() && ops.back().id == opId && ops.back().finished;
      }));
      TEST_CHECK(prompts == 1 && sawRemaining);
      TEST_CHECK(readFile(dst1) == "BATCH_NEW_1");
      TEST_CHECK(readFile(dst2) == "BATCH_NEW_2");
    }

    // 6. Cancellation while a conflict dialogue is pending completes cleanly without modifying
    // destination.
    {
      const auto srcFile = srcDir / evilName;
      const auto dstFile = dstDir / evilName;
      writeFile(srcFile, "CANCEL_NEW");
      writeFile(dstFile, "CANCEL_KEEP");

      FileManager manager(dstDir.string());
      auto& dialog = manager.m_modalDialog;
      dialog.m_presentToplevelForTest = [](auto&, auto*, auto) {};

      const auto opId = manager.m_operations.copy({srcFile.string()}, dstDir.string());
      TEST_CHECK(opId != 0);
      TEST_CHECK(waitFor([&] { return dialog.isOpen(); }));
      manager.m_operations.cancel(opId);
      TEST_CHECK(waitFor([&] {
        const auto ops = manager.m_operations.operations();
        return !ops.empty() && ops.back().id == opId && ops.back().finished;
      }));
      TEST_CHECK(waitFor([&] { return !dialog.isOpen(); }));
      TEST_CHECK(readFile(dstFile) == "CANCEL_KEEP");
    }

    // 7. Destroying FileManager while a conflict dialogue is pending does not deadlock or UAF.
    {
      const auto srcFile = srcDir / evilName;
      const auto dstFile = dstDir / evilName;
      writeFile(srcFile, "DESTROY_NEW");
      writeFile(dstFile, "DESTROY_KEEP");

      std::function<void(int, std::string)> lateRespond;
      {
        auto transient = std::make_unique<FileManager>(dstDir.string());
        transient->m_modalDialog.m_conflictController->m_conflictDialogHook =
            [&](const FileManager::ConflictDialogData&, bool, auto respond) {
              lateRespond = std::move(respond);
              return true;
            };
        const auto opId = transient->m_operations.copy({srcFile.string()}, dstDir.string());
        TEST_CHECK(opId != 0);
        TEST_CHECK(waitFor([&] { return static_cast<bool>(lateRespond); }));
      }
      TEST_CHECK(readFile(dstFile) == "DESTROY_KEEP");
      lateRespond(1, {});
    }

    // 8. Non-conflict UI surfaces (status bar, symlink target, breadcrumbs) sanitize control/bidi
    //    characters for display while preserving exact underlying filesystem paths.
    {
      const std::string trickyDirName = "dir\n\xE2\x80\xAE"
                                        "spoof";
      const std::string trickyFileName = "doc\r\n\xE2\x80\xA8\xE2\x80\xAE"
                                         "fdp.exe";
      const auto trickyDir = root / trickyDirName;
      const auto trickyFile = trickyDir / trickyFileName;
      std::filesystem::create_directory(trickyDir);
      writeFile(trickyFile, "exact");

      Label statusPrimary, statusDetail;
      filemanager::AddressBar breadcrumbBar;
      FileManager manager(trickyDir.string());
      manager.m_status.m_statusLabel = &statusPrimary;
      manager.m_status.m_statusDetailLabel = &statusDetail;
      manager.m_navigation.m_addressBar = &breadcrumbBar;
      auto& tab = manager.activeTab();
      auto& session = tab.session;
      session.m_path = trickyDir;
      session.entries() = {
          FileEntry{.name = trickyFileName, .absPath = trickyFile, .isDir = false, .size = 5},
      };
      tab.setSelection({trickyFile.string()}, std::nullopt, std::nullopt);
      tab.m_selectionInfo = FileManager::SelectionInfo{
          .path = trickyFile,
          .type = "Plain text document (symbolic link)",
          .target = (trickyDir
                     / "target\n\xE2\x80\xAE"
                       "txt")
                        .string(),
          .symlink = true,
          .hasSize = true,
          .size = 5,
      };
      manager.updateStatusBar();
      manager.m_navigation.rebuildBreadcrumbs();

      // Status bar and symlink target are sanitized for display.
      TEST_CHECK(!statusPrimary.text().contains('\n'));
      TEST_CHECK(!statusPrimary.text().contains('\r'));
      TEST_CHECK(statusPrimary.text().contains("\\r\\n<U+2028><U+202E>fdp.exe"));
      TEST_CHECK(!statusDetail.text().contains('\n'));
      TEST_CHECK(statusDetail.text().contains("<U+202E>"));

      // Breadcrumb labels are sanitized while m_path and m_entries keep exact raw paths.
      std::vector<std::string> crumbLabels;
      collectLabels(&breadcrumbBar, crumbLabels);
      TEST_CHECK(!crumbLabels.empty());
      for (const auto& text : crumbLabels) {
        TEST_CHECK(!text.contains('\n'));
        TEST_CHECK(!text.contains("\xE2\x80\xAE"));
      }
      TEST_CHECK(session.path() == trickyDir);
      TEST_CHECK(session.entries()[0].absPath == trickyFile);
      TEST_CHECK(session.entries()[0].name == trickyFileName);

      manager.m_status.m_statusLabel = nullptr;
      manager.m_status.m_statusDetailLabel = nullptr;
      manager.m_navigation.m_addressBar = nullptr;
    }
  }
};

int main() {
  return nythera::test::runTest([] {
    nythera::test::ScopedTestEnv env({.prefix = "nythera-fm-conflict-dialog"});
    FileManagerTestAccess::run(env);
  });
}
