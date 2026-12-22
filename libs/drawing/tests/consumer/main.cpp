#include <portals/drawing.hpp>

int main() {
  auto root = portals::SourceBudget::create();
  if (!root)
    return 1;
  auto font = portals::drawing::Font::builtinSerif(*root);
  if (!font)
    return 2;
  auto measured = font->measure("E=mc", 24);
  return measured && measured->advance > 0 && measured->inkTop < 0 ? 0 : 3;
}
