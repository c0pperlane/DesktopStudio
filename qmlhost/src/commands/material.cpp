// caelestia CLI dynamic colour: utils/material/generator.py (gen_scheme), utils/material/score.py,
// utils/colourfulness.py and get_thumb/get_smart_opts from utils/wallpaper.py
// (caelestia-dots/cli @ ea4cc5e, GPL-3), on top of material-color-utilities + material_spec.cpp.
#include "material.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include <qbuffer.h>
#include <qjsondocument.h>

#include "cpp/cam/hct.h"
#include "cpp/quantize/wsmeans.h"
#include "cpp/quantize/wu.h"
#include "cpp/utils/utils.h"
#include "material_spec.hpp"

namespace qmlhost::material {

namespace mcu = material_color_utilities;
using mcu::Hct;
using Argb = uint32_t;

namespace {

double pyRound(double v) { return std::nearbyint(v); }

int sanitizeInt(int d) {
	d %= 360;
	if (d < 0) d += 360;
	return d;
}

double sanitizeDeg(double d) {
	d = std::fmod(d, 360.0);
	if (d < 0) d += 360.0;
	return d;
}

Hct fixIfDisliked(const Hct& hct) {
	auto h = pyRound(hct.get_hue());
	bool disliked = h >= 90.0 && h <= 111.0 && pyRound(hct.get_chroma()) > 16.0 && pyRound(hct.get_tone()) < 65.0;
	return disliked ? Hct(hct.get_hue(), hct.get_chroma(), 70.0) : hct;
}

// ---- score.py --------------------------------------------------------------------------------

Hct cliScore(const std::map<Argb, uint32_t>& pops, bool filter) {
	constexpr double kTargetChroma = 48.0;
	constexpr double kWeightProportion = 0.7;
	constexpr double kWeightChromaAbove = 0.3;
	constexpr double kWeightChromaBelow = 0.1;
	constexpr double kCutoffChroma = 5.0;
	constexpr double kCutoffExcitedProportion = 0.01;

	std::vector<Hct> hcts;
	std::vector<double> huePopulation(360, 0.0);
	double populationSum = 0;
	for (const auto& [rgb, population]: pops) {
		Hct hct(rgb | 0xff000000u);
		hcts.push_back(hct);
		int hue = static_cast<int>(hct.get_hue()); // int() truncation
		huePopulation[hue] += population;
		populationSum += population;
	}

	std::vector<double> excited(360, 0.0);
	for (int hue = 0; hue < 360; hue++) {
		double proportion = huePopulation[hue] / populationSum;
		for (int i = hue - 14; i < hue + 16; i++) excited[sanitizeInt(i)] += proportion;
	}

	struct Scored {
		Hct hct;
		double score;
	};
	std::vector<Scored> scored;
	for (const auto& hct: hcts) {
		int hue = sanitizeInt(static_cast<int>(pyRound(hct.get_hue())));
		double proportion = excited[hue];
		if (filter && (hct.get_chroma() < kCutoffChroma || proportion <= kCutoffExcitedProportion)) continue;
		double proportionScore = proportion * 100.0 * kWeightProportion;
		double chromaWeight = hct.get_chroma() < kTargetChroma ? kWeightChromaBelow : kWeightChromaAbove;
		double chromaScore = (hct.get_chroma() - kTargetChroma) * chromaWeight;
		scored.push_back({hct, proportionScore + chromaScore});
	}
	std::stable_sort(scored.begin(), scored.end(), [](const Scored& a, const Scored& b) { return a.score > b.score; });

	for (int cutoff = 20; cutoff >= 0; cutoff--)
		for (const auto& item: scored)
			if (item.hct.get_chroma() > cutoff && item.hct.get_tone() > cutoff * 3) return fixIfDisliked(item.hct);

	if (filter) return cliScore(pops, false);
	if (!scored.empty()) return fixIfDisliked(scored.front().hct);
	throw std::runtime_error("No colors available for scoring");
}

// ---- generator.py ------------------------------------------------------------------------------

Hct fromHex(Argb rgb) { return Hct(0xff000000u | rgb); }

const std::vector<Argb> kLightGruvbox {0xFDF9F3, 0xFF6188, 0xA9DC76, 0xFC9867, 0xFFD866, 0xF47FD4, 0x78DCE8, 0x333034,
                                       0x121212, 0xFF6188, 0xA9DC76, 0xFC9867, 0xFFD866, 0xF47FD4, 0x78DCE8, 0x333034};
const std::vector<Argb> kDarkGruvbox {0x282828, 0xCC241D, 0x98971A, 0xD79921, 0x458588, 0xB16286, 0x689D6A, 0xA89984,
                                      0x928374, 0xFB4934, 0xB8BB26, 0xFABD2F, 0x83A598, 0xD3869B, 0x8EC07C, 0xEBDBB2};
const std::vector<Argb> kLightCatppuccin {0xdc8a78, 0xdd7878, 0xea76cb, 0x8839ef, 0xd20f39, 0xe64553, 0xfe640b,
                                          0xdf8e1d, 0x40a02b, 0x179299, 0x04a5e5, 0x209fb5, 0x1e66f5, 0x7287fd};
const std::vector<Argb> kDarkCatppuccin {0xf5e0dc, 0xf2cdcd, 0xf5c2e7, 0xcba6f7, 0xf38ba8, 0xeba0ac, 0xfab387,
                                         0xf9e2af, 0xa6e3a1, 0x94e2d5, 0x89dceb, 0x74c7ec, 0x89b4fa, 0xb4befe};
const std::vector<std::pair<const char*, Argb>> kKColours {
	{"klink", 0x2980b9}, {"kvisited", 0x9b59b6}, {"knegative", 0xda4453}, {"kneutral", 0xf67400}, {"kpositive", 0x27ae60}};
const std::vector<const char*> kColourNames {"rosewater", "flamingo", "pink", "mauve", "red", "maroon", "peach",
                                             "yellow", "green", "teal", "sky", "sapphire", "blue", "lavender"};

Hct lighten(const Hct& c, double amount) {
	double diff = (100 - c.get_tone()) * amount;
	return Hct(c.get_hue(), c.get_chroma() + diff / 5, c.get_tone() + diff);
}

Hct darken(const Hct& c, double amount) {
	double diff = c.get_tone() * amount;
	return Hct(c.get_hue(), c.get_chroma() - diff / 5, c.get_tone() - diff);
}

Hct grayscale(const Hct& colour, bool light) {
	Hct c = light ? darken(colour, 0.35) : lighten(colour, 0.65);
	c.set_chroma(0);
	return c;
}

// Blend.cam16_ucs exactly as materialyoucolor computes it: its CAM16 default viewing conditions are
// computed at full precision, while MCU C++'s kDefaultViewingConditions are rounded to 9 digits,
// which moves a few mixed colours by one RGB step.
namespace pycam {
struct Vc {
	double n, aw, nbb, ncb, c, nc, rgbD[3], fl, flRoot, z;
};

double labInvf(double ft) {
	const double e = 216.0 / 24389.0;
	const double kappa = 24389.0 / 27.0;
	double ft3 = ft * ft * ft;
	return ft3 > e ? ft3 : (116 * ft - 16) / kappa;
}
double yFromLstar(double l) { return 100.0 * labInvf((l + 16.0) / 116.0); }
double lerp(double a, double b, double t) { return (1.0 - t) * a + t * b; }
double signum(double v) { return v < 0 ? -1 : (v == 0 ? 0 : 1); }

const Vc& vc() {
	static const Vc v = [] {
		const double wp[3] {95.047, 100.0, 108.883};
		const double kPi = 3.14159265358979323846;
		double adapting = (200.0 / kPi) * yFromLstar(50.0) / 100.0;
		double surround = 2.0;
		double rW = wp[0] * 0.401288 + wp[1] * 0.650173 + wp[2] * -0.051461;
		double gW = wp[0] * -0.250268 + wp[1] * 1.204414 + wp[2] * 0.045854;
		double bW = wp[0] * -0.002079 + wp[1] * 0.048952 + wp[2] * 0.953127;
		double f = 0.8 + surround / 10.0;
		double c = f >= 0.9 ? lerp(0.59, 0.69, (f - 0.9) * 10.0) : lerp(0.525, 0.59, (f - 0.8) * 10.0);
		double d = f * (1.0 - (1.0 / 3.6) * std::exp((-adapting - 42.0) / 92.0));
		d = d > 1.0 ? 1.0 : (d < 0.0 ? 0.0 : d);
		Vc out {};
		out.nc = f;
		out.c = c;
		out.rgbD[0] = d * (100.0 / rW) + 1.0 - d;
		out.rgbD[1] = d * (100.0 / gW) + 1.0 - d;
		out.rgbD[2] = d * (100.0 / bW) + 1.0 - d;
		double k = 1.0 / (5.0 * adapting + 1.0);
		double k4 = k * k * k * k;
		double k4F = 1.0 - k4;
		out.fl = k4 * adapting + 0.1 * k4F * k4F * std::pow(5.0 * adapting, 1.0 / 3.0);
		out.n = yFromLstar(50.0) / wp[1];
		out.z = 1.48 + std::sqrt(out.n);
		out.nbb = 0.725 / std::pow(out.n, 0.2);
		out.ncb = out.nbb;
		double fa[3] {std::pow((out.fl * out.rgbD[0] * rW) / 100.0, 0.42), std::pow((out.fl * out.rgbD[1] * gW) / 100.0, 0.42),
		              std::pow((out.fl * out.rgbD[2] * bW) / 100.0, 0.42)};
		double ra[3];
		for (int i = 0; i < 3; i++) ra[i] = (400.0 * fa[i]) / (fa[i] + 27.13);
		out.aw = (2.0 * ra[0] + ra[1] + 0.05 * ra[2]) * out.nbb;
		out.flRoot = std::pow(out.fl, 0.25);
		return out;
	}();
	return v;
}

struct Cam {
	double hue, chroma, j, jstar, astar, bstar;
};

double linearized(int c) {
	double n = c / 255.0;
	return n <= 0.040449936 ? n / 12.92 * 100.0 : std::pow((n + 0.055) / 1.055, 2.4) * 100.0;
}

int delinearized(double c) {
	double n = c / 100.0;
	double d = n <= 0.0031308 ? n * 12.92 : 1.055 * std::pow(n, 1.0 / 2.4) - 0.055;
	return std::clamp(static_cast<int>(pyRound(d * 255.0)), 0, 255);
}

Cam fromInt(Argb argb) {
	const auto& v = vc();
	const double kPi = 3.14159265358979323846;
	double rl = linearized((argb >> 16) & 0xff), gl = linearized((argb >> 8) & 0xff), bl = linearized(argb & 0xff);
	double x = 0.41233895 * rl + 0.35762064 * gl + 0.18051042 * bl;
	double y = 0.2126 * rl + 0.7152 * gl + 0.0722 * bl;
	double z = 0.01932141 * rl + 0.11916382 * gl + 0.95034478 * bl;
	double rC = 0.401288 * x + 0.650173 * y - 0.051461 * z;
	double gC = -0.250268 * x + 1.204414 * y + 0.045854 * z;
	double bC = -0.002079 * x + 0.048952 * y + 0.953127 * z;
	double rD = v.rgbD[0] * rC, gD = v.rgbD[1] * gC, bD = v.rgbD[2] * bC;
	double rAf = std::pow((v.fl * std::abs(rD)) / 100.0, 0.42);
	double gAf = std::pow((v.fl * std::abs(gD)) / 100.0, 0.42);
	double bAf = std::pow((v.fl * std::abs(bD)) / 100.0, 0.42);
	double rA = (signum(rD) * 400.0 * rAf) / (rAf + 27.13);
	double gA = (signum(gD) * 400.0 * gAf) / (gAf + 27.13);
	double bA = (signum(bD) * 400.0 * bAf) / (bAf + 27.13);
	double a = (11.0 * rA + -12.0 * gA + bA) / 11.0;
	double b = (rA + gA - 2.0 * bA) / 9.0;
	double u = (20.0 * rA + 20.0 * gA + 21.0 * bA) / 20.0;
	double p2 = (40.0 * rA + 20.0 * gA + bA) / 20.0;
	double hue = sanitizeDeg((std::atan2(b, a) * 180.0) / kPi);
	double hueRad = (hue * kPi) / 180.0;
	double ac = p2 * v.nbb;
	double j = 100.0 * std::pow(ac / v.aw, v.c * v.z);
	double huePrime = hue < 20.14 ? hue + 360 : hue;
	double eHue = 0.25 * (std::cos((huePrime * kPi) / 180.0 + 2.0) + 3.8);
	double p1 = (50000.0 / 13.0) * eHue * v.nc * v.ncb;
	double t = (p1 * std::sqrt(a * a + b * b)) / (u + 0.305);
	double alpha = std::pow(t, 0.9) * std::pow(1.64 - std::pow(0.29, v.n), 0.73);
	double c = alpha * std::sqrt(j / 100.0);
	double m = c * v.flRoot;
	double jstar = ((1.0 + 100.0 * 0.007) * j) / (1.0 + 0.007 * j);
	double mstar = (1.0 / 0.0228) * std::log(1.0 + 0.0228 * m);
	return {hue, c, j, jstar, mstar * std::cos(hueRad), mstar * std::sin(hueRad)};
}

Argb fromUcsToInt(double jstar, double astar, double bstar) {
	const auto& v = vc();
	const double kPi = 3.14159265358979323846;
	double m = std::sqrt(astar * astar + bstar * bstar);
	double mm = (std::exp(m * 0.0228) - 1.0) / 0.0228;
	double chroma = mm / v.flRoot;
	double h = std::atan2(bstar, astar) * (180.0 / kPi);
	if (h < 0.0) h += 360.0;
	double j = jstar / (1 - (jstar - 100) * 0.007);
	// Cam16.viewed(DEFAULT)
	double alpha = chroma == 0.0 || j == 0.0 ? 0.0 : chroma / std::sqrt(j / 100.0);
	double t = std::pow(alpha / std::pow(1.64 - std::pow(0.29, v.n), 0.73), 1.0 / 0.9);
	double hRad = h * kPi / 180.0;
	double eHue = 0.25 * (std::cos(hRad + 2.0) + 3.8);
	double ac = v.aw * std::pow(j / 100.0, 1.0 / v.c / v.z);
	double p1 = eHue * (50000.0 / 13.0) * v.nc * v.ncb;
	double p2 = ac / v.nbb;
	double hSin = std::sin(hRad), hCos = std::cos(hRad);
	double gamma = 23.0 * (p2 + 0.305) * t / (23.0 * p1 + 11 * t * hCos + 108.0 * t * hSin);
	double a = gamma * hCos, b = gamma * hSin;
	double rA = (460.0 * p2 + 451.0 * a + 288.0 * b) / 1403.0;
	double gA = (460.0 * p2 - 891.0 * a - 261.0 * b) / 1403.0;
	double bA = (460.0 * p2 - 220.0 * a - 6300.0 * b) / 1403.0;
	auto cone = [&](double x) {
		double base = std::max(0.0, (27.13 * std::abs(x)) / (400.0 - std::abs(x)));
		return signum(x) * (100.0 / v.fl) * std::pow(base, 1.0 / 0.42);
	};
	double rF = cone(rA) / v.rgbD[0], gF = cone(gA) / v.rgbD[1], bF = cone(bA) / v.rgbD[2];
	double x = 1.86206786 * rF - 1.01125463 * gF + 0.14918677 * bF;
	double y = 0.38752654 * rF + 0.62144744 * gF - 0.00897398 * bF;
	double z = -0.01584150 * rF - 0.03412294 * gF + 1.04996444 * bF;
	double lr = 3.2413774792388685 * x + -1.5376652402851851 * y + -0.49885366846268053 * z;
	double lg = -0.9691452513005321 * x + 1.8758853451067872 * y + 0.04156585616912061 * z;
	double lb = 0.05562093689691305 * x + -0.20395524564742123 * y + 1.0571799111220335 * z;
	return 0xff000000u | (static_cast<Argb>(delinearized(lr)) << 16) | (static_cast<Argb>(delinearized(lg)) << 8) |
	       static_cast<Argb>(delinearized(lb));
}
} // namespace pycam

Hct mix(const Hct& a, const Hct& b, double w) {
	auto from = pycam::fromInt(a.ToInt());
	auto to = pycam::fromInt(b.ToInt());
	return Hct(pycam::fromUcsToInt(from.jstar + (to.jstar - from.jstar) * w, from.astar + (to.astar - from.astar) * w,
	                               from.bstar + (to.bstar - from.bstar) * w));
}

Hct harmonize(const Hct& from, const Hct& to, double toneBoost) {
	double diff = 180.0 - std::abs(std::abs(from.get_hue() - to.get_hue()) - 180.0);
	double rotation = std::min(diff * 0.8, 100.0);
	double inc = sanitizeDeg(to.get_hue() - from.get_hue());
	double dir = inc <= 180.0 ? 1.0 : -1.0;
	double hue = sanitizeDeg(from.get_hue() + rotation * dir);
	return Hct(hue, from.get_chroma(), from.get_tone() * (1 + toneBoost));
}

// Python dict of (possibly shared) Hct objects, in insertion order.
class Colours {
public:
	using Ptr = std::shared_ptr<Hct>;
	void set(const std::string& k, Ptr v) {
		auto it = index.find(k);
		if (it != index.end()) items[it->second].second = std::move(v);
		else {
			index[k] = items.size();
			items.emplace_back(k, std::move(v));
		}
	}
	void set(const std::string& k, const Hct& v) { set(k, std::make_shared<Hct>(v)); }
	[[nodiscard]] Ptr ptr(const std::string& k) const { return items[index.at(k)].second; }
	[[nodiscard]] const Hct& operator[](const std::string& k) const { return *ptr(k); }
	std::vector<std::pair<std::string, Ptr>> items;

private:
	std::map<std::string, size_t> index;
};

spec::Variant variantEnum(const QString& v) {
	if (v == "content") return spec::Variant::Content;
	if (v == "expressive") return spec::Variant::Expressive;
	if (v == "fidelity") return spec::Variant::Fidelity;
	if (v == "fruitsalad") return spec::Variant::FruitSalad;
	if (v == "monochrome") return spec::Variant::Monochrome;
	if (v == "neutral") return spec::Variant::Neutral;
	if (v == "rainbow") return spec::Variant::Rainbow;
	if (v == "tonalspot") return spec::Variant::TonalSpot;
	return spec::Variant::Vibrant;
}

QString hex6(Argb argb) { return QString::number(argb & 0xffffffu, 16).rightJustified(6, '0'); }

} // namespace

QStringList variants() {
	return {"tonalspot", "vibrant", "expressive", "fidelity", "fruitsalad", "monochrome", "neutral", "rainbow", "content"};
}

QJsonObject generate(uint32_t primaryArgb, const QString& variant, const QString& mode, const QString& flavour) {
	bool isLight = mode == "light";
	bool monochrome = variant == "monochrome";
	bool hard = flavour == "hard";
	Hct primary(primaryArgb | 0xff000000u);
	Colours colours;

	// Material colours.
	for (auto& [name, hct]: spec::allColors(primary, variantEnum(variant), !isLight, 0.0)) colours.set(name, hct);

	// Backwards compatibility with old colour names (the same objects, as in Python).
	for (const char* c: {"primary", "secondary", "tertiary", "neutral"})
		colours.set(std::string(c) + "_paletteKeyColor", colours.ptr(std::string(c) + "PaletteKeyColor"));
	colours.set("neutral_variant_paletteKeyColor", colours.ptr("neutralVariantPaletteKeyColor"));

	// Harmonized terminal colours.
	const auto& term = isLight ? kLightGruvbox : kDarkGruvbox;
	for (size_t i = 0; i < term.size(); i++) {
		auto hct = fromHex(term[i]);
		auto key = "term" + std::to_string(i);
		if (monochrome) colours.set(key, grayscale(hct, isLight));
		else colours.set(key, harmonize(hct, colours["primary_paletteKeyColor"], (i < 8 ? 0.35 : 0.2) * (isLight ? -1 : 1)));
	}

	// Harmonized named colours.
	const auto& named = isLight ? kLightCatppuccin : kDarkCatppuccin;
	for (size_t i = 0; i < named.size(); i++) {
		auto hct = fromHex(named[i]);
		if (monochrome) colours.set(kColourNames[i], grayscale(hct, isLight));
		else colours.set(kColourNames[i], harmonize(hct, colours["primary_paletteKeyColor"], isLight ? -0.2 : 0.05));
	}

	// KColours.
	for (const auto& [name, rgb]: kKColours) {
		auto hct = fromHex(rgb);
		std::string sel = std::string(name) + "Selection";
		colours.set(name, harmonize(hct, colours["primary"], 0.1));
		colours.set(sel, harmonize(hct, colours["onPrimaryFixedVariant"], 0.1));
		if (monochrome) {
			colours.set(name, grayscale(colours[name], isLight));
			colours.set(sel, grayscale(colours[sel], isLight));
		}
	}

	// neutral: `colours[name].chroma -= 15` per key; the aliased key colours get it twice.
	if (variant == "neutral")
		for (auto& [name, p]: colours.items) p->set_chroma(p->get_chroma() - 15);

	// Darken surfaces for the hard flavour.
	if (hard) {
		std::vector<std::string> keys {"background"};
		for (auto& [k, p]: colours.items)
			if (k.rfind("surface", 0) == 0) keys.push_back(k);
		for (const auto& k: keys) colours.set(k, isLight ? lighten(colours[k], 0.4) : darken(colours[k], 0.8));
		colours.set("term0", isLight ? lighten(colours["term0"], 0.4) : darken(colours["term0"], 0.9));
	}

	// Deprecated names.
	colours.set("text", colours.ptr("onBackground"));
	colours.set("subtext1", colours.ptr("onSurfaceVariant"));
	colours.set("subtext0", colours.ptr("outline"));
	colours.set("overlay2", mix(colours["surface"], colours["outline"], 0.86));
	colours.set("overlay1", mix(colours["surface"], colours["outline"], 0.71));
	colours.set("overlay0", mix(colours["surface"], colours["outline"], 0.57));
	colours.set("surface2", mix(colours["surface"], colours["outline"], 0.43));
	colours.set("surface1", mix(colours["surface"], colours["outline"], 0.29));
	colours.set("surface0", mix(colours["surface"], colours["outline"], 0.14));
	colours.set("base", colours.ptr("surface"));
	colours.set("mantle", darken(colours["surface"], 0.03));
	colours.set("crust", darken(colours["surface"], 0.05));

	if (hard) {
		for (const char* k: {"base", "mantle", "crust"}) colours.set(k, isLight ? lighten(colours[k], 0.4) : darken(colours[k], 0.9));
		for (int i = 0; i < 3; i++) {
			auto o = "overlay" + std::to_string(i);
			auto s = "surface" + std::to_string(i);
			colours.set(o, isLight ? lighten(colours[o], 0.4) : darken(colours[o], 0.8));
			colours.set(s, isLight ? lighten(colours[s], 0.4) : darken(colours[s], 0.8));
		}
	}

	QJsonObject out;
	for (const auto& [k, p]: colours.items) out[QString::fromStdString(k)] = hex6(p->ToInt());

	// Extended material.
	if (isLight) {
		out["success"] = "4F6354";
		out["onSuccess"] = "FFFFFF";
		out["successContainer"] = "D1E8D5";
		out["onSuccessContainer"] = "0C1F13";
	} else {
		out["success"] = "B5CCBA";
		out["onSuccess"] = "213528";
		out["successContainer"] = "374B3E";
		out["onSuccessContainer"] = "D1E9D6";
	}
	return out;
}

// ---- images -----------------------------------------------------------------------------------

QImage thumbnail(const QImage& img, QByteArray* jpegOut) {
	if (img.isNull()) return {};
	QImage rgb = img.convertToFormat(QImage::Format_RGB32);
	int w = rgb.width();
	int h = rgb.height();
	// PIL Image.thumbnail((128, 128)) size, keeping the aspect ratio.
	int x = 128;
	int y = 128;
	double aspect = static_cast<double>(w) / h;
	auto roundAspect = [](double number, auto key) {
		double lo = std::floor(number);
		double hi = std::ceil(number);
		double best = key(lo) <= key(hi) ? lo : hi; // min() keeps the first on ties
		return std::max(static_cast<int>(best), 1);
	};
	if (static_cast<double>(x) / y >= aspect) x = roundAspect(y * aspect, [&](double n) { return std::abs(aspect - n / y); });
	else y = roundAspect(x / aspect, [&](double n) { return n == 0 ? 0.0 : std::abs(aspect - x / n); });
	QImage small = rgb;
	if (!(x >= w && y >= h)) {
		// NEAREST resampling as PIL does it: source = floor((dst + 0.5) * scale).
		small = QImage(x, y, QImage::Format_RGB32);
		double sx = static_cast<double>(w) / x;
		double sy = static_cast<double>(h) / y;
		for (int j = 0; j < y; j++) {
			int srcY = std::min(h - 1, static_cast<int>(std::floor((j + 0.5) * sy)));
			const auto* src = reinterpret_cast<const QRgb*>(rgb.constScanLine(srcY));
			auto* dst = reinterpret_cast<QRgb*>(small.scanLine(j));
			for (int i = 0; i < x; i++) dst[i] = src[std::min(w - 1, static_cast<int>(std::floor((i + 0.5) * sx)))];
		}
	}
	// The CLI saves thumbnail.jpg (PIL quality 75) and works from that file.
	QByteArray jpeg;
	QBuffer buf(&jpeg);
	buf.open(QIODevice::WriteOnly);
	if (small.save(&buf, "JPG", 75)) {
		QImage back;
		if (back.loadFromData(jpeg, "JPG")) {
			if (jpegOut) *jpegOut = jpeg;
			return back.convertToFormat(QImage::Format_RGB32);
		}
	}
	return small;
}

uint32_t scoreThumbnail(const QImage& thumb) {
	QImage img = thumb.convertToFormat(QImage::Format_RGB32);
	std::vector<Argb> pixels;
	pixels.reserve(static_cast<size_t>(img.width()) * img.height());
	for (int y = 0; y < img.height(); y++) {
		const auto* line = reinterpret_cast<const QRgb*>(img.constScanLine(y));
		for (int x = 0; x < img.width(); x++) pixels.push_back(0xff000000u | (line[x] & 0xffffffu));
	}
	if (pixels.empty()) return 0xff4285f4u;
	auto wu = mcu::QuantizeWu(pixels, 128);
	auto result = mcu::QuantizeWsmeans(pixels, wu, 128);
	try {
		return cliScore(result.color_to_count, false).ToInt();
	} catch (const std::exception&) {
		return 0xff4285f4u;
	}
}

QString smartVariant(const QImage& thumb) {
	QImage img = thumb.convertToFormat(QImage::Format_RGB32);
	std::vector<double> rg;
	std::vector<double> yb;
	for (int y = 0; y < img.height(); y++) {
		const auto* line = reinterpret_cast<const QRgb*>(img.constScanLine(y));
		for (int x = 0; x < img.width(); x++) {
			double r = qRed(line[x]), g = qGreen(line[x]), b = qBlue(line[x]);
			rg.push_back(std::abs(r - g));
			yb.push_back(std::abs(0.5 * (r + g) - b));
		}
	}
	auto mean = [](const std::vector<double>& v) {
		double s = 0;
		for (double x: v) s += x;
		return v.empty() ? 0.0 : s / v.size();
	};
	auto stddev = [](const std::vector<double>& v, double m) {
		double s = 0;
		for (double x: v) s += (x - m) * (x - m);
		return v.empty() ? 0.0 : std::sqrt(s / v.size());
	};
	double mrg = mean(rg), myb = mean(yb);
	double colourfulness = std::sqrt(std::pow(stddev(rg, mrg), 2) + std::pow(stddev(yb, myb), 2)) + 0.3 * std::sqrt(mrg * mrg + myb * myb);
	if (colourfulness < 10) return "neutral";
	if (colourfulness < 20) return "content";
	return "tonalspot";
}

QString smartMode(const QImage& thumb) {
	QImage img = thumb.convertToFormat(QImage::Format_RGB32);
	double r = 0, g = 0, b = 0;
	qint64 n = 0;
	for (int y = 0; y < img.height(); y++) {
		const auto* line = reinterpret_cast<const QRgb*>(img.constScanLine(y));
		for (int x = 0; x < img.width(); x++, n++) {
			r += qRed(line[x]);
			g += qGreen(line[x]);
			b += qBlue(line[x]);
		}
	}
	if (n == 0) return "dark";
	auto c = [n](double v) { return std::clamp(static_cast<int>(std::lround(v / n)), 0, 255); };
	Hct hct(mcu::ArgbFromRgb(c(r), c(g), c(b)));
	return hct.get_tone() > 60 ? "light" : "dark";
}

// ---- self-test ----------------------------------------------------------------------------------
// Golden values: materialyoucolor v3.0.4 (pure Python, spec 2025) + the CLI's generator.py/score.py,
// computed offline by scratchpad golden/driver.py.

bool selfTest(const std::function<void(const QString&, bool, const QString&)>& check) {
	bool ok = true;
	auto expect = [&](const QString& name, bool pass, const QString& detail) {
		ok = ok && pass;
		check(name, pass, detail);
	};

	// Key set (120 keys, the CLI's scheme.json "colours").
	auto keys = generate(0xff4285f4, "tonalspot", "dark", "default").keys();
	static const char* kRequired[] {"primary", "onPrimary", "primaryDim", "surfaceContainerHighest", "errorPaletteKeyColor",
	                                "primary_paletteKeyColor", "neutral_variant_paletteKeyColor", "term0", "term15", "rosewater",
	                                "lavender", "klinkSelection", "kpositive", "text", "subtext0", "overlay2", "surface0", "base",
	                                "mantle", "crust", "success", "onSuccessContainer"};
	QStringList missing;
	for (const char* k: kRequired)
		if (!keys.contains(k)) missing << k;
	expect("material: scheme.json key set (120 keys)", keys.size() == 120 && missing.isEmpty(),
	       QString("%1 keys, missing %2").arg(keys.size()).arg(missing.join(',')));

	struct Golden {
		uint32_t src;
		const char* variant;
		const char* mode;
		const char* flavour;
		std::vector<std::pair<const char*, const char*>> values;
	};
	// GOLDEN-BEGIN (generated from golden.json: materialyoucolor v3.0.4 + CLI generator.py)
	static const std::vector<Golden> kGolden {
		{0xff4285f4u, "tonalspot", "dark", "default", {{"primary", "b6c6ee"}, {"onPrimaryContainer", "d9e3ff"}, {"surfaceContainer", "171a1f"}, {"tertiary", "efdfff"}, {"outline", "73757e"}, {"term4", "8dadd4"}, {"mauve", "adbdff"}, {"kneutral", "c794ff"}, {"overlay1", "55575e"}, {"crust", "0c0d11"}}},
		{0xff4285f4u, "tonalspot", "light", "default", {{"primary", "495f8b"}, {"onPrimaryContainer", "2b416c"}, {"surfaceContainer", "ededf6"}, {"tertiary", "695781"}, {"outline", "787a84"}, {"term4", "009993"}, {"mauve", "0047cc"}, {"kneutral", "c794ff"}, {"overlay1", "999ba3"}, {"crust", "ecebef"}}},
		{0xff4285f4u, "vibrant", "dark", "default", {{"primary", "85adff"}, {"onPrimaryContainer", "00214f"}, {"surfaceContainer", "091542"}, {"tertiary", "fbb4ff"}, {"outline", "6b739d"}, {"term4", "8dadd4"}, {"mauve", "adbdff"}, {"kneutral", "c794ff"}, {"overlay1", "4d557d"}, {"crust", "02092e"}}},
		{0xff4285f4u, "vibrant", "light", "default", {{"primary", "0058bc"}, {"onPrimaryContainer", "00214f"}, {"surfaceContainer", "e4e7ff"}, {"tertiary", "883c93"}, {"outline", "6c759e"}, {"term4", "009993"}, {"mauve", "0047cd"}, {"kneutral", "c794ff"}, {"overlay1", "9196b5"}, {"crust", "e9e7f0"}}},
		{0xff4285f4u, "expressive", "dark", "default", {{"primary", "b6ccff"}, {"onPrimaryContainer", "1d3a6b"}, {"surfaceContainer", "10192c"}, {"tertiary", "beffdc"}, {"outline", "697593"}, {"term4", "8dadd4"}, {"mauve", "adbdff"}, {"kneutral", "c794ff"}, {"overlay1", "4d576f"}, {"crust", "080d1a"}}},
		{0xff4285f4u, "expressive", "light", "default", {{"primary", "325da9"}, {"onPrimaryContainer", "003a80"}, {"surfaceContainer", "e9edff"}, {"tertiary", "006d4a"}, {"outline", "687ba3"}, {"term4", "009993"}, {"mauve", "0047ce"}, {"kneutral", "c794ff"}, {"overlay1", "8f9cb8"}, {"crust", "ecebef"}}},
		{0xff4285f4u, "fidelity", "dark", "default", {{"primary", "adc6ff"}, {"onPrimaryContainer", "001f4b"}, {"surfaceContainer", "1d2026"}, {"tertiary", "ffb780"}, {"outline", "8c909f"}, {"term4", "8dadd4"}, {"mauve", "adbdff"}, {"kneutral", "c794ff"}, {"overlay1", "676a77"}, {"crust", "101219"}}},
		{0xff4285f4u, "fidelity", "light", "default", {{"primary", "0058bd"}, {"onPrimaryContainer", "fefcff"}, {"surfaceContainer", "ecedf7"}, {"tertiary", "8f4a00"}, {"outline", "727785"}, {"term4", "009993"}, {"mauve", "0047cd"}, {"kneutral", "c794ff"}, {"overlay1", "9598a4"}, {"crust", "ecebef"}}},
		{0xff4285f4u, "fruitsalad", "dark", "default", {{"primary", "54d6f3"}, {"onPrimaryContainer", "aaedff"}, {"surfaceContainer", "1c2029"}, {"tertiary", "adc6ff"}, {"outline", "8991a5"}, {"term4", "78b4c1"}, {"mauve", "72caf9"}, {"kneutral", "34c359"}, {"overlay1", "646b7b"}, {"crust", "0e121b"}}},
		{0xff4285f4u, "fruitsalad", "light", "default", {{"primary", "006879"}, {"onPrimaryContainer", "004e5c"}, {"surfaceContainer", "ebedfa"}, {"tertiary", "445e91"}, {"outline", "6f778b"}, {"term4", "009992"}, {"mauve", "005b7b"}, {"kneutral", "34c359"}, {"overlay1", "9398a8"}, {"crust", "ecebef"}}},
		{0xff4285f4u, "monochrome", "dark", "default", {{"primary", "ffffff"}, {"onPrimaryContainer", "000000"}, {"surfaceContainer", "1f1f1f"}, {"tertiary", "e2e2e2"}, {"outline", "919191"}, {"term4", "cfcfcf"}, {"mauve", "e5e5e5"}, {"kneutral", "e0e0e0"}, {"overlay1", "6b6b6b"}, {"crust", "121212"}}},
		{0xff4285f4u, "monochrome", "light", "default", {{"primary", "000000"}, {"onPrimaryContainer", "ffffff"}, {"surfaceContainer", "eeeeee"}, {"tertiary", "3b3b3b"}, {"outline", "777777"}, {"term4", "898989"}, {"mauve", "454545"}, {"kneutral", "6b6b6b"}, {"overlay1", "989898"}, {"crust", "ecebea"}}},
		{0xff4285f4u, "neutral", "dark", "default", {{"primary", "c6c6c6"}, {"onPrimaryContainer", "d0d0d0"}, {"surfaceContainer", "191919"}, {"tertiary", "e8e4e7"}, {"outline", "757575"}, {"term4", "9fabbc"}, {"mauve", "b7bfe3"}, {"kneutral", "bf9ce4"}, {"overlay1", "575757"}, {"crust", "0d0d0d"}}},
		{0xff4285f4u, "neutral", "light", "default", {{"primary", "5e5e5e"}, {"onPrimaryContainer", "525252"}, {"surfaceContainer", "eeeeee"}, {"tertiary", "605e64"}, {"outline", "7a7a7a"}, {"term4", "58938f"}, {"mauve", "304fa7"}, {"kneutral", "bf9ce4"}, {"overlay1", "9b9b9b"}, {"crust", "ecebea"}}},
		{0xff4285f4u, "rainbow", "dark", "default", {{"primary", "adc6ff"}, {"onPrimaryContainer", "d8e2ff"}, {"surfaceContainer", "1f1f1f"}, {"tertiary", "debcdf"}, {"outline", "919191"}, {"term4", "8dadd4"}, {"mauve", "adbdff"}, {"kneutral", "c794ff"}, {"overlay1", "6b6b6b"}, {"crust", "121212"}}},
		{0xff4285f4u, "rainbow", "light", "default", {{"primary", "315da8"}, {"onPrimaryContainer", "0f448e"}, {"surfaceContainer", "eeeeee"}, {"tertiary", "715573"}, {"outline", "777777"}, {"term4", "009993"}, {"mauve", "0047ce"}, {"kneutral", "c794ff"}, {"overlay1", "989898"}, {"crust", "ecebea"}}},
		{0xff4285f4u, "content", "dark", "default", {{"primary", "adc6ff"}, {"onPrimaryContainer", "001f4b"}, {"surfaceContainer", "1d2026"}, {"tertiary", "f4aeff"}, {"outline", "8c909f"}, {"term4", "8dadd4"}, {"mauve", "adbdff"}, {"kneutral", "c794ff"}, {"overlay1", "676a77"}, {"crust", "101219"}}},
		{0xff4285f4u, "content", "light", "default", {{"primary", "0058bd"}, {"onPrimaryContainer", "fefcff"}, {"surfaceContainer", "ecedf7"}, {"tertiary", "8b36a0"}, {"outline", "727785"}, {"term4", "009993"}, {"mauve", "0047cd"}, {"kneutral", "c794ff"}, {"overlay1", "9598a4"}, {"crust", "ecebef"}}},
		{0xffb33b15u, "tonalspot", "dark", "default", {{"primary", "f9b7a5"}, {"onPrimaryContainer", "ffdcd2"}, {"surfaceContainer", "221714"}, {"tertiary", "ffe8c4"}, {"outline", "84716c"}, {"term4", "b9ab66"}, {"mauve", "ffa9ab"}, {"kneutral", "ff8a62"}, {"overlay1", "635450"}, {"crust", "120c0a"}}},
		{0xffb33b15u, "tonalspot", "light", "default", {{"primary", "8c4f3d"}, {"onPrimaryContainer", "5f2b1c"}, {"surfaceContainer", "ffe9e4"}, {"tertiary", "765b25"}, {"outline", "8a7671"}, {"term4", "c97242"}, {"mauve", "aa0a2e"}, {"kneutral", "ff8a61"}, {"overlay1", "a89793"}, {"crust", "efeae9"}}},
		{0xffb33b15u, "vibrant", "dark", "default", {{"primary", "ff8f6f"}, {"onPrimaryContainer", "470e00"}, {"surfaceContainer", "36090b"}, {"tertiary", "eeacff"}, {"outline", "a16663"}, {"term4", "b9ab66"}, {"mauve", "ffa9ab"}, {"kneutral", "ff8a61"}, {"overlay1", "7e4846"}, {"crust", "230304"}}},
		{0xffb33b15u, "vibrant", "light", "default", {{"primary", "ab2d00"}, {"onPrimaryContainer", "470e00"}, {"surfaceContainer", "ffe1e0"}, {"tertiary", "833e9a"}, {"outline", "a26765"}, {"term4", "c97242"}, {"mauve", "aa0a2e"}, {"kneutral", "ff8a61"}, {"overlay1", "bb8c8a"}, {"crust", "efe7e6"}}},
		{0xffb33b15u, "expressive", "dark", "default", {{"primary", "ffb5a0"}, {"onPrimaryContainer", "5e2514"}, {"surfaceContainer", "2b1307"}, {"tertiary", "7fd7ff"}, {"outline", "986b55"}, {"term4", "b9ab66"}, {"mauve", "ffa9ab"}, {"kneutral", "ff8a61"}, {"overlay1", "734f3d"}, {"crust", "190903"}}},
		{0xffb33b15u, "expressive", "light", "default", {{"primary", "9c442a"}, {"onPrimaryContainer", "6e230c"}, {"surfaceContainer", "ffeae1"}, {"tertiary", "006786"}, {"outline", "a76d51"}, {"term4", "c97242"}, {"mauve", "aa0a2d"}, {"kneutral", "ff8a61"}, {"overlay1", "be927d"}, {"crust", "efeae9"}}},
		{0xffb33b15u, "fidelity", "dark", "default", {{"primary", "ffb5a0"}, {"onPrimaryContainer", "ffdad0"}, {"surfaceContainer", "291d19"}, {"tertiary", "a3c9ff"}, {"outline", "a88a82"}, {"term4", "b9ab66"}, {"mauve", "ffa9ab"}, {"kneutral", "ff8a61"}, {"overlay1", "7d655e"}, {"crust", "1b100c"}}},
		{0xffb33b15u, "fidelity", "light", "default", {{"primary", "902500"}, {"onPrimaryContainer", "ffdad0"}, {"surfaceContainer", "ffe9e4"}, {"tertiary", "004e8b"}, {"outline", "8c7169"}, {"term4", "c97242"}, {"mauve", "aa0a2d"}, {"kneutral", "ff8a61"}, {"overlay1", "aa948d"}, {"crust", "efeae9"}}},
		{0xffb33b15u, "fruitsalad", "dark", "default", {{"primary", "ffaedf"}, {"onPrimaryContainer", "ffd8ec"}, {"surfaceContainer", "2b1c18"}, {"tertiary", "ffb5a0"}, {"outline", "ae887e"}, {"term4", "b3a2d5"}, {"mauve", "f6a6e5"}, {"kneutral", "ff82b3"}, {"overlay1", "82645b"}, {"crust", "1d0f0b"}}},
		{0xffb33b15u, "fruitsalad", "light", "default", {{"primary", "914278"}, {"onPrimaryContainer", "752a5f"}, {"surfaceContainer", "ffe9e4"}, {"tertiary", "8f4c38"}, {"outline", "926f65"}, {"term4", "ca6c81"}, {"mauve", "9a0092"}, {"kneutral", "ff82b4"}, {"overlay1", "ae928b"}, {"crust", "efeae9"}}},
		{0xffb33b15u, "monochrome", "dark", "default", {{"primary", "ffffff"}, {"onPrimaryContainer", "000000"}, {"surfaceContainer", "1f1f1f"}, {"tertiary", "e2e2e2"}, {"outline", "919191"}, {"term4", "cfcfcf"}, {"mauve", "e5e5e5"}, {"kneutral", "e0e0e0"}, {"overlay1", "6b6b6b"}, {"crust", "121212"}}},
		{0xffb33b15u, "monochrome", "light", "default", {{"primary", "000000"}, {"onPrimaryContainer", "ffffff"}, {"surfaceContainer", "eeeeee"}, {"tertiary", "3b3b3b"}, {"outline", "777777"}, {"term4", "898989"}, {"mauve", "454545"}, {"kneutral", "6b6b6b"}, {"overlay1", "989898"}, {"crust", "ecebea"}}},
		{0xffb33b15u, "neutral", "dark", "default", {{"primary", "c7c7c7"}, {"onPrimaryContainer", "d0d0d0"}, {"surfaceContainer", "1a1a1a"}, {"tertiary", "e8e8e8"}, {"outline", "767676"}, {"term4", "b3ab8a"}, {"mauve", "e6b4b3"}, {"kneutral", "eb9475"}, {"overlay1", "585858"}, {"crust", "0d0d0d"}}},
		{0xffb33b15u, "neutral", "light", "default", {{"primary", "5f5f5f"}, {"onPrimaryContainer", "515151"}, {"surfaceContainer", "eeeeee"}, {"tertiary", "665d5e"}, {"outline", "7b7b7b"}, {"term4", "b77a5b"}, {"mauve", "9f2634"}, {"kneutral", "eb9575"}, {"overlay1", "9b9b9b"}, {"crust", "ecebea"}}},
		{0xffb33b15u, "rainbow", "dark", "default", {{"primary", "ffb5a0"}, {"onPrimaryContainer", "ffdbd1"}, {"surfaceContainer", "1f1f1f"}, {"tertiary", "d8c58d"}, {"outline", "919191"}, {"term4", "b9ab66"}, {"mauve", "ffa9ab"}, {"kneutral", "ff8a61"}, {"overlay1", "6b6b6b"}, {"crust", "121212"}}},
		{0xffb33b15u, "rainbow", "light", "default", {{"primary", "9b442a"}, {"onPrimaryContainer", "7c2d15"}, {"surfaceContainer", "eeeeee"}, {"tertiary", "6c5d2f"}, {"outline", "777777"}, {"term4", "c97242"}, {"mauve", "aa0a2d"}, {"kneutral", "ff8a61"}, {"overlay1", "989898"}, {"crust", "ecebea"}}},
		{0xffb33b15u, "content", "dark", "default", {{"primary", "ffb5a0"}, {"onPrimaryContainer", "ffdad0"}, {"surfaceContainer", "291d19"}, {"tertiary", "e5c362"}, {"outline", "a88a82"}, {"term4", "b9ab66"}, {"mauve", "ffa9ab"}, {"kneutral", "ff8a61"}, {"overlay1", "7d655e"}, {"crust", "1b100c"}}},
		{0xffb33b15u, "content", "light", "default", {{"primary", "902500"}, {"onPrimaryContainer", "ffdad0"}, {"surfaceContainer", "ffe9e4"}, {"tertiary", "745b00"}, {"outline", "8c7169"}, {"term4", "c97242"}, {"mauve", "aa0a2d"}, {"kneutral", "ff8a61"}, {"overlay1", "aa948d"}, {"crust", "efeae9"}}},
		{0xff6b6f72u, "tonalspot", "dark", "hard", {{"primary", "a3cce3"}, {"onPrimaryContainer", "c2e9ff"}, {"surfaceContainer", "040709"}, {"tertiary", "ced9ff"}, {"outline", "6e777c"}, {"term4", "7cb2c8"}, {"mauve", "86c6ff"}, {"kneutral", "c794ff"}, {"overlay1", "151616"}, {"crust", "000001"}}},
		{0xff6b6f72u, "neutral", "light", "hard", {{"primary", "5e5e5e"}, {"onPrimaryContainer", "525252"}, {"surfaceContainer", "f4f4f4"}, {"tertiary", "5d5f63"}, {"outline", "7b7b7b"}, {"term4", "58938f"}, {"mauve", "385773"}, {"kneutral", "bf9ce4"}, {"overlay1", "bfc3c4"}, {"crust", "f5f4f3"}}},
		{0xffb33b15u, "content", "dark", "hard", {{"primary", "ffb5a0"}, {"onPrimaryContainer", "ffdad0"}, {"surfaceContainer", "0e0705"}, {"tertiary", "e5c362"}, {"outline", "a88a82"}, {"term4", "b9ab66"}, {"mauve", "ffa9ab"}, {"kneutral", "ff8a61"}, {"overlay1", "1e1716"}, {"crust", "020000"}}},
	};
	// GOLDEN-END
	for (const auto& g: kGolden) {
		auto out = generate(g.src, g.variant, g.mode, g.flavour);
		QStringList bad;
		for (const auto& [k, v]: g.values)
			if (out.value(k).toString() != QLatin1String(v)) bad << QString("%1=%2 (want %3)").arg(k, out.value(k).toString(), v);
		expect(QString("material: %1 %2 %3 %4").arg(g.src, 8, 16, QChar('0')).arg(g.variant, g.mode, g.flavour), bad.isEmpty(), bad.join("; "));
	}

	// The CLI's Score on fixed populations.
	std::map<Argb, uint32_t> pops1 {{0xff4285f4, 120}, {0xffb33b15, 300}, {0xff6b6f72, 900}, {0xff20c060, 80},
	                                {0xffe0e0e0, 500}, {0xff101010, 700}, {0xff8040a0, 40}};
	std::map<Argb, uint32_t> pops2 {{0xff808080, 1000}, {0xff7f7f80, 10}, {0xff202020, 400}};
	auto s1 = cliScore(pops1, false).ToInt();
	auto s2 = cliScore(pops2, false).ToInt();
	expect("material: CLI score (populations 1)", s1 == 0xff20c060u, QString::number(s1, 16));
	expect("material: CLI score (populations 2)", s2 == 0xff7f7f80u, QString::number(s2, 16));

	// Deterministic pipeline on a synthetic image (no JPEG round trip, so codec independent).
	QImage img(64, 48, QImage::Format_RGB32);
	for (int y = 0; y < img.height(); y++)
		for (int x = 0; x < img.width(); x++) img.setPixel(x, y, x < 40 ? qRgb(30 + y, 60, 140 + x) : qRgb(200, 120 + y, 40));
	auto score = scoreThumbnail(img);
	auto sv = smartVariant(img);
	auto sm = smartMode(img);
	expect("material: image score + smart options", score != 0 && !sv.isEmpty() && (sm == "dark" || sm == "light"),
	       QString("%1 %2 %3").arg(QString::number(score, 16), sv, sm));
	return ok;
}

} // namespace qmlhost::material
