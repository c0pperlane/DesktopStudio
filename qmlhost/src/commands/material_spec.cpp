// Material dynamic colour, spec 2021 + 2025, as evaluated by materialyoucolor-python 3.0.x
// (MaterialDynamicColors(spec="2025") on DynamicScheme with DEFAULT_SPEC_VERSION "2025", platform
// "phone"). Ported from material-color-utilities' TypeScript (dynamiccolor/color_spec_2021.ts,
// color_spec_2025.ts, dynamic_scheme.ts, dynamic_color.ts; Apache-2.0) and checked line by line
// against materialyoucolor v3.0.4 (MIT), whose quirks are kept on purpose:
//  - every colour accessor builds a new DynamicColor; tone-delta pairs compare roles by name;
//  - a 2025 colour "extends" its 2021 version and picks one per scheme.spec_version;
//  - variants other than expressive/vibrant/tonalspot/neutral fall back to the 2021 spec
//    (palettes, tones and tone calculation), while the *Dim roles stay the 2025 definitions;
//  - Python's round() is round-half-even (std::nearbyint here).
// HCT, contrast, temperature and math utilities come from third_party/material-color-utilities.

#include "material_spec.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <optional>

#include "cpp/contrast/contrast.h"
#include "cpp/temperature/temperature_cache.h"
#include "cpp/utils/utils.h"

namespace qmlhost::material::spec {

namespace mcu = material_color_utilities;
using mcu::Hct;
using Argb = uint32_t;

namespace {

// ---- Python-compatible helpers -----------------------------------------------------------------

double pyRound(double v) { return std::nearbyint(v); } // round-half-even, like Python 3 round()

double clampD(double lo, double hi, double v) {
	if (v < lo) return lo;
	if (v > hi) return hi;
	return v;
}

double sanitizeDeg(double d) {
	d = std::fmod(d, 360.0);
	if (d < 0) d += 360.0;
	return d;
}

bool isBlue(double hue) { return hue >= 250 && hue < 270; }
bool isYellow(double hue) { return hue >= 105 && hue < 125; }
bool isCyan(double hue) { return hue >= 170 && hue < 207; }

Hct fromHct(double h, double c, double t) { return Hct(h, c, t); }

Hct fixIfDisliked(const Hct& hct) {
	auto h = pyRound(hct.get_hue());
	bool disliked = h >= 90.0 && h <= 111.0 && pyRound(hct.get_chroma()) > 16.0 && pyRound(hct.get_tone()) < 65.0;
	return disliked ? fromHct(hct.get_hue(), hct.get_chroma(), 70.0) : hct;
}

// ---- TonalPalette / KeyColor (materialyoucolor palettes/tonal_palette.py) ------------------------

Hct keyColor(double hue, double requestedChroma) {
	std::map<int, double> cache;
	auto maxChroma = [&](int tone) {
		auto it = cache.find(tone);
		if (it != cache.end()) return it->second;
		double c = fromHct(hue, 200.0, static_cast<double>(tone)).get_chroma();
		cache[tone] = c;
		return c;
	};
	const int pivot = 50;
	const int step = 1;
	const double epsilon = 0.01;
	int lower = 0;
	int upper = 100;
	while (lower < upper) {
		int mid = (lower + upper) / 2;
		bool ascending = maxChroma(mid) < maxChroma(mid + step);
		bool sufficient = maxChroma(mid) >= requestedChroma - epsilon;
		if (sufficient) {
			if (std::abs(lower - pivot) < std::abs(upper - pivot)) {
				upper = mid;
			} else {
				if (lower == mid) return fromHct(hue, requestedChroma, static_cast<double>(lower));
				lower = mid;
			}
		} else {
			if (ascending) lower = mid + step;
			else upper = mid;
		}
	}
	return fromHct(hue, requestedChroma, static_cast<double>(lower));
}

struct Palette {
	double hue = 0;
	double chroma = 0;
	Hct key {0xff000000};
	std::map<double, Argb> cache;

	Argb tone(double t) {
		auto it = cache.find(t);
		if (it != cache.end()) return it->second;
		Argb argb;
		if (t == 99 && isYellow(this->hue)) argb = average(tone(98), tone(100));
		else argb = fromHct(this->hue, this->chroma, t).ToInt();
		cache[t] = argb;
		return argb;
	}
	Hct getHct(double t) { return Hct(tone(t)); }

