#pragma once
// Internal: the Material dynamic-colour specs 2021 + 2025 (DynamicScheme, palettes, colour roles)
// as materialyoucolor-python 3.0.x evaluates them, ported to C++ on top of material-color-utilities.

#include <string>
#include <utility>
#include <vector>

#include "cpp/cam/hct.h"

namespace qmlhost::material::spec {

enum class Variant { Monochrome = 1, Neutral, TonalSpot, Vibrant, Expressive, Fidelity, Content, Rainbow, FruitSalad };

// MaterialDynamicColors(spec="2025").all_colors evaluated on Scheme<Variant>(source, isDark, contrast)
// (spec version 2025, platform phone, 2021 fallback for variants other than
// expressive/vibrant/tonalspot/neutral), in COLOR_NAMES order.
std::vector<std::pair<std::string, material_color_utilities::Hct>>
allColors(const material_color_utilities::Hct& source, Variant variant, bool isDark, double contrastLevel = 0.0);

} // namespace qmlhost::material::spec
