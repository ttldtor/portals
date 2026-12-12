// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#pragma once

#include <portals/ui.hpp>
#include <portals/ui_model_edit.hpp>
#include <portals/ui_style.hpp>

#include <array>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>
#include <tuple>

namespace largeFieldGuide {
using namespace portals;

/** @brief Scalar schema; the provider never materializes a collection of these records. */
struct Record {
  std::string name; ///< Editable display name.
  std::string note; ///< Editable annotation, independent of the display-name version.
};

/** @brief Independent local budgets, unrelated to the logical key space. */
struct Limits {
  std::size_t fieldBytes{96}; ///< Maximum UTF-8 bytes in one accepted scalar.
  std::size_t overrides{128}; ///< Maximum published source/record/field overrides; never silently evicted.
};

/** @brief Unwrap a startup identity result before entering the UI.
 * @tparam T Owning result value returned by an identity factory.
 * @tparam E Factory error type; startup reports a single workspace-creation failure.
 * @param result Checked factory result, moved into the caller on success.
 * @return The owning identity value.
 * @throws std::runtime_error When the factory rejects identity creation.
 */
template <class T, class E> T checked(std::expected<T, E> result) {
  if (!result) {
    throw std::runtime_error("Cannot create record workspace identity");
  }
  return std::move(*result);
}

/** @brief Two stable open source incarnations. Reopening would need fresh sessions. */
struct Source {
  ModelResource resource{checked(ModelResource::create())};       ///< Complete logical source identity and lineage.
  SourceStamp session{checked(ModelResource::create()).identity}; ///< Independent UI incarnation of this open source.
  std::string name; ///< Friendly caption derived from the actual current resource.
};

/** @brief Generated keyed values and bounded sparse publications, used only on the UI thread.
 * No file/network I/O, enumeration, logical count or read cache is involved.
 */
class Backend {
public:
  /** @param value Immutable scalar/publication budgets for this running example.
   * @throws std::invalid_argument If the field budget cannot hold generated names or no override can be stored.
   */
  explicit Backend(Limits value = {}) : limits(value) {
    if (limits.fieldBytes < MIN_FIELD_BYTES || limits.overrides == 0) {
      throw std::invalid_argument("Workspace requires fieldBytes >= 32 and overrides > 0");
    }
  }

  const std::array<Source, 2> sources{Source{.name = "Atlas"},
                                      Source{.name = "Boreal"}}; ///< Fixed open source domains.
  const Limits limits; ///< Constructor configuration; UI validation uses the same fixed budgets.

  /** @brief Owning scalar and its field-local conditional-write version. */
  struct Value {
    std::string text;         ///< Accepted UTF-8 bytes.
    std::uint64_t version{1}; ///< Positive monotonic version; equal-value publication leaves it unchanged.
  };

  /** @brief Normalized fixed source index, stable key and schema field; reads never insert this key. */
  using Key = std::tuple<std::size_t, std::uint64_t, std::string>;

  /** @param resource Complete source metadata to match against the two fixed domains.
   * @return Its source index, or no index for a foreign identity, epoch or lineage.
   */
  std::optional<std::size_t> sourceIndex(ModelResource resource) const {
    for (std::size_t i = 0; i < sources.size(); ++i) {
      if (sources[i].resource == resource) {
        return i;
      }
    }
    return {};
  }

  /** @param resource Fixed source domain to read.
   * @param row Positive stable key with generation one; no ordinal or count is requested.
   * @param field Schema name, either name or note.
   * @return One owning scalar/version, or INVALID_ARGUMENT for unsupported metadata.
   * Reads compute defaults without allocating a stored record or override.
   */
  std::expected<Value, TreeError> read(ModelResource resource, RowId row, std::string_view field) const {
    const auto index = sourceIndex(resource);
    if (!index || row.value == 0 || row.generation != 1 || (field != "name" && field != "note")) {
      return std::unexpected(TreeError::INVALID_ARGUMENT);
    }
    const Key key{*index, row.value, std::string(field)};
    if (auto found = values_.find(key); found != values_.end()) {
      return found->second;
    }
    return Value{field == "name" ? "Record " + std::to_string(row.value) : sources[*index].name + " note"};
  }

