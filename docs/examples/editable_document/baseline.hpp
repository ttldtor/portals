// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#pragma once

#include <portals/document_source.hpp>

#include <algorithm>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>

namespace editableGuide {
inline constexpr std::string_view FIXTURE_TEXT = "Replace this text.\n"
                                                 "EDITABLE DOCUMENT WORKBENCH\n"
                                                 "\n"
                                                 "A small local editing session\n"
                                                 "-----------------------------\n"
                                                 "View A and View B read the same current model.\n"
                                                 "Scroll each view to a different section before switching sources.\n"
                                                 "Their reading places are independent from the model selection.\n"
                                                 "\n"
                                                 "TRY A REPLACEMENT\n"
                                                 "1. Enter a short replacement in the draft field.\n"
                                                 "2. Press F2 to prepare the current selected range.\n"
                                                 "3. Inspect the prepared status; bytes have not changed yet.\n"
                                                 "4. Press F3 to publish one accepted local transition.\n"
                                                 "5. Use Ctrl+Z and Ctrl+Y to traverse real model history.\n"
                                                 "The new selection covers the replacement, however long it is.\n"
                                                 "\n"
                                                 "TWO SOURCES\n"
                                                 "The File source is a read-only portable fixture.\n"
                                                 "The Custom source publishes immutable versioned payloads.\n"
                                                 "F6 switches sources without creating a new history owner.\n"
                                                 "A return restores qualified reading places in both views.\n"
                                                 "Switching sources abandons a preparation from the old source.\n"
                                                 "\n"
                                                 "A CONTROLLED CONFLICT\n"
                                                 "Select Custom, then press F7 to change its baseline revision.\n"
                                                 "The old model must report the mismatch instead of rebasing.\n"
                                                 "F5 observes the authoritative session without accepting new bytes.\n"
                                                 "F8 explicitly accepts a fresh model of the current baseline.\n"
                                                 "Recovery discards that source's old local overlay and history.\n"
                                                 "Its old reading marks belong to another identity and are reset.\n"
                                                 "\n"
                                                 "CANCELLATION AND ACCEPTANCE\n"
                                                 "F4 requests cooperative cancellation of pending work.\n"
                                                 "A prepared edit can be abandoned without publication.\n"
                                                 "An accepted commit remains accepted if its completion is lost.\n"
                                                 "A new mount reconciles the worker session before editing.\n"
                                                 "The application owns and joins the existing background workers.\n"
                                                 "\n"
                                                 "WINDOWS AND LIMITS\n"
                                                 "Only bounded windows are projected by each reader.\n"
                                                 "The finite replacement draft is not storage for the document.\n"
                                                 "Owned storage credit is separate from document size and RSS.\n"
                                                 "Unknown total length stays unknown until it is genuinely proven.\n"
                                                 "Exact Unicode edges may need a long replay in bounded steps.\n"
                                                 "\n"
                                                 "SAVING IS AN APPLICATION DECISION\n"
                                                 "This workbench never writes or overwrites the fixture file.\n"
                                                 "A save ticket describes captured content, not a physical write.\n"
                                                 "A writer acknowledges the ticket only after successful export.\n"
                                                 "\n"
                                                 "Keep one view here and the other near the first heading.\n"
                                                 "Switch File / Custom and return to check both reading places.\n"
                                                 "Nord and Latte remain available in the fixed top row.\n"
                                                 "F10 closes the workbench.\n";

/** @brief Thread-safe custom baseline with immutable, version-qualified payload replacement. */
class ControlledProvider final : public portals::ByteDocumentProvider {
public:
  using ReadHook = std::function<void(std::stop_token)>; ///< Optional worker-side observation, fixed before use.

  /** @param text Owning initial immutable payload. @param hook Optional cooperative worker-only read gate. */
  explicit ControlledProvider(std::string text, ReadHook hook = {})
      : payload_(std::make_shared<const Payload>(Payload{1, std::move(text)})), hook_(std::move(hook)) {
  }

  /** @return Seekable mutable source; no metadata or I/O is performed. */
  portals::ByteDocumentCapabilities capabilities() const noexcept override {
    return {true, false, false};
  }

  /** @param text Replacement copied before publishing a new revision; never calls the model under the provider lock. */
  void replace(std::string text) {
    std::lock_guard lock(gate_);

    payload_ = std::make_shared<const Payload>(Payload{payload_->revision + 1, std::move(text)});
  }

  /** @param stop Cooperative cancellation. @return Owning scalar metadata for one immutable payload. */
  std::expected<portals::ByteDocumentMetadata, portals::DocumentError> metadata(std::stop_token stop) override {
    if (stop.stop_requested()) {
      return std::unexpected(portals::DocumentError{portals::SourceError::CANCELLED, {}, {}});
    }

    const auto payload = snapshot();

    return portals::ByteDocumentMetadata{payload->revision, payload->text.size()};
  }

  /** @param command Exact provider revision and byte offset. @param destination Borrowed bounded output.
   * @param stop Cooperative cancellation. @return Initialized bytes/EOF, or exact revision/cancellation failure.
   */
  std::expected<portals::ByteReadResult, portals::DocumentError>
  read(const portals::ByteReadCommand &command, std::span<std::byte> destination, std::stop_token stop) override {
    const auto payload = snapshot();

    if (hook_) {
      hook_(stop);
    }

    if (stop.stop_requested()) {
      return std::unexpected(portals::DocumentError{portals::SourceError::CANCELLED, {}, {}});
    }

    if (command.dataRevision != payload->revision) {
      return std::unexpected(portals::DocumentError{portals::SourceError::REVISION_CHANGED, {}, {}});
    }

    const auto offset = std::min<std::uint64_t>(command.offset, payload->text.size());
    const auto count = std::min(destination.size(), payload->text.size() - static_cast<std::size_t>(offset));

    if (count != 0) {
      std::memcpy(destination.data(), payload->text.data() + offset, count);
    }

    return portals::ByteReadResult{count, offset + count == payload->text.size()};
  }

private:
  struct Payload {
    std::uint64_t revision;
    std::string text;
  };

  std::shared_ptr<const Payload> snapshot() const {
    std::lock_guard lock(gate_);

    return payload_;
  }

  mutable std::mutex gate_;
  std::shared_ptr<const Payload> payload_;
  const ReadHook hook_;
};
} // namespace editableGuide
