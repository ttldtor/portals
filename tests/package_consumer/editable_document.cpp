// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/editable_document.hpp>

#include <array>
#include <cstddef>
#include <cstdio>
#include <exception>
#include <memory>
#include <string>
#include <thread>
#include <utility>

namespace {
using namespace portals;

int report(const char *operation, const DocumentError &error) {
  std::fprintf(stderr, "%s: source error %d\n", operation, static_cast<int>(error.code));

  return 1;
}

int report(const char *operation, const EditableDocumentError &error) {
  std::fprintf(stderr, "%s: edit error %d, byte %llu\n", operation, static_cast<int>(error.code),
               static_cast<unsigned long long>(error.byteOffset));

  if (error.source) {
    return report(operation, *error.source);
  }

  return 1;
}

std::expected<EditableDocumentReceipt, EditableDocumentError> publish(EditableDocument &model,
                                                                      PreparedDocumentEdit prepared) {
  while (prepared.state() != EditableDocumentPreparationState::READY) {
    auto progress = model.advanceEdit(prepared);

    if (!progress) {
      return std::unexpected(progress.error());
    }
  }

  return model.commitEdit(std::move(prepared));
}

int exercise() {
  auto budget = SourceBudget::create();

  if (!budget) {
    std::fprintf(stderr, "budget: source error %d\n", static_cast<int>(budget.error()));

    return 1;
  }

  auto baseline = std::make_shared<MemoryDocumentProvider>(std::make_shared<const std::string>("alpha beta\n"));
  auto model = EditableDocument::create(baseline, *budget);

  if (!model) {
    return report("create", model.error());
  }

  auto observed = (*model)->observe();

  if (!observed) {
    return report("observe", observed.error());
  }

  std::array<std::byte, 32> window{};
  auto read = (*model)->read({observed->version.revision, 0}, window, {});

  if (!read) {
    return report("read", read.error());
  }

  const std::array changes{EditableTextReplacement{0, 5, "gamma"}};
  auto prepared = (*model)->beginEdit(observed->version, changes, {5, 0});

  if (!prepared) {
    return report("prepare", prepared.error());
  }

  auto committed = publish(**model, std::move(*prepared));

  if (!committed) {
    return report("commit", committed.error());
  }

  auto undo = (*model)->beginUndo(committed->version);

  if (!undo) {
    return report("prepare Undo", undo.error());
  }

  auto restored = publish(**model, std::move(*undo));

  if (!restored) {
    return report("commit Undo", restored.error());
  }

  auto finalRead = (*model)->read({restored->version.revision, 0}, window, {});

  if (!finalRead) {
    return report("read restored", finalRead.error());
  }

  const std::string bytes(reinterpret_cast<const char *>(window.data()), finalRead->bytesRead);

  if (bytes != "alpha beta\n" || !finalRead->finalEnd) {
    std::fputs("Undo did not restore the accepted baseline window.\n", stderr);

    return 1;
  }

  return 0;
}
} // namespace

int main() {
  int result{1};

  // No UI exists in this consumer. The finite worker owns every provider/model
  // operation and is joined before its captures or the result are inspected.
  std::jthread worker([&] {
    try {
      result = exercise();
    } catch (const std::exception &error) {
      std::fprintf(stderr, "consumer failure: %s\n", error.what());
    }
  });

  worker.join();

  return result;
}