  /** @param resource Fixed source domain to update.
   * @param row Exact stable key with generation one.
   * @param field Schema field to update independently.
   * @param text Nonempty UTF-8 value within limits.fieldBytes.
   * @param expectedVersion Field version observed by the caller.
   * @return Accepted value/version, or a checked metadata/value, stale-version, capacity or identity-limit refusal.
   * Stale versions and exhausted override capacity return WOULD_BLOCK; no prior override is evicted.
   * All legal callers use the UI thread, so version checking and publication cannot interleave.
   */
  std::expected<Value, TreeError> publish(ModelResource resource, RowId row, std::string_view field, std::string text,
                                          std::uint64_t expectedVersion) {
    auto old = read(resource, row, field);
    if (!old) {
      return std::unexpected(old.error());
    }
    if (old->version != expectedVersion) {
      return std::unexpected(TreeError::WOULD_BLOCK);
    }
    if (text.empty() || text.size() > limits.fieldBytes) {
      return std::unexpected(TreeError::INVALID_ARGUMENT);
    }
    if (text == old->text) {
      return std::move(*old);
    }
    if (old->version == std::numeric_limits<std::uint64_t>::max()) {
      return std::unexpected(TreeError::IDENTITY_EXHAUSTED);
    }
    Key key{*sourceIndex(resource), row.value, std::string(field)};
    if (!values_.contains(key) && values_.size() == limits.overrides) {
      return std::unexpected(TreeError::WOULD_BLOCK);
    }
    Value next{std::move(text), old->version + 1};
    values_.insert_or_assign(std::move(key), next);
    return next;
  }

  /** @return Stored published field overrides, independent of the number of readable keys. */
  std::size_t overrideCount() const {
    return values_.size();
  }

private:
  static constexpr std::size_t MIN_FIELD_BYTES = 32;
  std::map<Key, Value> values_;
};

/** @brief Exact conditional adapter for one schema field. Backend and source identities stay distinct. */
class Endpoint final : public EditEndpoint<std::string> {
public:
  /** @param backend Shared UI-thread owner retained by this adapter.
   * @param field Owning schema field name, name or note; it also qualifies every submitted target.
   */
  Endpoint(std::shared_ptr<Backend> backend, std::string field)
      : backend_(std::move(backend)), field_(std::move(field)) {
  }

  /** @return Synchronous writable conditional access with field-local versions; no ordered/atomic-field promise. */
  EditCapabilities capabilities() const noexcept override {
    return {.writable = true, .conditional = true};
  }

  /** @param resource Exact fixed source domain.
   * @param row Stable positive record key with generation one.
   * @return Independently owning scalar/version or the backend's checked refusal.
   */
  std::expected<EditRecord<std::string>, TreeError> read(ModelResource resource, RowId row) override {
    auto value = backend_->read(resource, row, field_);
    if (!value) {
      return std::unexpected(value.error());
    }
    return EditRecord<std::string>{std::make_shared<const std::string>(std::move(value->text)), value->version};
  }

  /** @param request Owning value and fully qualified conditional destination.
   * @return Receipt for this exact request: accepted, closed, missing, conflict or rejected.
   * Moving the form's current position cannot redirect this destination.
   */
  std::expected<EditReceipt, TreeError> submit(EditRequest<std::string> request) override {
    const auto &target = request.target;
    auto index = backend_->sourceIndex(target.resource);
    if (!index || target.sourceSession != backend_->sources[*index].session) {
      return EditReceipt{target, EditStatus::CLOSED, 0, {}};
    }
    if (target.field.name() != field_ || !request.value || target.session.instance == 0 || target.session.epoch == 0 ||
        target.sequence == 0) {
      return EditReceipt{target, EditStatus::REJECTED, 0, {}};
    }
    auto old = backend_->read(target.resource, target.row, field_);
    if (!old) {
      return EditReceipt{target, EditStatus::TARGET_MISSING, 0, {}};
    }
    if (old->version != target.baseVersion) {
      return EditReceipt{target, EditStatus::CONFLICT, 0, {}};
    }
    auto next = backend_->publish(target.resource, target.row, field_, *request.value, target.baseVersion);
    if (!next) {
      return EditReceipt{target, EditStatus::REJECTED, 0, next.error()};
    }
    return EditReceipt{target, EditStatus::ACCEPTED, next->version, {}};
  }

