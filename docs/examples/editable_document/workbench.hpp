// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#pragma once

#include "baseline.hpp"
#include <portals/editable_document.hpp>
#include <portals/ui.hpp>

#include <array>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

namespace editableGuide {
/** @brief Every edit and observation uses the same worker action path. */
enum class Action {
  OBSERVE,
  PREPARE,
  COMMIT,
  UNDO,
  REDO,
  CANCEL,
  SWITCH_SOURCE,
  CONFLICT,
  RECOVER
};

/** @brief Version-qualified reading mark, independent of either retained view. */
struct ReadingPlace {
  portals::EditableDocumentVersion version; ///< Resource/lineage/revision of this mark.
  portals::SourceStamp delivery;            ///< View's current source session.
  std::uint64_t offset{};                   ///< Requested original byte offset, never a write target.
};

/** @brief Transitively owning immutable command; contains no model, UI handle or mutable alias. */
struct Command {
  Action action{Action::OBSERVE};                           ///< Requested worker operation.
  std::uint64_t generation{1};                              ///< Expected current client binding.
  std::uint64_t targetGeneration{};                         ///< Candidate cold binding for recovery.
  std::size_t source{};                                     ///< File zero, custom one.
  std::optional<portals::EditableDocumentVersion> expected; ///< Exact write version observed on UI.
  std::optional<portals::EditableDocumentSelection>
    selection;              ///< Exact captured write target; selection-only changes may keep byte revision.
  std::string inputFailure; ///< Owning UI input refusal; the worker still retires superseded preparation.
  std::string replacement;  ///< Owning finite replacement input.
  std::array<std::optional<ReadingPlace>, 2> places; ///< Independent qualified reading marks.
};

/** @brief Transitively owning scalar reply; model/read descriptors never cross in a reply. */
struct Reply {
  std::uint64_t generation{};                                      ///< Authoritative client binding.
  std::size_t source{};                                            ///< Authoritative source slot.
  std::optional<portals::EditableDocumentObservation> observation; ///< Authoritative current-session observation.
  std::optional<portals::EditableDocumentReceipt> accepted;        ///< Qualified accepted publication, if retained.
  std::array<std::optional<std::uint64_t>, 2> places;              ///< Proven mapped view marks.
  std::array<bool, 2> unresolvedPlaces{};                          ///< Qualified marks that could not be mapped.
  bool prepared{};                                                 ///< A READY operation remains owned by the session.
  std::string failure;                                             ///< Owning user-facing operation failure.
};

/** @brief Mutable session accessed only by the worker callable, except cold setup and joined teardown. */
struct Session {
  std::mutex gate;                                                   ///< Serializes actions across surviving mounts.
  std::shared_ptr<portals::EditableDocument> model;                  ///< Current logical document and shared read gate.
  std::array<std::shared_ptr<portals::EditableDocument>, 2> sources; ///< Independent source histories.
  std::array<std::uint64_t, 2> generations{1, 2};                    ///< Cold binding identity for each source.
  std::array<std::array<std::optional<ReadingPlace>, 2>, 2>
    sourcePlaces;                                           ///< Independent marks per logical source/view.
  std::array<bool, 2> initialized{};                        ///< Fixture selection initialization is once per model.
  std::size_t source{};                                     ///< Selected source slot.
  std::uint64_t generation{1};                              ///< Authoritative current binding.
  std::uint64_t positionSequence{};                         ///< Unique bounded navigation intent qualifier.
  std::shared_ptr<ControlledProvider> controlled;           ///< Synchronized custom baseline; no UI aliases mutate it.
  std::optional<portals::PreparedDocumentEdit> prepared;    ///< Move-only pending/READY transaction.
  std::optional<portals::EditableDocumentReceipt> accepted; ///< Stored before fallible completion construction.
  std::function<void(std::stop_token)> afterAccept;         ///< Optional worker receipt sink; no UI callbacks.
};

/** @brief UI-affine cold binding retained independently of any mounted controls. */
struct Binding {
  std::uint64_t generation{};             ///< Client qualification, never reused.
  std::size_t source{};                   ///< Owning logical source slot.
  portals::ui::DocumentSource descriptor; ///< Cold reader handle; UI never invokes provider I/O.
};

/** @brief UI-owned catalog survives remount; only current and one candidate generation per source remain retained. */
struct BindingCatalog {
  std::shared_ptr<portals::SourceBudget> budget;  ///< Common document/view accounting root.
  std::filesystem::path filePath;                 ///< Portable read-only fixture path.
  std::shared_ptr<ControlledProvider> controlled; ///< Thread-safe baseline owner used only for cold model construction.
  std::vector<Binding> bindings;                  ///< Descriptors needed for accepted/candidate reconciliation.
  std::uint64_t nextGeneration{3};                ///< Monotonic client qualification.
};

/** @brief UI-affine presentation and weak controls, never captured by a worker. */
struct WorkbenchUi {
  portals::ui::Ref<portals::DocumentView> viewA;                   ///< First independent viewport.
  portals::ui::Ref<portals::DocumentView> viewB;                   ///< Second viewport of the same accepted model.
  portals::ui::Ref<portals::Label> status;                         ///< Version/dirty/prepared/busy state.
  portals::ui::Ref<portals::Label> failureLabel;                   ///< Visible typed or delivery failure.
  portals::ui::Ref<portals::LineEdit> replacement;                 ///< Finite draft; does not store the document.
  portals::ui::Ref<portals::Button> prepare;                       ///< Pending proof owner, retired safely on unmount.
  portals::ui::Ref<portals::Button> recover;                       ///< Existing action route used for reconciliation.
  std::shared_ptr<BindingCatalog> catalog;                         ///< UI-only cold descriptors across mounts.
  std::optional<portals::EditableDocumentObservation> observation; ///< Last qualified displayed state.
  std::uint64_t generation{1};                                     ///< Displayed binding.
  std::uint64_t wantedGeneration{1};               ///< Pending binding; suppresses foreign late replies.
  std::uint64_t boundGeneration{1};                ///< Generation successfully bound to both views.
  std::size_t source{};                            ///< Displayed source slot.
  bool initialLight{};                             ///< Cold initial palette, applied to theme selection before startup.
  std::shared_ptr<std::stop_source> cancellation;  ///< Thread-safe cooperative signal for the current worker action.
  bool prepared{};                                 ///< Displayed READY status.
  bool busy{};                                     ///< Shared guard across every mutating action.
  bool mounted{};                                  ///< Retired controls are never updated.
  bool needsReconcile{true};                       ///< Gate edits until authoritative worker observation.
  bool recoveryAttempted{};                        ///< At most one automatic failure reconciliation.
  std::optional<portals::ManagedError> inputError; ///< Exact UI input refusal; never crosses the worker boundary.
  std::string failure;                             ///< Owning visible failure.
};

/** @brief Only this callable captures mutable session/model owners; it captures no UI handles. */
struct Worker {
  std::shared_ptr<Session> session;                     ///< Worker-only mutable state.
  std::shared_ptr<portals::EditableDocument> candidate; ///< Optional new cold recovery model.
  std::shared_ptr<std::stop_source> cancellation;       ///< Cooperative signal, independent of immutable payloads.

  /** @param command Immutable owned inputs. @param stop Existing application cancellation.
   * @return Immutable scalar reply; accepted outcomes are retained before reply allocation.
   */
  std::shared_ptr<const Reply> operator()(const Command &command, std::stop_token stop) const;
};

/** @param model Cold internally serialized read provider. @param budget Shared model/view accounting root.
 * @return Explicitly admitted byte-source descriptor, or the exact cold admission failure; performs no I/O.
 * @throws std::bad_alloc If the explicit-source UI wrapper cannot allocate; the ordinary runner handles it.
 */
std::expected<portals::ui::DocumentSource, portals::DocumentError>
coldDocument(std::shared_ptr<portals::EditableDocument> model, std::shared_ptr<portals::SourceBudget> budget);
/** @param session Worker-owned transaction state. @param source Cold current-model binding.
 * @param state UI-affine presentation retained by the scene.
 * @return Ordinary scene using the application's automatic background executor.
 */
portals::ui::Scene makeWorkbench(std::shared_ptr<Session> session, portals::ui::DocumentSource source,
                                 std::shared_ptr<WorkbenchUi> state);
} // namespace editableGuide
