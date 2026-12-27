// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/ui.hpp>

#include <cstdlib>
#include <thread>

namespace {
using namespace portals;

class Source final : public MixedDocumentProvider {
public:
  Source(SourceCredit credit, std::shared_ptr<SourceBudget> budget, RasterImage image)
      : credit_(std::move(credit)), budget_(std::move(budget)), image_(std::move(image)) {
  }

  std::shared_ptr<SourceBudget> budget() const noexcept override {
    return budget_;
  }

  bool hasGlobalOrigin() const noexcept override {
    return true;
  }

  std::expected<MixedReadResult, SourceError> read(const MixedReadCommand &command, MixedSliceBuilder &out,
                                                   std::stop_token) override {
    auto text = out.text({1, 1}, 0, "Installed SDK", true);

    if (!text) {
      return std::unexpected(text.error());
    }

    auto image = out.image({2, 1}, image_);

    if (!image) {
      return std::unexpected(image.error());
    }

    return MixedReadResult{{command.revision.source, {1, 0}}, SourceEdge::FINAL_END};
  }

private:
  SourceCredit credit_;
  std::shared_ptr<SourceBudget> budget_;
  RasterImage image_;
};
} // namespace

int main() {
  using namespace portals;

  const auto hyphenation = hyphenateWord("reformation", TextHyphenationLanguage::ENGLISH_US);

  if (hyphenation.count != 3 || hyphenation.byteOffsets[0] != 3) {
    return EXIT_FAILURE;
  }

  auto budget = SourceBudget::create({.maxBytes = 16 * 1024 * 1024});

  if (!budget) {
    return EXIT_FAILURE;
  }

  auto images = RasterContext::create({.budget = *budget});

  if (!images) {
    return EXIT_FAILURE;
  }

  auto writable = images->makeBuffer({2, 2});

  if (!writable) {
    return EXIT_FAILURE;
  }

  auto image = std::move(*writable).seal();
  auto credit = (*budget)->reserve({4096, 0, 0, 0});

  if (!image || !credit || image->budget() != *budget) {
    return EXIT_FAILURE;
  }

  auto provider = std::make_shared<Source>(std::move(*credit), *budget, *image);
  auto source = MixedDocumentSource::create(provider, *budget);

  if (!source) {
    return EXIT_FAILURE;
  }

  auto request = (*source)->begin(1);

  if (!request) {
    return EXIT_FAILURE;
  }

  std::expected<MixedDocumentSlice, SourceError> loaded = std::unexpected(SourceError::CANCELLED);
  std::thread worker([&] {
    loaded = (*source)->load(*request);
  });
  worker.join();

  if (!loaded || !(*source)->publish(*loaded) || loaded->fragments().size() != 2) {
    return EXIT_FAILURE;
  }

  auto app = Application::create();

  if (!app || (*app)->rasterGeometry()) {
    return EXIT_FAILURE;
  }

  auto scene = ManagedScene::create(**app);

  if (!scene) {
    return EXIT_FAILURE;
  }

  ui::Ref<MixedDocumentView> view;
  MixedDocumentViewConfig viewConfig;

  viewConfig.columnCount = 2;
  auto node = ui::mount(**scene, ui::mixedDocument(view, *source, 1, viewConfig));

  if (!node || view.node() != *node || !mixedDocumentViewStatus((*app)->tree(), *node) ||
      !(*scene)->usesPreparedLayout() || !(*scene)->usesGeometrySnapshot()) {
    return EXIT_FAILURE;
  }

  const auto status = mixedDocumentViewStatus((*app)->tree(), *node);

  if (!status || status->effectiveColumnCount || status->rowsPerColumn || status->visibleRowCapacity) {
    return EXIT_FAILURE;
  }

  if (!setMixedDocumentColumns(**scene, *node, 1) || setMixedDocumentColumns(**scene, *node, 3)) {
    return EXIT_FAILURE;
  }

  if (!(*scene)->close()) {
    return EXIT_FAILURE;
  }

  source = std::unexpected(SourceError::CLOSED);
  provider.reset();
  images->close();

  const auto &text = std::get<MixedTextFragment>(loaded->fragments()[0]);
  const auto &picture = std::get<MixedImageFragment>(loaded->fragments()[1]);

  return text.bytes == "Installed SDK" && picture.image.valid() && picture.image.budget() == *budget ? EXIT_SUCCESS
                                                                                                     : EXIT_FAILURE;
}