  /** @param value Scalar whose owning payload is charged by the existing edit-session budget.
   * @return String object and byte capacity including its terminator; allocator bookkeeping is excluded.
   */
  std::expected<std::size_t, TreeError> ownedBytes(const std::string &value) const override {
    return sizeof(value) + value.capacity() + 1;
  }

private:
  std::shared_ptr<Backend> backend_;
  std::string field_;
};

/** @brief Shared complete client state. Navigation and edit descriptors own all position/draft history. */
struct Workbench {
  static constexpr RowId ENTRY{1, 1};            ///< Entry fallback for a source not visited before.
  static constexpr RowId NEAR_KEY{2, 1};         ///< Nearby stable key, not a row ordinal.
  static constexpr RowId DISTANT{1ULL << 48, 1}; ///< Distant key without allocating intervening records.
  std::shared_ptr<Backend> backend;              ///< Shared running source owner.
  ui::Navigation<Record> navigation;             ///< Shared current and bounded source checkpoints.
  ui::EditSession<Record> edit;                  ///< Existing owner of field drafts, validation and history.
  ui::EditField<Record, std::string> name;       ///< Exact name-field capability.
  ui::EditField<Record, std::string> note;       ///< Independent note-field capability.
  ui::Ref<FormField> nameControl;                ///< Observing mounted name control.
  ui::Ref<FormField> noteControl;                ///< Observing mounted note control.
  ui::Ref<Label> caption;                        ///< Caption bound to the actual current resource/key.
  ui::Ref<Label> status;                         ///< Feedback derived from original editor commands and receipts.
  ui::Ref<Button> applyButton;                   ///< Observing Apply action.
  ui::Ref<Button> cancelButton;                  ///< Observing Cancel action.
  ui::ThemeSelectionRef themes;                  ///< Existing preview/commit theme selection.

  /** @param limits Fixed backend scalar/publication budgets; edit-session retention remains separate. */
  explicit Workbench(Limits limits = {});
  /** @param index Destination index in backend.sources, zero or one.
   * @return Checked admission; remembered current/drafts take precedence over the entry fallback.
   */
  std::expected<void, ManagedError> selectSource(std::size_t index) const;
  /** @param row Deliberate stable destination key with generation one in the current source.
   * @return Checked navigation admission, retaining the previous current on refusal.
   */
  std::expected<void, TreeError> jump(RowId row) const;
  /** @return Original editor command, preserving recoverable-error provenance; receipts qualify acceptance. */
  EditorCommandResult apply() const;
  /** @return Original cancel command; accepted backend writes are not undone. */
  EditorCommandResult cancel() const;
  /** @return Feedback update after a separate conditional backend name change or its refusal. */
  std::expected<void, ManagedError> externalUpdate() const;
  /** @return Checked preview/commit of the other installed theme. */
  std::expected<void, ManagedError> toggleTheme() const;
};

/** @brief Complete scene, also mounted by the functional tests; no alternate test UI.
 * @param state Non-null shared workbench retained by scene handlers.
 * @param light Select Latte initially; false starts with Nord.
 * @param options Ordinary scene/runtime configuration, including a caller-owned clock context if supplied.
 * @return Cold scene recipe using the same mounted controls through current/source changes.
 */
ui::Scene makeWorkbench(std::shared_ptr<Workbench> state, bool light = false, portals::ui::SceneOptions options = {});
} // namespace largeFieldGuide
