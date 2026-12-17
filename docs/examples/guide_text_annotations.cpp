// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/text_annotation_scan.hpp>

#include <expected>
#include <memory>
#include <new>
#include <string_view>
#include <utility>

using namespace portals;

/** @brief Owning scan result and source-qualified delivery identity. */
struct Completion {
  TextAnnotationTicket ticket; ///< Retains the immutable source qualification, without retaining worker activity.
  std::shared_ptr<const TextAnnotations> annotations; ///< Pins the completed roles and their source snapshot.
};

/** @brief Execute a finite scan without retaining a UI object or live model.
 * @param work Owning active-work lease, retained until execution finishes or fails.
 * @param options Scanner configuration matching the snapshot qualification.
 * @return Owning completion on success, or a typed setup, cancellation or scan failure.
 */
std::expected<Completion, SourceError> execute(TextAnnotationWork work, TextAnnotationScanOptions options) {
  auto scan = TextAnnotationScan::create(work.ticket().snapshot(), options);

  if (!scan) {
    return std::unexpected(scan.error());
  }

  for (;;) {
    if (work.stopRequested()) {
      return std::unexpected(SourceError::CANCELLED);
    }

    auto turn = scan->advance();

    if (!turn) {
      return std::unexpected(turn.error());
    }

    if (turn->status == DocumentHighlightStatus::DONE) {
      auto result = scan->result();

      if (!result) {
        return std::unexpected(result.error());
      }

      return Completion{work.ticket(), std::move(*result)};
    }
  }
} // The active lease ends here, after actual execution; Completion does not pin it.

/** @brief Scan and publish a fixed SQL example without opening a terminal or writing files.
 * @return Zero after publishing completed annotations; one on setup, scan or publication failure.
 */
int main() try {
  constexpr std::string_view SQL = "SELECT 1;";

  auto budget = SourceBudget::create();
  auto resource = ModelResource::create();

  if (!budget || !resource) {
    return 1;
  }

  auto slot = TextAnnotationSlot::create(*budget);

  if (!slot) {
    return 1;
  }

  TextAnnotationKey key;

  key.resource = *resource;
  key.session = resource->identity;
  key.revision = 1;
  key.sourceLength = SQL.size();

  TextAnnotationScanOptions options;

  options.highlighter.language = DocumentLanguage::POSTGRESQL_LEXICAL;

  if (!TextAnnotationScan::qualify(key, options) || !slot->invalidate()) {
    return 1;
  }

  auto snapshot = TextAnnotationSnapshot::create(key, SQL, *budget);

  if (!snapshot) {
    return 1;
  }

  auto ticket = slot->request(*snapshot);

  if (!ticket) {
    return 1;
  }

  auto work = slot->takePending();

  if (!work) {
    return 1;
  }

  auto completion = execute(std::move(*work), options);

  if (!completion) {
    return 1;
  }

  // On the mutation owner, hold the outer view/model guard, read the live key,
  // then commit without callbacks or suspension. Notifications follow this call.
  if (!slot->publish(completion->ticket, key, completion->annotations)) {
    return 1;
  }

  // Prepare an immutable text+annotation frame outside paint. Paint only that frame.
  auto current = slot->current(key);

  return current && *current && (*current)->coverage().completed ? 0 : 1;
} catch (const std::bad_alloc &) {
  return 1;
}