	static Argb average(Argb a, Argb b) {
		auto ch = [](Argb x, int shift) { return static_cast<int>((x >> shift) & 0xff); };
		auto avg = [&](int shift) { return static_cast<int>(pyRound((ch(a, shift) + ch(b, shift)) / 2.0)) & 0xff; };
		return 0xff000000u | (static_cast<Argb>(avg(16)) << 16) | (static_cast<Argb>(avg(8)) << 8) | static_cast<Argb>(avg(0));
	}
};
using Pal = std::shared_ptr<Palette>;

Pal palFromHct(const Hct& h) {
	auto p = std::make_shared<Palette>();
	p->hue = h.get_hue();
	p->chroma = h.get_chroma();
	p->key = h;
	return p;
}

Pal palFromHueChroma(double hue, double chroma) {
	auto p = std::make_shared<Palette>();
	p->hue = hue;
	p->chroma = chroma;
	p->key = keyColor(hue, chroma);
	return p;
}

// ---- DynamicScheme ------------------------------------------------------------------------------

struct Scheme {
	Hct source {0xff000000};
	Variant variant = Variant::TonalSpot;
	double contrast = 0;
	bool dark = false;
	bool phone = true;
	int spec = 2025;
	Pal primary, secondary, tertiary, neutral, neutralVariant, error;
};

double piecewiseHue(const Hct& src, const std::vector<double>& bp, const std::vector<double>& hues) {
	auto size = std::min(bp.size() - 1, hues.size());
	double h = src.get_hue();
	for (size_t i = 0; i < size; i++)
		if (h >= bp[i] && h < bp[i + 1]) return sanitizeDeg(hues[i]);
	return h;
}

double rotatedHue(const Hct& src, const std::vector<double>& bp, const std::vector<double>& rot) {
	double rotation = piecewiseHue(src, bp, rot);
	if (std::min(bp.size() - 1, rot.size()) <= 0) rotation = 0;
	return sanitizeDeg(src.get_hue() + rotation);
}

// 2021 palettes.
Pal primary2021(Variant v, const Hct& s) {
	switch (v) {
	case Variant::Content:
	case Variant::Fidelity: return palFromHueChroma(s.get_hue(), s.get_chroma());
	case Variant::FruitSalad: return palFromHueChroma(sanitizeDeg(s.get_hue() - 50.0), 48.0);
	case Variant::Monochrome: return palFromHueChroma(s.get_hue(), 0.0);
	case Variant::Neutral: return palFromHueChroma(s.get_hue(), 12.0);
	case Variant::Rainbow: return palFromHueChroma(s.get_hue(), 48.0);
	case Variant::TonalSpot: return palFromHueChroma(s.get_hue(), 36.0);
	case Variant::Expressive: return palFromHueChroma(sanitizeDeg(s.get_hue() + 240), 40);
	case Variant::Vibrant: return palFromHueChroma(s.get_hue(), 200.0);
	}
	return nullptr;
}

Pal secondary2021(Variant v, const Hct& s) {
	switch (v) {
	case Variant::Content:
	case Variant::Fidelity: return palFromHueChroma(s.get_hue(), std::max(s.get_chroma() - 32.0, s.get_chroma() * 0.5));
	case Variant::FruitSalad: return palFromHueChroma(sanitizeDeg(s.get_hue() - 50.0), 36.0);
	case Variant::Monochrome: return palFromHueChroma(s.get_hue(), 0.0);
	case Variant::Neutral: return palFromHueChroma(s.get_hue(), 8.0);
	case Variant::Rainbow: return palFromHueChroma(s.get_hue(), 16.0);
	case Variant::TonalSpot: return palFromHueChroma(s.get_hue(), 16.0);
	case Variant::Expressive:
		return palFromHueChroma(rotatedHue(s, {0, 21, 51, 121, 151, 191, 271, 321, 360}, {45, 95, 45, 20, 45, 90, 45, 45, 45}), 24.0);
	case Variant::Vibrant:
		return palFromHueChroma(rotatedHue(s, {0, 41, 61, 101, 131, 181, 251, 301, 360}, {18, 15, 10, 12, 15, 18, 15, 12, 12}), 24.0);
	}
	return nullptr;
}

Pal tertiary2021(Variant v, const Hct& s) {
	switch (v) {
	case Variant::Content: return palFromHct(fixIfDisliked(mcu::TemperatureCache(s).GetAnalogousColors(3, 6)[2]));
	case Variant::Fidelity: return palFromHct(fixIfDisliked(mcu::TemperatureCache(s).GetComplement()));
	case Variant::FruitSalad: return palFromHueChroma(s.get_hue(), 36.0);
	case Variant::Monochrome: return palFromHueChroma(s.get_hue(), 0.0);
	case Variant::Neutral: return palFromHueChroma(s.get_hue(), 16.0);
	case Variant::Rainbow:
	case Variant::TonalSpot: return palFromHueChroma(sanitizeDeg(s.get_hue() + 60.0), 24.0);
	case Variant::Expressive:
		return palFromHueChroma(rotatedHue(s, {0, 21, 51, 121, 151, 191, 271, 321, 360}, {120, 120, 20, 45, 20, 15, 20, 120, 120}), 32.0);
	case Variant::Vibrant:
		return palFromHueChroma(rotatedHue(s, {0, 41, 61, 101, 131, 181, 251, 301, 360}, {35, 30, 20, 25, 30, 35, 30, 25, 25}), 32.0);
	}
	return nullptr;
}

Pal neutral2021(Variant v, const Hct& s) {
	switch (v) {
	case Variant::Content:
	case Variant::Fidelity: return palFromHueChroma(s.get_hue(), s.get_chroma() / 8.0);
	case Variant::FruitSalad: return palFromHueChroma(s.get_hue(), 10.0);
	case Variant::Monochrome: return palFromHueChroma(s.get_hue(), 0.0);
	case Variant::Neutral: return palFromHueChroma(s.get_hue(), 2.0);
	case Variant::Rainbow: return palFromHueChroma(s.get_hue(), 0.0);
	case Variant::TonalSpot: return palFromHueChroma(s.get_hue(), 6.0);
	case Variant::Expressive: return palFromHueChroma(sanitizeDeg(s.get_hue() + 15), 8);
	case Variant::Vibrant: return palFromHueChroma(s.get_hue(), 10);
	}
	return nullptr;
}

Pal neutralVariant2021(Variant v, const Hct& s) {
	switch (v) {
	case Variant::Content:
	case Variant::Fidelity: return palFromHueChroma(s.get_hue(), (s.get_chroma() / 8.0) + 4.0);
	case Variant::FruitSalad: return palFromHueChroma(s.get_hue(), 16.0);
	case Variant::Monochrome: return palFromHueChroma(s.get_hue(), 0.0);
	case Variant::Neutral: return palFromHueChroma(s.get_hue(), 2.0);
	case Variant::Rainbow: return palFromHueChroma(s.get_hue(), 0.0);
	case Variant::TonalSpot: return palFromHueChroma(s.get_hue(), 8.0);
	case Variant::Expressive: return palFromHueChroma(sanitizeDeg(s.get_hue() + 15), 12);
	case Variant::Vibrant: return palFromHueChroma(s.get_hue(), 12);
	}
	return nullptr;
}

// 2025 palettes (platform phone).
Pal primary2025(Variant v, const Hct& s, bool dark) {
	switch (v) {
	case Variant::Neutral: return palFromHueChroma(s.get_hue(), isBlue(s.get_hue()) ? 12 : 8);
	case Variant::TonalSpot: return palFromHueChroma(s.get_hue(), dark ? 26 : 32);
	case Variant::Expressive: return palFromHueChroma(s.get_hue(), dark ? 36 : 48);
	case Variant::Vibrant: return palFromHueChroma(s.get_hue(), 74);
	default: return primary2021(v, s);
	}
}

Pal secondary2025(Variant v, const Hct& s, bool dark) {
	switch (v) {
	case Variant::Neutral: return palFromHueChroma(s.get_hue(), isBlue(s.get_hue()) ? 6 : 4);
	case Variant::TonalSpot: return palFromHueChroma(s.get_hue(), 16);
	case Variant::Expressive:
		return palFromHueChroma(rotatedHue(s, {0, 105, 140, 204, 253, 278, 300, 333, 360}, {-160, 155, -100, 96, -96, -156, -165, -160}), dark ? 16 : 24);
	case Variant::Vibrant:
		return palFromHueChroma(rotatedHue(s, {0, 38, 105, 140, 333, 360}, {-14, 10, -14, 10, -14}), 56);
	default: return secondary2021(v, s);
	}
}

Pal tertiary2025(Variant v, const Hct& s) {
	switch (v) {
	case Variant::Neutral:
		return palFromHueChroma(rotatedHue(s, {0, 38, 105, 161, 204, 278, 333, 360}, {-32, 26, 10, -39, 24, -15, -32}), 20);
	case Variant::TonalSpot:
		return palFromHueChroma(rotatedHue(s, {0, 20, 71, 161, 333, 360}, {-40, 48, -32, 40, -32}), 28);
	case Variant::Expressive:
		return palFromHueChroma(rotatedHue(s, {0, 105, 140, 204, 253, 278, 300, 333, 360}, {-165, 160, -105, 101, -101, -160, -170, -165}), 48);
	case Variant::Vibrant:
		return palFromHueChroma(rotatedHue(s, {0, 38, 71, 105, 140, 161, 253, 333, 360}, {-72, 35, 24, -24, 62, 50, 62, -72}), 56);
	default: return tertiary2021(v, s);
	}
}

double expressiveNeutralHue(const Hct& s) { return rotatedHue(s, {0, 71, 124, 253, 278, 300, 360}, {10, 0, 10, 0, 10, 0}); }
double expressiveNeutralChroma(const Hct& s, bool dark) {
	double h = expressiveNeutralHue(s);
	return dark && isYellow(h) ? 6 : (dark ? 14 : 18);
}
double vibrantNeutralHue(const Hct& s) { return rotatedHue(s, {0, 38, 105, 140, 333, 360}, {-14, 10, -14, 10, -14}); }
double vibrantNeutralChroma(const Hct&) { return 28; }

Pal neutral2025(Variant v, const Hct& s, bool dark) {
	switch (v) {
	case Variant::Neutral: return palFromHueChroma(s.get_hue(), 1.4);
	case Variant::TonalSpot: return palFromHueChroma(s.get_hue(), 5);
	case Variant::Expressive: return palFromHueChroma(expressiveNeutralHue(s), expressiveNeutralChroma(s, dark));
	case Variant::Vibrant: return palFromHueChroma(vibrantNeutralHue(s), vibrantNeutralChroma(s));
	default: return neutral2021(v, s);
	}
}

Pal neutralVariant2025(Variant v, const Hct& s, bool dark) {
	switch (v) {
	case Variant::Neutral: return palFromHueChroma(s.get_hue(), 1.4 * 2.2);
	case Variant::TonalSpot: return palFromHueChroma(s.get_hue(), 5 * 1.7);
	case Variant::Expressive: {
		double h = expressiveNeutralHue(s);
		double c = expressiveNeutralChroma(s, dark);
		return palFromHueChroma(h, c * (h >= 105 && h < 125 ? 1.6 : 2.3));
	}
	case Variant::Vibrant: return palFromHueChroma(vibrantNeutralHue(s), vibrantNeutralChroma(s) * 1.29);
	default: return neutralVariant2021(v, s);
	}
}

Pal error2025(Variant v, const Hct& s) {
	double h = piecewiseHue(s, {0, 3, 13, 23, 33, 43, 153, 273, 360}, {12, 22, 32, 12, 22, 32, 22, 12});
	switch (v) {
	case Variant::Neutral: return palFromHueChroma(h, 50);
	case Variant::TonalSpot: return palFromHueChroma(h, 60);
	case Variant::Expressive: return palFromHueChroma(h, 64);
	case Variant::Vibrant: return palFromHueChroma(h, 80);
	default: return nullptr;
	}
}

int fallbackSpec(int spec, Variant v) {
	if (v == Variant::Expressive || v == Variant::Vibrant || v == Variant::TonalSpot || v == Variant::Neutral) return spec;
	return 2021;
}

Scheme makeScheme(const Hct& source, Variant v, double contrast, bool dark, int specRequested) {
	Scheme s;
	s.source = source;
	s.variant = v;
	s.contrast = contrast;
	s.dark = dark;
	s.spec = fallbackSpec(specRequested, v);
	if (s.spec == 2025) {
		s.primary = primary2025(v, source, dark);
		s.secondary = secondary2025(v, source, dark);
		s.tertiary = tertiary2025(v, source);
		s.neutral = neutral2025(v, source, dark);
		s.neutralVariant = neutralVariant2025(v, source, dark);
		s.error = error2025(v, source);
	} else {
		s.primary = primary2021(v, source);
		s.secondary = secondary2021(v, source);
		s.tertiary = tertiary2021(v, source);
		s.neutral = neutral2021(v, source);
		s.neutralVariant = neutralVariant2021(v, source);
	}
	if (!s.error) s.error = palFromHueChroma(25.0, 84.0);
	return s;
}

// The temporary scheme of the *Fixed 2025 tones: light, contrast 0, same palettes.
Scheme lightCopy(const Scheme& s) {
	Scheme t = s;
	t.contrast = 0;
	t.dark = false;
	t.spec = fallbackSpec(s.spec, s.variant);
	return t;
}

// ---- DynamicColor -------------------------------------------------------------------------------

struct Curve {
	double low, normal, medium, high;
	[[nodiscard]] double get(double c) const {
		auto lerp = [](double a, double b, double t) { return (1.0 - t) * a + t * b; };
		if (c <= -1.0) return low;
		if (c < 0.0) return lerp(low, normal, (c - (-1)) / 1);
		if (c < 0.5) return lerp(normal, medium, (c - 0) / 0.5);
		if (c < 1.0) return lerp(medium, high, (c - 0.5) / 0.5);
		return high;
	}
};

struct DynamicColor;
using DC = std::shared_ptr<DynamicColor>;

enum class Polarity { Darker, Lighter, Nearer, Farther, RelativeDarker, RelativeLighter };
enum class Constraint { Exact, Nearer, Farther };

struct Tdp {
	DC a, b;
	double delta = 0;
	Polarity polarity = Polarity::Nearer;
	bool stayTogether = false;
	Constraint constraint = Constraint::Exact;
};

using PalFn = std::function<Pal(const Scheme&)>;
using NumFn = std::function<double(const Scheme&)>;
using BgFn = std::function<DC(const Scheme&)>;
using CurveFn = std::function<std::optional<Curve>(const Scheme&)>;
using TdpFn = std::function<std::optional<Tdp>(const Scheme&)>;

struct DynamicColor {
	std::string name;
	PalFn palette;
	NumFn tone;
	NumFn chromaMultiplier;
	bool isBackground = false;
	BgFn background;
	BgFn secondBackground;
	CurveFn contrastCurve;
	TdpFn toneDeltaPair;
};

double getTone(const DC& c, const Scheme& s);
Hct getHct(const DC& c, const Scheme& s);

DC fromPalette(DynamicColor o) {
	if (!o.tone) {
		auto bg = o.background;
		if (!bg) o.tone = [](const Scheme&) { return 50.0; };
		else o.tone = [bg](const Scheme& s) {
			auto b = bg(s);
			return b ? getTone(b, s) : 50.0;
		};
	}
	return std::make_shared<DynamicColor>(std::move(o));
}

DC clone(const DC& c, const std::string& name) {
	auto o = *c;
	o.name = name;
	return fromPalette(std::move(o));
}

DC extend(const DC& orig, const DC& ext) {
	auto choose = [orig, ext](const Scheme& s) -> const DC& { return s.spec == 2025 ? ext : orig; };
	DynamicColor o;
	o.name = orig->name;
	o.isBackground = orig->isBackground;
	o.palette = [choose](const Scheme& s) { return choose(s)->palette(s); };
	o.tone = [choose, orig](const Scheme& s) { return choose(s)->tone ? choose(s)->tone(s) : orig->tone(s); };
	o.chromaMultiplier = [choose](const Scheme& s) { return choose(s)->chromaMultiplier ? choose(s)->chromaMultiplier(s) : 1.0; };
	o.background = [choose](const Scheme& s) -> DC { return choose(s)->background ? choose(s)->background(s) : nullptr; };
	o.secondBackground = [choose](const Scheme& s) -> DC { return choose(s)->secondBackground ? choose(s)->secondBackground(s) : nullptr; };
	o.contrastCurve = [choose](const Scheme& s) -> std::optional<Curve> {
		return choose(s)->contrastCurve ? choose(s)->contrastCurve(s) : std::nullopt;
	};
	o.toneDeltaPair = [choose](const Scheme& s) -> std::optional<Tdp> {
		return choose(s)->toneDeltaPair ? choose(s)->toneDeltaPair(s) : std::nullopt;
	};
	return std::make_shared<DynamicColor>(std::move(o));
}

bool prefersLightForeground(double tone) { return pyRound(tone) < 60.0; }

double foregroundTone(double bgTone, double ratio) {
	double lighterTone = mcu::LighterUnsafe(bgTone, ratio);
	double darkerTone = mcu::DarkerUnsafe(bgTone, ratio);
	double lighterRatio = mcu::RatioOfTones(lighterTone, bgTone);
	double darkerRatio = mcu::RatioOfTones(darkerTone, bgTone);
	if (prefersLightForeground(bgTone)) {
		bool negligible = std::abs(lighterRatio - darkerRatio) < 0.1 && lighterRatio < ratio && darkerRatio < ratio;
		return lighterRatio >= ratio || lighterRatio >= darkerRatio || negligible ? lighterTone : darkerTone;
	}
	return darkerRatio >= ratio || darkerRatio >= lighterRatio ? darkerTone : lighterTone;
}

// Shared tail of both calculation delegates (no tone-delta pair): second background handling.
double secondBackgroundTone(const DC& c, const Scheme& s, double answer, double desired) {
	if (!c->secondBackground || !c->secondBackground(s)) return answer;
	auto bg1 = c->background(s);
	auto bg2 = c->secondBackground(s);
	double t1 = getTone(bg1, s);
	double t2 = getTone(bg2, s);
	double upper = std::max(t1, t2);
	double lower = std::min(t1, t2);
	if (mcu::RatioOfTones(upper, answer) >= desired && mcu::RatioOfTones(lower, answer) >= desired) return answer;
	double lightOption = mcu::Lighter(upper, desired);
	double darkOption = mcu::Darker(lower, desired);
	int available = (lightOption != -1 ? 1 : 0) + (darkOption != -1 ? 1 : 0);
	if (prefersLightForeground(t1) || prefersLightForeground(t2)) return lightOption < 0 ? 100 : lightOption;
	if (available == 1) return lightOption != -1 ? lightOption : darkOption;
	return darkOption < 0 ? 0 : darkOption;
}

double getTone2021(const DC& c, const Scheme& s) {
	bool decreasing = s.contrast < 0;
	std::optional<Tdp> tdp;
	if (c->toneDeltaPair) tdp = c->toneDeltaPair(s);
	if (tdp) {
		auto pol = tdp->polarity;
		double delta = tdp->delta;
		bool aIsNearer = pol == Polarity::Nearer || (pol == Polarity::Lighter && !s.dark) || (pol == Polarity::Darker && s.dark);
		const DC& nearer = aIsNearer ? tdp->a : tdp->b;
		const DC& farther = aIsNearer ? tdp->b : tdp->a;
		bool amNearer = c->name == nearer->name;
		double dir = s.dark ? 1 : -1;
		double nTone = nearer->tone(s);
		double fTone = farther->tone(s);
		if (c->background && nearer->contrastCurve && farther->contrastCurve) {
			auto bg = c->background(s);
			auto nCurve = nearer->contrastCurve(s);
			auto fCurve = farther->contrastCurve(s);
			if (bg && nCurve && fCurve) {
				double bgTone = getTone(bg, s);
				double nContrast = nCurve->get(s.contrast);
				double fContrast = fCurve->get(s.contrast);
				if (mcu::RatioOfTones(bgTone, nTone) < nContrast) nTone = foregroundTone(bgTone, nContrast);
				if (mcu::RatioOfTones(bgTone, fTone) < fContrast) fTone = foregroundTone(bgTone, fContrast);
				if (decreasing) {
					nTone = foregroundTone(bgTone, nContrast);
					fTone = foregroundTone(bgTone, fContrast);
				}
			}
		}
		if ((fTone - nTone) * dir < delta) {
			fTone = clampD(0, 100, nTone + delta * dir);
			if (!((fTone - nTone) * dir >= delta)) nTone = clampD(0, 100, fTone - delta * dir);
		}
		if (50 <= nTone && nTone < 60) {
			if (dir > 0) {
				nTone = 60;
				fTone = std::max(fTone, nTone + delta * dir);
			} else {
				nTone = 49;
				fTone = std::min(fTone, nTone + delta * dir);
			}
		} else if (50 <= fTone && fTone < 60) {
			if (tdp->stayTogether) {
				if (dir > 0) {
					nTone = 60;
					fTone = std::max(fTone, nTone + delta * dir);
				} else {
					nTone = 49;
					fTone = std::min(fTone, nTone + delta * dir);
				}
			} else {
				fTone = dir > 0 ? 60 : 49;
			}
		}
		return amNearer ? nTone : fTone;
	}
	double answer = c->tone(s);
	if (!c->background || !c->background(s) || !c->contrastCurve || !c->contrastCurve(s)) return answer;
	double bgTone = getTone(c->background(s), s);
	double desired = c->contrastCurve(s)->get(s.contrast);
	if (!(mcu::RatioOfTones(bgTone, answer) >= desired)) answer = foregroundTone(bgTone, desired);
	if (decreasing) answer = foregroundTone(bgTone, desired);
	if (c->isBackground && 50 <= answer && answer < 60) answer = mcu::RatioOfTones(49, bgTone) >= desired ? 49 : 60;
	return secondBackgroundTone(c, s, answer, desired);
}

bool isFixedDimName(const std::string& name) {
	std::string l = name;
	std::transform(l.begin(), l.end(), l.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
	auto ends = [&](const std::string& suf) { return l.size() >= suf.size() && l.compare(l.size() - suf.size(), suf.size(), suf) == 0; };
	return ends("_fixed_dim") || ends("fixeddim");
}

double getTone2025(const DC& c, const Scheme& s) {
	std::optional<Tdp> tdp;
	if (c->toneDeltaPair) tdp = c->toneDeltaPair(s);
	if (tdp) {
		auto pol = tdp->polarity;
		double absDelta = pol == Polarity::Darker || (pol == Polarity::RelativeLighter && s.dark) || (pol == Polarity::RelativeDarker && !s.dark)
		                      ? -tdp->delta
		                      : tdp->delta;
		bool amA = c->name == tdp->a->name;
		const DC& self = amA ? tdp->a : tdp->b;
		const DC& ref = amA ? tdp->b : tdp->a;
		double selfTone = self->tone(s);
		double refTone = getTone(ref, s);
		double rel = absDelta * (amA ? 1 : -1);
		switch (tdp->constraint) {
		case Constraint::Exact: selfTone = clampD(0, 100, refTone + rel); break;
		case Constraint::Nearer:
			if (rel > 0) selfTone = clampD(0, 100, clampD(refTone, refTone + rel, selfTone));
			else selfTone = clampD(0, 100, clampD(refTone + rel, refTone, selfTone));
			break;
		case Constraint::Farther:
			if (rel > 0) selfTone = clampD(refTone + rel, 100, selfTone);
			else selfTone = clampD(0, refTone + rel, selfTone);
			break;
		}
		if (c->background && c->contrastCurve) {
			auto bg = c->background(s);
			auto curve = c->contrastCurve(s);
			if (bg && curve) {
				double bgTone = getTone(bg, s);
				double selfContrast = curve->get(s.contrast);
				if (!(mcu::RatioOfTones(bgTone, selfTone) >= selfContrast && s.contrast >= 0)) selfTone = foregroundTone(bgTone, selfContrast);
			}
		}
		if (c->isBackground && !isFixedDimName(c->name)) selfTone = selfTone >= 57 ? clampD(65, 100, selfTone) : clampD(0, 49, selfTone);
		return selfTone;
	}
	double answer = c->tone(s);
	if (!c->background || !c->background(s) || !c->contrastCurve || !c->contrastCurve(s)) return answer;
	double bgTone = getTone(c->background(s), s);
	double desired = c->contrastCurve(s)->get(s.contrast);
	if (!(mcu::RatioOfTones(bgTone, answer) >= desired && s.contrast >= 0)) answer = foregroundTone(bgTone, desired);
	if (c->isBackground && !isFixedDimName(c->name)) answer = answer >= 57 ? clampD(65, 100, answer) : clampD(0, 49, answer);
	return secondBackgroundTone(c, s, answer, desired);
}

double getTone(const DC& c, const Scheme& s) { return s.spec == 2025 ? getTone2025(c, s) : getTone2021(c, s); }

Hct getHct(const DC& c, const Scheme& s) {
	auto pal = c->palette(s);
	double tone = getTone(c, s);
	if (s.spec == 2025) {
		double mult = c->chromaMultiplier ? c->chromaMultiplier(s) : 1;
		return fromHct(pal->hue, pal->chroma * mult, tone);
	}
	return pal->getHct(tone);
}

// ---- spec helpers -------------------------------------------------------------------------------

double findBestToneForChroma(double hue, double chroma, double tone, bool byDecreasingTone) {
	double answer = tone;
	Hct best = fromHct(hue, chroma, answer);
	while (best.get_chroma() < chroma) {
		if (tone < 0 || tone > 100) break;
		tone += byDecreasingTone ? -1.0 : 1.0;
		Hct candidate = fromHct(hue, chroma, tone);
		if (best.get_chroma() < candidate.get_chroma()) {
			best = candidate;
			answer = tone;
		}
	}
	return answer;
}

double tMaxC(const Pal& p, double lo = 0, double hi = 100, double mult = 1) {
	return clampD(lo, hi, findBestToneForChroma(p->hue, p->chroma * mult, 100, true));
}
double tMinC(const Pal& p, double lo = 0, double hi = 100) { return clampD(lo, hi, findBestToneForChroma(p->hue, p->chroma, 0, false)); }

double findDesiredChromaByTone(double hue, double chroma, double tone, bool byDecreasingTone) {
	double answer = tone;
	Hct closest = fromHct(hue, chroma, tone);
	if (closest.get_chroma() < chroma) {
		double peak = closest.get_chroma();
		while (closest.get_chroma() < chroma) {
			answer += byDecreasingTone ? -1.0 : 1.0;
			Hct potential = fromHct(hue, chroma, answer);
			if (peak > potential.get_chroma()) break;
			if (std::abs(potential.get_chroma() - chroma) < 0.4) break;
			if (std::abs(potential.get_chroma() - chroma) < std::abs(closest.get_chroma() - chroma)) closest = potential;
			peak = std::max(peak, potential.get_chroma());
		}
	}
	return answer;
}

Curve getCurve(double c) {
	if (c == 1.5) return {1.5, 1.5, 3, 5.5};
	if (c == 3) return {3, 3, 4.5, 7};
	if (c == 4.5) return {4.5, 4.5, 7, 11};
	if (c == 6) return {6, 6, 7, 11};
	if (c == 7) return {7, 7, 11, 21};
	if (c == 9) return {9, 9, 11, 21};
	if (c == 11) return {11, 11, 21, 21};
	if (c == 21) return {21, 21, 21, 21};
	return {c, c, 7, 21};
}

bool mono(const Scheme& s) { return s.variant == Variant::Monochrome; }
bool fidelity(const Scheme& s) { return s.variant == Variant::Fidelity || s.variant == Variant::Content; }

PalFn P(Pal Scheme::*m) {
	return [m](const Scheme& s) { return s.*m; };
}
CurveFn C(double l, double n, double m, double h) {
	return [=](const Scheme&) -> std::optional<Curve> { return Curve {l, n, m, h}; };
}
CurveFn G(double c) {
	return [=](const Scheme&) -> std::optional<Curve> { return getCurve(c); };
}
template <class F>
BgFn B(F f) {
	return [f](const Scheme&) -> DC { return f(); };
}
CurveFn containerCurve2025() {
	return [](const Scheme& s) -> std::optional<Curve> {
		if (s.contrast > 0) return getCurve(1.5);
		return std::nullopt;
	};
}

// ---- colour roles (public accessors = MaterialDynamicColors(spec="2025")) -----------------------

DC primaryPaletteKeyColor();
DC secondaryPaletteKeyColor();
DC tertiaryPaletteKeyColor();
DC neutralPaletteKeyColor();
DC neutralVariantPaletteKeyColor();
DC errorPaletteKeyColor();
DC background();
DC onBackground();
DC surface();
DC surfaceDim();
DC surfaceBright();
DC surfaceContainerLowest();
DC surfaceContainerLow();
DC surfaceContainer();
DC surfaceContainerHigh();
DC surfaceContainerHighest();
DC onSurface();
DC surfaceVariant();
DC onSurfaceVariant();
DC inverseSurface();
DC inverseOnSurface();
DC outline();
DC outlineVariant();
DC shadow();
DC scrim();
DC surfaceTint();
DC primary();
DC primaryDim();
DC onPrimary();
DC primaryContainer();
DC onPrimaryContainer();
DC inversePrimary();
DC secondary();
DC secondaryDim();
DC onSecondary();
DC secondaryContainer();
DC onSecondaryContainer();
DC tertiary();
DC tertiaryDim();
DC onTertiary();
DC tertiaryContainer();
DC onTertiaryContainer();
DC error();
DC errorDim();
DC onError();
DC errorContainer();
DC onErrorContainer();
DC primaryFixed();
DC primaryFixedDim();
DC onPrimaryFixed();
DC onPrimaryFixedVariant();
DC secondaryFixed();
DC secondaryFixedDim();
DC onSecondaryFixed();
DC onSecondaryFixedVariant();
DC tertiaryFixed();
DC tertiaryFixedDim();
DC onTertiaryFixed();
DC onTertiaryFixedVariant();

DC highestSurface(const Scheme& s) { return s.dark ? surfaceBright() : surfaceDim(); }
BgFn highest() {
	return [](const Scheme& s) { return highestSurface(s); };
}

// Palette key colours (2021 only).
DC keyColorRole(const char* name, Pal Scheme::*m) {
	return fromPalette({.name = name, .palette = P(m), .tone = [m](const Scheme& s) { return (s.*m)->key.get_tone(); }});
}
DC primaryPaletteKeyColor() { return keyColorRole("primaryPaletteKeyColor", &Scheme::primary); }
DC secondaryPaletteKeyColor() { return keyColorRole("secondaryPaletteKeyColor", &Scheme::secondary); }
DC tertiaryPaletteKeyColor() { return keyColorRole("tertiaryPaletteKeyColor", &Scheme::tertiary); }
DC neutralPaletteKeyColor() { return keyColorRole("neutralPaletteKeyColor", &Scheme::neutral); }
DC neutralVariantPaletteKeyColor() { return keyColorRole("neutralVariantPaletteKeyColor", &Scheme::neutralVariant); }
DC errorPaletteKeyColor() { return keyColorRole("errorPaletteKeyColor", &Scheme::error); }

// Surfaces.
DC surface2021(const char* name) {
	return fromPalette({.name = name, .palette = P(&Scheme::neutral), .tone = [](const Scheme& s) { return s.dark ? 6.0 : 98.0; }, .isBackground = true});
}

DC surface() {
	auto c25 = fromPalette({.name = "surface",
	                        .palette = P(&Scheme::neutral),
	                        .tone = [](const Scheme& s) -> double {
		                        if (s.dark) return 4;
		                        if (isYellow(s.neutral->hue)) return 99;
		                        if (s.variant == Variant::Vibrant) return 97;
		                        return 98;
	                        },
	                        .isBackground = true});
	return extend(surface2021("surface"), c25);
}

DC background() { return extend(surface2021("background"), clone(surface(), "background")); }

DC onBackground() {
	auto c21 = fromPalette({.name = "onBackground",
	                        .palette = P(&Scheme::neutral),
	                        .tone = [](const Scheme& s) { return s.dark ? 90.0 : 10.0; },
	                        .background = B([] { return background(); }),
	                        .contrastCurve = C(3, 3, 4.5, 7)});
	auto c25 = clone(onSurface(), "onBackground");
	c25->tone = [](const Scheme& s) { return getTone(onSurface(), s); };
	return extend(c21, c25);
}

DC surfaceDim() {
	auto c21 = fromPalette({.name = "surfaceDim",
	                        .palette = P(&Scheme::neutral),
	                        .tone = [](const Scheme& s) { return s.dark ? 6.0 : Curve {87, 87, 80, 75}.get(s.contrast); },
	                        .isBackground = true});
	auto c25 = fromPalette({.name = "surfaceDim",
	                        .palette = P(&Scheme::neutral),
	                        .tone = [](const Scheme& s) -> double {
		                        if (s.dark) return 4;
		                        if (isYellow(s.neutral->hue)) return 90;
		                        if (s.variant == Variant::Vibrant) return 85;
		                        return 87;
	                        },
	                        .chromaMultiplier = [](const Scheme& s) -> double {
		                        if (!s.dark) {
			                        if (s.variant == Variant::Neutral) return 2.5;
			                        if (s.variant == Variant::TonalSpot) return 1.7;
			                        if (s.variant == Variant::Expressive) return isYellow(s.neutral->hue) ? 2.7 : 1.75;
			                        if (s.variant == Variant::Vibrant) return 1.36;
		                        }
		                        return 1.0;
	                        },
	                        .isBackground = true});
	return extend(c21, c25);
}

DC surfaceBright() {
	auto c21 = fromPalette({.name = "surfaceBright",
	                        .palette = P(&Scheme::neutral),
	                        .tone = [](const Scheme& s) { return s.dark ? Curve {24, 24, 29, 34}.get(s.contrast) : 98.0; },
	                        .isBackground = true});
	auto c25 = fromPalette({.name = "surfaceBright",
	                        .palette = P(&Scheme::neutral),
	                        .tone = [](const Scheme& s) -> double {
		                        if (s.dark) return 18;
		                        if (isYellow(s.neutral->hue)) return 99;
		                        if (s.variant == Variant::Vibrant) return 97;
		                        return 98;
	                        },
	                        .chromaMultiplier = [](const Scheme& s) -> double {
		                        if (s.dark) {
			                        if (s.variant == Variant::Neutral) return 2.5;
			                        if (s.variant == Variant::TonalSpot) return 1.7;
			                        if (s.variant == Variant::Expressive) return isYellow(s.neutral->hue) ? 2.7 : 1.75;
			                        if (s.variant == Variant::Vibrant) return 1.36;
		                        }
		                        return 1.0;
	                        },
	                        .isBackground = true});
	return extend(c21, c25);
}

DC surfaceContainerLowest() {
	auto c21 = fromPalette({.name = "surfaceContainerLowest",
	                        .palette = P(&Scheme::neutral),
	                        .tone = [](const Scheme& s) { return s.dark ? Curve {4, 4, 2, 0}.get(s.contrast) : 100.0; },
	                        .isBackground = true});
	auto c25 = fromPalette({.name = "surfaceContainerLowest",
	                        .palette = P(&Scheme::neutral),
	                        .tone = [](const Scheme& s) { return s.dark ? 0.0 : 100.0; },
	                        .isBackground = true});
	return extend(c21, c25);
}

// Shared shape of the 2025 surface containers.
struct ContainerSpec {
	double dark, yellow, vibrant, other;
	double mulNeutral, mulTonal, mulExprYellow, mulExpr, mulVibrant;
};

DC container(const char* name, Curve dark21, Curve light21, ContainerSpec c, bool platformGated) {
	auto c21 = fromPalette({.name = name,
	                        .palette = P(&Scheme::neutral),
	                        .tone = [=](const Scheme& s) { return s.dark ? dark21.get(s.contrast) : light21.get(s.contrast); },
	                        .isBackground = true});
	(void)platformGated; // phone only: the watch branches are not ported
	auto c25 = fromPalette({.name = name,
	                        .palette = P(&Scheme::neutral),
	                        .tone = [=](const Scheme& s) -> double {
		                        if (s.dark) return c.dark;
		                        if (isYellow(s.neutral->hue)) return c.yellow;
		                        if (s.variant == Variant::Vibrant) return c.vibrant;
		                        return c.other;
	                        },
	                        .chromaMultiplier = [=](const Scheme& s) -> double {
		                        if (s.variant == Variant::Neutral) return c.mulNeutral;
		                        if (s.variant == Variant::TonalSpot) return c.mulTonal;
		                        if (s.variant == Variant::Expressive) return isYellow(s.neutral->hue) ? c.mulExprYellow : c.mulExpr;
		                        if (s.variant == Variant::Vibrant) return c.mulVibrant;
		                        return 1.0;
	                        },
	                        .isBackground = true});
	return extend(c21, c25);
}

DC surfaceContainerLow() {
	return container("surfaceContainerLow", {10, 10, 11, 12}, {96, 96, 96, 95}, {6, 98, 95, 96, 1.3, 1.25, 1.3, 1.15, 1.08}, true);
}
DC surfaceContainer() {
	return container("surfaceContainer", {12, 12, 16, 20}, {94, 94, 92, 90}, {9, 96, 92, 94, 1.6, 1.4, 1.6, 1.3, 1.15}, true);
}
DC surfaceContainerHigh() {
	return container("surfaceContainerHigh", {17, 17, 21, 25}, {92, 92, 88, 85}, {12, 94, 90, 92, 1.9, 1.5, 1.95, 1.45, 1.22}, true);
}
DC surfaceContainerHighest() {
	return container("surfaceContainerHighest", {22, 22, 26, 30}, {90, 90, 84, 80}, {15, 92, 88, 90, 2.2, 1.7, 2.3, 1.6, 1.29}, false);
}

double neutralTextMultiplier(const Scheme& s) {
	if (s.variant == Variant::Neutral) return 2.2;
	if (s.variant == Variant::TonalSpot) return 1.7;
	if (s.variant == Variant::Expressive) {
		if (isYellow(s.neutral->hue) && s.dark) return 3.0;
		return isYellow(s.neutral->hue) ? 2.3 : 1.6;
	}
	return 1.0;
}

DC onSurface() {
	auto c21 = fromPalette({.name = "onSurface",
	                        .palette = P(&Scheme::neutral),
	                        .tone = [](const Scheme& s) { return s.dark ? 90.0 : 10.0; },
	                        .background = highest(),
	                        .contrastCurve = C(4.5, 7, 11, 21)});
	auto c25 = fromPalette({.name = "onSurface",
	                        .palette = P(&Scheme::neutral),
	                        .tone = [](const Scheme& s) -> double {
		                        if (s.variant == Variant::Vibrant) return tMaxC(s.neutral, 0, 100, 1.1);
		                        auto bg = highestSurface(s);
		                        return bg ? getTone(bg, s) : 50;
	                        },
	                        .chromaMultiplier = neutralTextMultiplier,
	                        .background = highest(),
	                        .contrastCurve = [](const Scheme& s) -> std::optional<Curve> { return s.dark ? getCurve(11) : getCurve(9); }});
	return extend(c21, c25);
}

DC surfaceVariant() {
	auto c21 = fromPalette({.name = "surfaceVariant",
	                        .palette = P(&Scheme::neutralVariant),
	                        .tone = [](const Scheme& s) { return s.dark ? 30.0 : 90.0; },
	                        .isBackground = true});
	return extend(c21, clone(surfaceContainerHighest(), "surfaceVariant"));
}

DC onSurfaceVariant() {
	auto c21 = fromPalette({.name = "onSurfaceVariant",
	                        .palette = P(&Scheme::neutralVariant),
	                        .tone = [](const Scheme& s) { return s.dark ? 80.0 : 30.0; },
	                        .background = highest(),
	                        .contrastCurve = C(3, 4.5, 7, 11)});
	auto c25 = fromPalette({.name = "onSurfaceVariant",
	                        .palette = P(&Scheme::neutral),
	                        .chromaMultiplier = neutralTextMultiplier,
	                        .background = highest(),
	                        .contrastCurve = [](const Scheme& s) -> std::optional<Curve> { return s.dark ? getCurve(6) : getCurve(4.5); }});
	return extend(c21, c25);
}

DC inverseSurface() {
	auto c21 = fromPalette({.name = "inverseSurface",
	                        .palette = P(&Scheme::neutral),
	                        .tone = [](const Scheme& s) { return s.dark ? 90.0 : 20.0; },
	                        .isBackground = true});
	auto c25 = fromPalette({.name = "inverseSurface",
	                        .palette = P(&Scheme::neutral),
	                        .tone = [](const Scheme& s) { return s.dark ? 98.0 : 4.0; },
	                        .isBackground = true});
	return extend(c21, c25);
}

DC inverseOnSurface() {
	auto c21 = fromPalette({.name = "inverseOnSurface",
	                        .palette = P(&Scheme::neutral),
	                        .tone = [](const Scheme& s) { return s.dark ? 20.0 : 95.0; },
	                        .background = B([] { return inverseSurface(); }),
	                        .contrastCurve = C(4.5, 7, 11, 21)});
	auto c25 = fromPalette({.name = "inverseOnSurface",
	                        .palette = P(&Scheme::neutral),
	                        .background = B([] { return inverseSurface(); }),
	                        .contrastCurve = G(7)});
	return extend(c21, c25);
}

DC outline() {
	auto c21 = fromPalette({.name = "outline",
	                        .palette = P(&Scheme::neutralVariant),
	                        .tone = [](const Scheme& s) { return s.dark ? 60.0 : 50.0; },
	                        .background = highest(),
	                        .contrastCurve = C(1.5, 3, 4.5, 7)});
	auto c25 = fromPalette({.name = "outline",
	                        .palette = P(&Scheme::neutral),
	                        .chromaMultiplier = neutralTextMultiplier,
	                        .background = highest(),
	                        .contrastCurve = G(3)});
	return extend(c21, c25);
}

DC outlineVariant() {
	auto c21 = fromPalette({.name = "outlineVariant",
	                        .palette = P(&Scheme::neutralVariant),
	                        .tone = [](const Scheme& s) { return s.dark ? 30.0 : 80.0; },
	                        .background = highest(),
	                        .contrastCurve = C(1, 1, 3, 4.5)});
	auto c25 = fromPalette({.name = "outlineVariant",
	                        .palette = P(&Scheme::neutral),
	                        .chromaMultiplier = neutralTextMultiplier,
	                        .background = highest(),
	                        .contrastCurve = G(1.5)});
	return extend(c21, c25);
}

DC shadow() { return fromPalette({.name = "shadow", .palette = P(&Scheme::neutral), .tone = [](const Scheme&) { return 0.0; }}); }
DC scrim() { return fromPalette({.name = "scrim", .palette = P(&Scheme::neutral), .tone = [](const Scheme&) { return 0.0; }}); }

// Accent groups -----------------------------------------------------------------------------------

TdpFn pair21(DC (*a)(), DC (*b)(), Polarity pol, bool together) {
	return [=](const Scheme&) -> std::optional<Tdp> { return Tdp {a(), b(), 10, pol, together}; };
}
TdpFn pair25(DC (*a)(), DC (*b)(), double delta, Polarity pol, Constraint con) {
	return [=](const Scheme&) -> std::optional<Tdp> { return Tdp {a(), b(), delta, pol, true, con}; };
}

DC surfaceTint() {
	auto c21 = fromPalette({.name = "surfaceTint",
	                        .palette = P(&Scheme::primary),
	                        .tone = [](const Scheme& s) { return s.dark ? 80.0 : 40.0; },
	                        .isBackground = true});
	return extend(c21, clone(primary(), "surfaceTint"));
}

DC primary() {
	auto c21 = fromPalette({.name = "primary",
	                        .palette = P(&Scheme::primary),
	                        .tone = [](const Scheme& s) { return mono(s) ? (s.dark ? 100.0 : 0.0) : (s.dark ? 80.0 : 40.0); },
	                        .isBackground = true,
	                        .background = highest(),
	                        .contrastCurve = C(3, 4.5, 7, 7),
	                        .toneDeltaPair = pair21(primaryContainer, primary, Polarity::Nearer, false)});
	auto c25 = fromPalette({.name = "primary",
	                        .palette = P(&Scheme::primary),
	                        .tone = [](const Scheme& s) -> double {
		                        switch (s.variant) {
		                        case Variant::Neutral: return s.dark ? 80 : 40;
		                        case Variant::TonalSpot: return s.dark ? 80 : tMaxC(s.primary);
		                        case Variant::Expressive:
			                        if (isYellow(s.primary->hue)) return tMaxC(s.primary, 0, 25);
			                        if (isCyan(s.primary->hue)) return tMaxC(s.primary, 0, 88);
			                        return tMaxC(s.primary, 0, 98);
		                        case Variant::Vibrant:
			                        if (isCyan(s.primary->hue)) return tMaxC(s.primary, 0, 88);
			                        return tMaxC(s.primary, 0, 98);
		                        default: return 0.0;
		                        }
	                        },
	                        .isBackground = true,
	                        .background = highest(),
	                        .contrastCurve = G(4.5),
	                        .toneDeltaPair = pair25(primaryContainer, primary, 5, Polarity::RelativeLighter, Constraint::Farther)});
	return extend(c21, c25);
}

DC primaryDim() {
	return fromPalette({.name = "primaryDim",
	                    .palette = P(&Scheme::primary),
	                    .tone = [](const Scheme& s) {
		                    if (s.variant == Variant::Neutral) return 85.0;
		                    if (s.variant == Variant::TonalSpot) return tMaxC(s.primary, 0, 90);
		                    return tMaxC(s.primary);
	                    },
	                    .isBackground = true,
	                    .background = B([] { return surfaceContainerHigh(); }),
	                    .contrastCurve = G(4.5),
	                    .toneDeltaPair = pair25(primaryDim, primary, 5, Polarity::Darker, Constraint::Farther)});
}

DC onPrimary() {
	auto c21 = fromPalette({.name = "onPrimary",
	                        .palette = P(&Scheme::primary),
	                        .tone = [](const Scheme& s) { return mono(s) ? (s.dark ? 10.0 : 90.0) : (s.dark ? 20.0 : 100.0); },
	                        .background = B([] { return primary(); }),
	                        .contrastCurve = C(4.5, 7, 11, 21)});
	auto c25 = fromPalette({.name = "onPrimary", .palette = P(&Scheme::primary), .background = B([] { return primary(); }), .contrastCurve = G(6)});
	return extend(c21, c25);
}

DC primaryContainer() {
	auto c21 = fromPalette({.name = "primaryContainer",
	                        .palette = P(&Scheme::primary),
	                        .tone = [](const Scheme& s) {
		                        if (fidelity(s)) return s.source.get_tone();
		                        return mono(s) ? (s.dark ? 85.0 : 25.0) : (s.dark ? 30.0 : 90.0);
	                        },
	                        .isBackground = true,
	                        .background = highest(),
	                        .contrastCurve = C(1, 1, 3, 4.5),
	                        .toneDeltaPair = pair21(primaryContainer, primary, Polarity::Nearer, false)});
	auto c25 = fromPalette({.name = "primaryContainer",
	                        .palette = P(&Scheme::primary),
	                        .tone = [](const Scheme& s) -> double {
		                        switch (s.variant) {
		                        case Variant::Neutral: return s.dark ? 30 : 90;
		                        case Variant::TonalSpot: return s.dark ? tMinC(s.primary, 35, 93) : tMaxC(s.primary, 0, 90);
		                        case Variant::Expressive:
			                        if (s.dark) return tMaxC(s.primary, 30, 93);
			                        return isCyan(s.primary->hue) ? tMaxC(s.primary, 78, 88) : tMaxC(s.primary, 78, 90);
		                        case Variant::Vibrant:
			                        if (s.dark) return tMinC(s.primary, 66, 93);
			                        return isCyan(s.primary->hue) ? tMaxC(s.primary, 66, 88) : tMaxC(s.primary, 66, 93);
		                        default: return 0.0;
		                        }
	                        },
	                        .isBackground = true,
	                        .background = highest(),
	                        .contrastCurve = containerCurve2025(),
	                        .toneDeltaPair = [](const Scheme&) -> std::optional<Tdp> { return std::nullopt; }});
	return extend(c21, c25);
}

DC onPrimaryContainer() {
	auto c21 = fromPalette({.name = "onPrimaryContainer",
	                        .palette = P(&Scheme::primary),
	                        .tone = [](const Scheme& s) {
		                        if (fidelity(s)) return foregroundTone(primaryContainer()->tone(s), 4.5);
		                        return mono(s) ? (s.dark ? 0.0 : 100.0) : (s.dark ? 90.0 : 30.0);
	                        },
	                        .background = B([] { return primaryContainer(); }),
	                        .contrastCurve = C(3, 4.5, 7, 11)});
	auto c25 = fromPalette(
		{.name = "onPrimaryContainer", .palette = P(&Scheme::primary), .background = B([] { return primaryContainer(); }), .contrastCurve = G(6)});
	return extend(c21, c25);
}

DC inversePrimary() {
	auto c21 = fromPalette({.name = "inversePrimary",
	                        .palette = P(&Scheme::primary),
	                        .tone = [](const Scheme& s) { return s.dark ? 40.0 : 80.0; },
	                        .background = B([] { return inverseSurface(); }),
	                        .contrastCurve = C(3, 4.5, 7, 7)});
	auto c25 = fromPalette({.name = "inversePrimary",
	                        .palette = P(&Scheme::primary),
	                        .tone = [](const Scheme& s) { return tMaxC(s.primary); },
	                        .background = B([] { return inverseSurface(); }),
	                        .contrastCurve = G(6)});
	return extend(c21, c25);
}

DC secondary() {
	auto c21 = fromPalette({.name = "secondary",
	                        .palette = P(&Scheme::secondary),
	                        .tone = [](const Scheme& s) { return s.dark ? 80.0 : 40.0; },
	                        .isBackground = true,
	                        .background = highest(),
	                        .contrastCurve = C(3, 4.5, 7, 7),
	                        .toneDeltaPair = pair21(secondaryContainer, secondary, Polarity::Nearer, false)});
	auto c25 = fromPalette({.name = "secondary",
	                        .palette = P(&Scheme::secondary),
	                        .tone = [](const Scheme& s) -> double {
		                        if (s.variant == Variant::Neutral) return s.dark ? tMinC(s.secondary, 0, 98) : tMaxC(s.secondary);
		                        if (s.variant == Variant::Vibrant) return s.dark ? tMaxC(s.secondary, 0, 90) : tMaxC(s.secondary, 0, 98);
		                        return s.dark ? 80 : tMaxC(s.secondary);
	                        },
	                        .isBackground = true,
	                        .background = highest(),
	                        .contrastCurve = G(4.5),
	                        .toneDeltaPair = pair25(secondaryContainer, secondary, 5, Polarity::RelativeLighter, Constraint::Farther)});
	return extend(c21, c25);
}

DC secondaryDim() {
	return fromPalette({.name = "secondaryDim",
	                    .palette = P(&Scheme::secondary),
	                    .tone = [](const Scheme& s) { return s.variant == Variant::Neutral ? 85.0 : tMaxC(s.secondary, 0, 90); },
	                    .isBackground = true,
	                    .background = B([] { return surfaceContainerHigh(); }),
	                    .contrastCurve = G(4.5),
	                    .toneDeltaPair = pair25(secondaryDim, secondary, 5, Polarity::Darker, Constraint::Farther)});
}

DC onSecondary() {
	auto c21 = fromPalette({.name = "onSecondary",
	                        .palette = P(&Scheme::secondary),
	                        .tone = [](const Scheme& s) { return mono(s) ? (s.dark ? 10.0 : 100.0) : (s.dark ? 20.0 : 100.0); },
	                        .background = B([] { return secondary(); }),
	                        .contrastCurve = C(4.5, 7, 11, 21)});
	auto c25 =
		fromPalette({.name = "onSecondary", .palette = P(&Scheme::secondary), .background = B([] { return secondary(); }), .contrastCurve = G(6)});
	return extend(c21, c25);
}

DC secondaryContainer() {
	auto c21 = fromPalette({.name = "secondaryContainer",
	                        .palette = P(&Scheme::secondary),
	                        .tone = [](const Scheme& s) {
		                        if (mono(s)) return s.dark ? 30.0 : 85.0;
		                        if (fidelity(s)) return findDesiredChromaByTone(s.secondary->hue, s.secondary->chroma, s.dark ? 30 : 90, !s.dark);
		                        return s.dark ? 30.0 : 90.0;
	                        },
	                        .isBackground = true,
	                        .background = highest(),
	                        .contrastCurve = C(1, 1, 3, 4.5),
	                        .toneDeltaPair = pair21(secondaryContainer, secondary, Polarity::Nearer, false)});
	auto c25 = fromPalette({.name = "secondaryContainer",
	                        .palette = P(&Scheme::secondary),
	                        .tone = [](const Scheme& s) -> double {
		                        if (s.variant == Variant::Vibrant) return s.dark ? tMinC(s.secondary, 30, 40) : tMaxC(s.secondary, 84, 90);
		                        if (s.variant == Variant::Expressive) return s.dark ? 15 : tMaxC(s.secondary, 90, 95);
		                        return s.dark ? 25 : 90;
	                        },
	                        .isBackground = true,
	                        .background = highest(),
	                        .contrastCurve = containerCurve2025(),
	                        .toneDeltaPair = [](const Scheme&) -> std::optional<Tdp> { return std::nullopt; }});
	return extend(c21, c25);
}

DC onSecondaryContainer() {
	auto c21 = fromPalette({.name = "onSecondaryContainer",
	                        .palette = P(&Scheme::secondary),
	                        .tone = [](const Scheme& s) {
		                        if (mono(s)) return s.dark ? 90.0 : 10.0;
		                        if (fidelity(s)) return foregroundTone(secondaryContainer()->tone(s), 4.5);
		                        return s.dark ? 90.0 : 30.0;
	                        },
	                        .background = B([] { return secondaryContainer(); }),
	                        .contrastCurve = C(3, 4.5, 7, 11)});
	auto c25 = fromPalette({.name = "onSecondaryContainer",
	                        .palette = P(&Scheme::secondary),
	                        .background = B([] { return secondaryContainer(); }),
	                        .contrastCurve = G(6)});
	return extend(c21, c25);
}

DC tertiary() {
	auto c21 = fromPalette({.name = "tertiary",
	                        .palette = P(&Scheme::tertiary),
	                        .tone = [](const Scheme& s) { return mono(s) ? (s.dark ? 90.0 : 25.0) : (s.dark ? 80.0 : 40.0); },
	                        .isBackground = true,
	                        .background = highest(),
	                        .contrastCurve = C(3, 4.5, 7, 7),
	                        .toneDeltaPair = pair21(tertiaryContainer, tertiary, Polarity::Nearer, false)});
	auto c25 = fromPalette({.name = "tertiary",
	                        .palette = P(&Scheme::tertiary),
	                        .tone = [](const Scheme& s) -> double {
		                        if (s.variant == Variant::Expressive || s.variant == Variant::Vibrant) {
			                        if (isCyan(s.tertiary->hue)) return tMaxC(s.tertiary, 0, 88);
			                        return s.dark ? tMaxC(s.tertiary, 0, 98) : tMaxC(s.tertiary, 0, 100);
		                        }
		                        return s.dark ? tMaxC(s.tertiary, 0, 98) : tMaxC(s.tertiary);
	                        },
	                        .isBackground = true,
	                        .background = highest(),
	                        .contrastCurve = G(4.5),
	                        .toneDeltaPair = pair25(tertiaryContainer, tertiary, 5, Polarity::RelativeLighter, Constraint::Farther)});
	return extend(c21, c25);
}

DC tertiaryDim() {
	return fromPalette({.name = "tertiaryDim",
	                    .palette = P(&Scheme::tertiary),
	                    .tone = [](const Scheme& s) { return s.variant == Variant::TonalSpot ? tMaxC(s.tertiary, 0, 90) : tMaxC(s.tertiary); },
	                    .isBackground = true,
	                    .background = B([] { return surfaceContainerHigh(); }),
	                    .contrastCurve = G(4.5),
	                    .toneDeltaPair = pair25(tertiaryDim, tertiary, 5, Polarity::Darker, Constraint::Farther)});
}

DC onTertiary() {
	auto c21 = fromPalette({.name = "onTertiary",
	                        .palette = P(&Scheme::tertiary),
	                        .tone = [](const Scheme& s) { return mono(s) ? (s.dark ? 10.0 : 90.0) : (s.dark ? 20.0 : 100.0); },
	                        .background = B([] { return tertiary(); }),
	                        .contrastCurve = C(4.5, 7, 11, 21)});
	auto c25 = fromPalette({.name = "onTertiary", .palette = P(&Scheme::tertiary), .background = B([] { return tertiary(); }), .contrastCurve = G(6)});
	return extend(c21, c25);
}

DC tertiaryContainer() {
	auto c21 = fromPalette({.name = "tertiaryContainer",
	                        .palette = P(&Scheme::tertiary),
	                        .tone = [](const Scheme& s) {
		                        if (mono(s)) return s.dark ? 60.0 : 49.0;
		                        if (fidelity(s)) return fixIfDisliked(s.tertiary->getHct(s.source.get_tone())).get_tone();
		                        return s.dark ? 30.0 : 90.0;
	                        },
	                        .isBackground = true,
	                        .background = highest(),
	                        .contrastCurve = C(1, 1, 3, 4.5),
	                        .toneDeltaPair = pair21(tertiaryContainer, tertiary, Polarity::Nearer, false)});
	auto c25 = fromPalette({.name = "tertiaryContainer",
	                        .palette = P(&Scheme::tertiary),
	                        .tone = [](const Scheme& s) -> double {
		                        switch (s.variant) {
		                        case Variant::Neutral: return s.dark ? tMaxC(s.tertiary, 0, 93) : tMaxC(s.tertiary, 0, 96);
		                        case Variant::TonalSpot: return s.dark ? tMaxC(s.tertiary, 0, 93) : tMaxC(s.tertiary, 0, 100);
		                        case Variant::Expressive:
			                        if (isCyan(s.tertiary->hue)) return tMaxC(s.tertiary, 75, 88);
			                        return s.dark ? tMaxC(s.tertiary, 75, 93) : tMaxC(s.tertiary, 75, 100);
		                        case Variant::Vibrant: return s.dark ? tMaxC(s.tertiary, 0, 93) : tMaxC(s.tertiary, 72, 100);
		                        default: return 0.0;
		                        }
	                        },
	                        .isBackground = true,
	                        .background = highest(),
	                        .contrastCurve = containerCurve2025(),
	                        .toneDeltaPair = [](const Scheme&) -> std::optional<Tdp> { return std::nullopt; }});
	return extend(c21, c25);
}

DC onTertiaryContainer() {
	auto c21 = fromPalette({.name = "onTertiaryContainer",
	                        .palette = P(&Scheme::tertiary),
	                        .tone = [](const Scheme& s) {
		                        if (mono(s)) return s.dark ? 0.0 : 100.0;
		                        if (fidelity(s)) return foregroundTone(tertiaryContainer()->tone(s), 4.5);
		                        return s.dark ? 90.0 : 30.0;
	                        },
	                        .background = B([] { return tertiaryContainer(); }),
	                        .contrastCurve = C(3, 4.5, 7, 11)});
	auto c25 = fromPalette({.name = "onTertiaryContainer",
	                        .palette = P(&Scheme::tertiary),
	                        .background = B([] { return tertiaryContainer(); }),
	                        .contrastCurve = G(6)});
	return extend(c21, c25);
}

DC error() {
	auto c21 = fromPalette({.name = "error",
	                        .palette = P(&Scheme::error),
	                        .tone = [](const Scheme& s) { return s.dark ? 80.0 : 40.0; },
	                        .isBackground = true,
	                        .background = highest(),
	                        .contrastCurve = C(3, 4.5, 7, 7),
	                        .toneDeltaPair = pair21(errorContainer, error, Polarity::Nearer, false)});
	auto c25 = fromPalette({.name = "error",
	                        .palette = P(&Scheme::error),
	                        .tone = [](const Scheme& s) { return s.dark ? tMinC(s.error, 0, 98) : tMaxC(s.error); },
	                        .isBackground = true,
	                        .background = highest(),
	                        .contrastCurve = G(4.5),
	                        .toneDeltaPair = pair25(errorContainer, error, 5, Polarity::RelativeLighter, Constraint::Farther)});
	return extend(c21, c25);
}

DC errorDim() {
	return fromPalette({.name = "errorDim",
	                    .palette = P(&Scheme::error),
	                    .tone = [](const Scheme& s) { return tMinC(s.error); },
	                    .isBackground = true,
	                    .background = B([] { return surfaceContainerHigh(); }),
	                    .contrastCurve = G(4.5),
	                    .toneDeltaPair = pair25(errorDim, error, 5, Polarity::Darker, Constraint::Farther)});
}

DC onError() {
	auto c21 = fromPalette({.name = "onError",
	                        .palette = P(&Scheme::error),
	                        .tone = [](const Scheme& s) { return s.dark ? 20.0 : 100.0; },
	                        .background = B([] { return error(); }),
	                        .contrastCurve = C(4.5, 7, 11, 21)});
	auto c25 = fromPalette({.name = "onError", .palette = P(&Scheme::error), .background = B([] { return error(); }), .contrastCurve = G(6)});
	return extend(c21, c25);
}

DC errorContainer() {
	auto c21 = fromPalette({.name = "errorContainer",
	                        .palette = P(&Scheme::error),
	                        .tone = [](const Scheme& s) { return s.dark ? 30.0 : 90.0; },
	                        .isBackground = true,
	                        .background = highest(),
	                        .contrastCurve = C(1, 1, 3, 4.5),
	                        .toneDeltaPair = pair21(errorContainer, error, Polarity::Nearer, false)});
	auto c25 = fromPalette({.name = "errorContainer",
	                        .palette = P(&Scheme::error),
	                        .tone = [](const Scheme& s) { return s.dark ? tMinC(s.error, 30, 93) : tMaxC(s.error, 0, 90); },
	                        .isBackground = true,
	                        .background = highest(),
	                        .contrastCurve = containerCurve2025(),
	                        .toneDeltaPair = [](const Scheme&) -> std::optional<Tdp> { return std::nullopt; }});
	return extend(c21, c25);
}

DC onErrorContainer() {
	auto c21 = fromPalette({.name = "onErrorContainer",
	                        .palette = P(&Scheme::error),
	                        .tone = [](const Scheme& s) { return mono(s) ? (s.dark ? 90.0 : 10.0) : (s.dark ? 90.0 : 30.0); },
	                        .background = B([] { return errorContainer(); }),
	                        .contrastCurve = C(3, 4.5, 7, 11)});
	auto c25 =
		fromPalette({.name = "onErrorContainer", .palette = P(&Scheme::error), .background = B([] { return errorContainer(); }), .contrastCurve = G(4.5)});
	return extend(c21, c25);
}

// Fixed colours -----------------------------------------------------------------------------------

struct FixedGroup {
	const char* fixed;
	const char* fixedDim;
	const char* onFixed;
	const char* onFixedVariant;
	Pal Scheme::*pal;
	DC (*fixedFn)();
	DC (*fixedDimFn)();
	DC (*containerFn)();
	double mono21[4]; // fixed, fixedDim, onFixed, onFixedVariant tones when monochrome
	double norm21[4];
};

DC fixedRole(const FixedGroup& g) {
	auto c21 = fromPalette({.name = g.fixed,
	                        .palette = P(g.pal),
	                        .tone = [g](const Scheme& s) { return mono(s) ? g.mono21[0] : g.norm21[0]; },
	                        .isBackground = true,
	                        .background = highest(),
	                        .contrastCurve = C(1, 1, 3, 4.5),
	                        .toneDeltaPair = pair21(g.fixedFn, g.fixedDimFn, Polarity::Lighter, true)});
	auto c25 = fromPalette({.name = g.fixed,
	                        .palette = P(g.pal),
	                        .tone = [g](const Scheme& s) { return getTone(g.containerFn(), lightCopy(s)); },
	                        .isBackground = true,
	                        .background = highest(),
	                        .contrastCurve = containerCurve2025()});
	return extend(c21, c25);
}

DC fixedDimRole(const FixedGroup& g) {
	auto c21 = fromPalette({.name = g.fixedDim,
	                        .palette = P(g.pal),
	                        .tone = [g](const Scheme& s) { return mono(s) ? g.mono21[1] : g.norm21[1]; },
	                        .isBackground = true,
	                        .background = highest(),
	                        .contrastCurve = C(1, 1, 3, 4.5),
	                        .toneDeltaPair = pair21(g.fixedFn, g.fixedDimFn, Polarity::Lighter, true)});
	auto c25 = fromPalette({.name = g.fixedDim,
	                        .palette = P(g.pal),
	                        .tone = [g](const Scheme& s) { return getTone(g.fixedFn(), s); },
	                        .isBackground = true,
	                        .toneDeltaPair = pair25(g.fixedDimFn, g.fixedFn, 5, Polarity::Darker, Constraint::Exact)});
	return extend(c21, c25);
}

DC onFixedRole(const FixedGroup& g, bool variant) {
	const char* name = variant ? g.onFixedVariant : g.onFixed;
	int i = variant ? 3 : 2;
	auto c21 = fromPalette({.name = name,
	                        .palette = P(g.pal),
	                        .tone = [g, i](const Scheme& s) { return mono(s) ? g.mono21[i] : g.norm21[i]; },
	                        .background = [g](const Scheme&) { return g.fixedDimFn(); },
	                        .secondBackground = [g](const Scheme&) { return g.fixedFn(); },
	                        .contrastCurve = variant ? C(3, 4.5, 7, 11) : C(4.5, 7, 11, 21)});
	auto c25 = fromPalette(
		{.name = name, .palette = P(g.pal), .background = [g](const Scheme&) { return g.fixedDimFn(); }, .contrastCurve = G(variant ? 4.5 : 7)});
	return extend(c21, c25);
}

const FixedGroup& primaryGroup() {
	static const FixedGroup g {"primaryFixed", "primaryFixedDim", "onPrimaryFixed", "onPrimaryFixedVariant", &Scheme::primary,
	                           primaryFixed, primaryFixedDim, primaryContainer, {40, 30, 100, 90}, {90, 80, 10, 30}};
	return g;
}
const FixedGroup& secondaryGroup() {
	static const FixedGroup g {"secondaryFixed", "secondaryFixedDim", "onSecondaryFixed", "onSecondaryFixedVariant", &Scheme::secondary,
	                           secondaryFixed, secondaryFixedDim, secondaryContainer, {80, 70, 10, 25}, {90, 80, 10, 30}};
	return g;
}
const FixedGroup& tertiaryGroup() {
	static const FixedGroup g {"tertiaryFixed", "tertiaryFixedDim", "onTertiaryFixed", "onTertiaryFixedVariant", &Scheme::tertiary,
	                           tertiaryFixed, tertiaryFixedDim, tertiaryContainer, {40, 30, 100, 90}, {90, 80, 10, 30}};
	return g;
}

DC primaryFixed() { return fixedRole(primaryGroup()); }
DC primaryFixedDim() { return fixedDimRole(primaryGroup()); }
DC onPrimaryFixed() { return onFixedRole(primaryGroup(), false); }
DC onPrimaryFixedVariant() { return onFixedRole(primaryGroup(), true); }
DC secondaryFixed() { return fixedRole(secondaryGroup()); }
DC secondaryFixedDim() { return fixedDimRole(secondaryGroup()); }
DC onSecondaryFixed() { return onFixedRole(secondaryGroup(), false); }
DC onSecondaryFixedVariant() { return onFixedRole(secondaryGroup(), true); }
DC tertiaryFixed() { return fixedRole(tertiaryGroup()); }
DC tertiaryFixedDim() { return fixedDimRole(tertiaryGroup()); }
DC onTertiaryFixed() { return onFixedRole(tertiaryGroup(), false); }
DC onTertiaryFixedVariant() { return onFixedRole(tertiaryGroup(), true); }

using RoleFn = DC (*)();
const std::vector<RoleFn>& colorNames() {
	static const std::vector<RoleFn> list {
		background, onBackground, surface, surfaceDim, surfaceBright,
		surfaceContainerLowest, surfaceContainerLow, surfaceContainer, surfaceContainerHigh, surfaceContainerHighest,
		onSurface, surfaceVariant, onSurfaceVariant,
		outline, outlineVariant, inverseSurface, inverseOnSurface, shadow, scrim, surfaceTint,
		primary, primaryDim, onPrimary, primaryContainer, onPrimaryContainer, inversePrimary,
		primaryFixed, primaryFixedDim, onPrimaryFixed, onPrimaryFixedVariant,
		secondary, secondaryDim, onSecondary, secondaryContainer, onSecondaryContainer,
		secondaryFixed, secondaryFixedDim, onSecondaryFixed, onSecondaryFixedVariant,
		tertiary, tertiaryDim, onTertiary, tertiaryContainer, onTertiaryContainer,
		tertiaryFixed, tertiaryFixedDim, onTertiaryFixed, onTertiaryFixedVariant,
		error, errorDim, onError, errorContainer, onErrorContainer,
		primaryPaletteKeyColor, secondaryPaletteKeyColor, tertiaryPaletteKeyColor,
		neutralPaletteKeyColor, neutralVariantPaletteKeyColor, errorPaletteKeyColor,
	};
	return list;
}

} // namespace

std::vector<std::pair<std::string, Hct>> allColors(const Hct& source, Variant variant, bool isDark, double contrastLevel) {
	auto scheme = makeScheme(source, variant, contrastLevel, isDark, 2025);
	std::vector<std::pair<std::string, Hct>> out;
	for (auto fn: colorNames()) {
		auto c = fn();
		out.emplace_back(c->name, getHct(c, scheme));
	}
	return out;
}

} // namespace qmlhost::material::spec
