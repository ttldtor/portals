// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <portals/drawing.hpp>
#include <stdexcept>
#include <vector>
using namespace portals;
using namespace portals::drawing;

void require(bool ok, const char *why) {
  if (!ok)
    throw std::runtime_error(why);
}

void bundledFonts(const std::shared_ptr<SourceBudget> &root) {
  const auto initial = root->usage().bytes;
  using Factory = std::expected<Font, Error> (*)(std::shared_ptr<SourceBudget>);
  const std::array<Factory, 3> factories{Font::builtinSerif, Font::builtinSans, Font::builtinMono};
  std::array<std::vector<unsigned char>, 3> rasters;

  for (std::size_t index = 0; index < factories.size(); ++index) {
    require(!factories[index]({}), "font rejects empty budget");
    auto font = factories[index](root);

    require(bool(font), "bundled font admitted");
    require(bool(font->measure("Label π x² Документ", 24)), "bundled basic math and label coverage");

    const auto unsupported = font->measure("∫", 24);

    require(!unsupported && unsupported.error() == Error::UNSUPPORTED_GLYPH,
            "missing glyph is explicit, without substitution");

    const auto narrow = font->measure("iii", 24);
    const auto wide = font->measure("WWW", 24);

    require(bool(narrow) && bool(wide), "width comparison metrics");
    require(index == 2 ? std::abs(narrow->advance - wide->advance) < 0.001 : wide->advance > narrow->advance,
            "Mono is fixed-pitch and Serif/Sans proportional");

    auto builder = Builder::create(root);

    require(bool(builder), "font comparison builder");
    require(bool(builder->text(*font, "Label π x²", {4, 30}, 24, {0, 0, 0})), "font comparison text");

    auto scene = std::move(*builder).finish();
    auto context = RasterContext::create({.budget = root});

    require(bool(scene) && bool(context), "font comparison owners");
    font = std::unexpected(Error::INVALID_ARGUMENT);

    auto image = scene->render(*context, {220, 44}, {255, 255, 255});

    require(bool(image), "each scene retains its selected face");
    rasters[index].assign(image->pixels().begin(), image->pixels().end());
  }

  require(rasters[0] != rasters[1] && rasters[1] != rasters[2] && rasters[0] != rasters[2],
          "each selected font produces distinct glyph pixels");
  require(root->usage().bytes == initial, "all font and scene credits released");
}

int main() {
  try {
    auto root = SourceBudget::create({.maxBytes = 16 * 1024 * 1024});
    require(bool(root), "root");
    bundledFonts(*root);

    const auto initial = (*root)->usage().bytes;
    RasterImage escaped;
    {
      auto f = Font::builtinSerif(*root);
      require(bool(f), "font");
      auto m = f->measure("E=mc", 28);
      require(bool(m) && m->advance > 0 && m->ascent > 0 && m->descent > 0, "font metrics");
      require(bool(f->measure("Документ", 20)), "Cyrillic glyphs");
      auto ink = f->measure("jW", 128);
      require(bool(ink) && ink->inkLeft < 0 && ink->inkRight > 0 && ink->inkTop < 0,
              "actual negative bearing and overhang bounds");

      require(!f->measure(std::string_view("\xc0\xaf", 2), 20), "overlong UTF8");
      require(!f->measure("x", std::numeric_limits<double>::infinity()), "nonfinite font size");
      auto b = Builder::create(*root);
      require(bool(b), "builder");
      require(bool(b->rectangle({1, 1}, 158, 58, {245, 245, 245})), "rectangle");
      require(bool(b->text(*f, "E=mc", {8, 40}, 28, {20, 20, 20})), "text");
      const auto stem = m->advance;
      require(bool(b->text(*f, "2", {8 + stem, 24}, 17, {20, 20, 20})), "superscript");
      require(bool(b->line({5, 50}, {150, 50}, 1, {0, 0, 0})), "line");
      auto scene = std::move(*b).finish();
      require(bool(scene), "finish");
      f = std::unexpected(Error::INVALID_ARGUMENT);
      auto domain = RasterContext::create({.budget = *root});
      require(bool(domain), "raster domain");
      auto image = scene->render(*domain, {160, 60}, {255, 255, 255});
      require(bool(image), "render after original font gone");
      require(image->budget() == *root, "shared root");
      require(image->pixels().size() == 160 * 60 * 3, "pixels");
      auto edgeFont = Font::builtinSerif(*root);
      auto edgeBuilder = Builder::create(*root);
      require(bool(edgeFont) && bool(edgeBuilder), "edge owners");
      require(bool(edgeBuilder->text(*edgeFont, "jW", {2 - ink->inkLeft, 2 - ink->inkTop}, 128, {0, 0, 0})),
              "negative-bearing placement");
      auto edgeScene = std::move(*edgeBuilder).finish();
      require(bool(edgeScene), "edge scene");
      auto edgeImage = edgeScene->render(
        *domain, {int(std::ceil(ink->inkRight - ink->inkLeft)) + 4, int(std::ceil(ink->inkBottom - ink->inkTop)) + 4},
        {255, 255, 255});
      require(bool(edgeImage), "edge render");
      const auto ex = edgeImage->extent();
      for (int y = 0; y < ex.height; ++y)
        for (int x = 0; x < ex.width; ++x)
          if (y == 0 || x == 0 || y == ex.height - 1 || x == ex.width - 1) {
            const auto offset = (std::size_t(y) * ex.width + x) * 3;
            require(edgeImage->pixels()[offset] == 255 && edgeImage->pixels()[offset + 1] == 255 &&
                      edgeImage->pixels()[offset + 2] == 255,
                    "ink bounds avoid edge clipping");
          }

      bool dark = false;
      for (auto byte : image->pixels().first(45 * image->stride()))
        dark |= byte < 100;
      require(dark, "real glyph/line output");
      escaped = *image;
      std::stop_source stop;
      stop.request_stop();
      auto cancelled = scene->render(*domain, {160, 60}, {}, stop.get_token());
      require(!cancelled && cancelled.error() == Error::CANCELLED, "cancelled");
      auto denied = Builder::create(*root, {.maxCommands = 1, .maxTextBytes = 8});
      require(bool(denied), "tiny builder");
      require(bool(denied->line({0, 0}, {1, 1}, 1, {})), "first slot");
      require(!denied->line({0, 0}, {1, 1}, 1, {}), "command limit");
      auto scratch = Builder::create(*root, {.maxScratchBytes = 1});
      require(bool(scratch), "scratch builder");
      auto ff = Font::builtinSerif(*root);
      require(bool(ff), "scratch font");
      require(bool(scratch->text(*ff, "W", {0, 100}, 128, {})), "wide glyph");
      auto ss = std::move(*scratch).finish();
      require(bool(ss), "scratch scene");
      auto no = ss->render(*domain, {160, 160}, {});
      require(!no && no.error() == Error::RESOURCE_LIMIT, "safe scratch denial");
    }
    require(escaped.valid(), "image survives scene/context");
    require((*root)->usage().bytes > initial, "escaped pixel credit retained");
    escaped = {};
    require((*root)->usage().bytes == initial, "all credits released");
    auto tiny = SourceBudget::create({.maxBytes = 8192});
    require(bool(tiny), "tiny root");
    require(!Builder::create(*tiny), "admission before command storage");
    std::cout << "Drawing contracts passed\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
