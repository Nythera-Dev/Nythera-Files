#pragma once

#include "util/checksum_engine.h"

#include <string>

namespace filemanager {

  enum class VerificationOutcome {
    Verified,
    SizeMismatch,
    ChecksumMismatch,
    SourceModified,
    Error,
    Cancelled
  };

  struct VerificationResult {
    VerificationOutcome outcome;
    std::string source;
    std::string destination;
    std::string expected;
    std::string actual;
    std::string detail;
  };

  struct FailedTransfer {
    std::string source;
    std::string destination;
  };

  [[nodiscard]] inline const char* verificationOutcomeText(VerificationOutcome outcome) {
    switch (outcome) {
    case VerificationOutcome::Verified:
      return "Checksums verified";
    case VerificationOutcome::SizeMismatch:
      return "Copied size does not match source size";
    case VerificationOutcome::ChecksumMismatch:
      return "Checksum mismatch";
    case VerificationOutcome::SourceModified:
      return "Source changed during the transfer";
    case VerificationOutcome::Error:
      return "Could not verify the transfer";
    case VerificationOutcome::Cancelled:
      return "Verification cancelled";
    }
    return "Could not verify the transfer";
  }

} // namespace filemanager
