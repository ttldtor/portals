// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/code_syntax.hpp>

#include "code_highlight_pass.hpp"
#include "code_scratch_store.hpp"
#include <portals/source_budget.hpp>

#include <new>
#include <utility>

namespace portals {
namespace {
constexpr std::size_t WRAPPER_ALLOWANCE_BYTES = 4096;

DocumentError syntaxError(SourceError code) {
  return {code, {}, {}};
}
} // namespace

struct CodeSyntaxDocument::Impl {
  SourceCredit credit; // The delegated worker payload retires before this final wrapper credit.
  std::unique_ptr<detail::CodeHighlightPass> pass;

  explicit Impl(SourceCredit reservation) noexcept : credit(std::move(reservation)) {
  }
};

CodeSyntaxDocument::CodeSyntaxDocument(std::unique_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {
}

CodeSyntaxDocument::~CodeSyntaxDocument() = default;

std::expected<std::unique_ptr<CodeSyntaxDocument>, CodeSyntaxFailure>
CodeSyntaxDocument::create(std::shared_ptr<ByteDocumentSource> source, CodeSyntaxOptions options,
                           std::stop_token stop) {
  if (!source) {
    return std::unexpected(syntaxError(SourceError::INVALID_ARGUMENT));
  }

  if (stop.stop_requested()) {
    return std::unexpected(syntaxError(SourceError::CANCELLED));
  }

  const SourceBudgetUsage amount{sizeof(Impl) + sizeof(CodeSyntaxDocument) + WRAPPER_ALLOWANCE_BYTES, 0, 0, 0};
  auto credit = source->budget()->reserve(amount);

  if (!credit) {
    auto error = syntaxError(credit.error());

    error.budgetDemand = amount;

    return std::unexpected(error);
  }

  try {
    auto impl = std::make_unique<Impl>(std::move(*credit));
    auto disk = detail::CodeScratchBudget::create(options.scratchBytes);

    if (!disk) {
      return std::unexpected(syntaxError(disk.error()));
    }

    const detail::CodeHighlightPassOptions policy{options.language, options.decoder, options.lexerBytes,
                                                  options.projectionBytes};
    auto pass = detail::CodeHighlightPass::create(std::move(source), std::move(*disk), policy, stop);

    if (!pass) {
      return std::unexpected(pass.error());
    }

    impl->pass = std::move(*pass);

    return std::unique_ptr<CodeSyntaxDocument>(new CodeSyntaxDocument(std::move(impl)));
  } catch (const std::bad_alloc &) {
    return std::unexpected(syntaxError(SourceError::NO_MEMORY));
  }
}

const DocumentMetadata &CodeSyntaxDocument::metadata() const noexcept {
  return impl_->pass->metadata();
}

const CodeLanguageProfile &CodeSyntaxDocument::language() const noexcept {
  return impl_->pass->language();
}

DocumentEncoding CodeSyntaxDocument::encoding() const noexcept {
  return impl_->pass->encoding();
}

std::size_t CodeSyntaxDocument::workspaceBytes() const noexcept {
  return impl_->credit.usage().bytes + impl_->pass->workspaceBytes();
}

std::expected<CodeSyntaxProjection, CodeSyntaxFailure> CodeSyntaxDocument::project(std::uint64_t begin,
                                                                                   std::uint64_t end,
                                                                                   std::span<CodeSyntaxRun> output,
                                                                                   std::stop_token stop) const {
  return impl_->pass->project(begin, end, output, stop);
}

} // namespace portals
