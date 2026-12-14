#pragma once

#include "core/timer_manager.h"
#include "filemanager/admin/admin_session_client.h"
#include "filemanager/checksum/checksum.h"
#include "ui/controls/context_menu_popup.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

class Button;
class Flex;
class Glyph;
class Input;
class Label;
class NativeDataTransfer;
class Node;
class ProgressBar;
class Select;
class WaylandConnection;

namespace filemanager {

  class BrowserTab;
  class ModalDialogHost;

  class ChecksumDialogController {
  public:
    struct Callbacks {
      std::function<void(std::string text)> writeClipboardText;
      std::function<bool()> isPickerOpen;
      std::function<void()> closePicker;
    };

    ChecksumDialogController(
        ModalDialogHost& dialogHost,
        NativeDataTransfer& transfer,
        WaylandConnection& wayland,
        Callbacks callbacks
    );
    ~ChecksumDialogController();

    [[nodiscard]] static ContextMenuControlEntry menuEntry(bool enabled);
    [[nodiscard]] static std::optional<std::filesystem::path> eligibleTarget(const BrowserTab& tab);
    using ProtectedChecksum =
        std::function<std::optional<AdminSessionClient::OperationTransport>(checksum::Algorithm)>;
    void show(const std::filesystem::path& target, ProtectedChecksum protectedChecksum = {});
    void showForTab(
        BrowserTab& tab,
        std::function<BrowserTab*(std::uint64_t)> findTab,
        const std::function<void()>& closeTransientUi
    );
    void dismiss();
    [[nodiscard]] bool isOpen() const noexcept { return m_dialog != nullptr; }

  private:
    enum class Operation { Calculate, Verify, ReadManifest };
    enum class ExpectedSource { None, Sidecar, User, Database, Export };
    struct ChecksumJob;
    struct Request;
    struct DialogState {
      enum class StatusTone : std::uint8_t { Neutral, Error, Success, Mismatch };
      std::filesystem::path target;
      std::filesystem::path manifest;
      std::string prefilledExpected;
      checksum::Algorithm algorithm = checksum::Algorithm::Sha256;
      ExpectedSource expectedSource = ExpectedSource::None;
      bool expectedAlgorithmKnown = false;
      bool canSave = false;
      ProtectedChecksum protectedChecksum;
      StatusTone statusTone = StatusTone::Neutral;
      std::shared_ptr<ChecksumJob> job;
      Timer progressTimer;
      Timer copyFeedbackTimer;
      Select* algorithmSelect = nullptr;
      Button* browse = nullptr;
      Button* paste = nullptr;
      Button* calculate = nullptr;
      Button* verify = nullptr;
      Button* copy = nullptr;
      Button* save = nullptr;
      Button* saveOptions = nullptr;
      Button* close = nullptr;
      Input* expectedInput = nullptr;
      Input* calculated = nullptr;
      Label* algorithmDescription = nullptr;
      Label* verificationHint = nullptr;
      Glyph* statusIcon = nullptr;
      Label* status = nullptr;
      ProgressBar* progress = nullptr;
    };

    void buildFields(Flex& root);
    void setStatus(DialogState::StatusTone tone, std::string_view text);
    void chooseManifest();
    void pasteExpected();
    void prefillSavedChecksum();
    std::unique_ptr<Button> makeChoiceMenu(int response);
    void openSaveOptions();
    void chooseOutputManifest(checksum::ManifestWrite mode, bool allFiles = false);
    void setInput(std::string_view value);
    void resetResult();
    void updateControls();
    void start(Operation operation);
    void save(const std::filesystem::path& destination, checksum::ManifestWrite mode);
    void stop();
    bool handleResponse(int response);

    ModalDialogHost& m_dialogHost;
    NativeDataTransfer& m_transfer;
    WaylandConnection& m_wayland;
    Callbacks m_callbacks;
    std::unique_ptr<DialogState> m_dialog;
    std::uint64_t m_inputRevision = 0;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
  };

} // namespace filemanager
