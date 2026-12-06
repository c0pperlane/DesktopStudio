#pragma once
// Dynamic colour for the `caelestia` command: a port of caelestia-dots/cli's
// utils/material (generator.py, score.py) and utils/colourfulness.py.
//
// The CLI runs materialyoucolor-python 3.0.x, whose default dynamic-colour spec is "2025".
// Here, HCT, the quantizer, contrast and blend come from Google's material-color-utilities C++
// (third_party/material-color-utilities). The 2021 and 2025 colour specs are ported in
// material_spec.cpp, because the C++ library only has 2021. Outputs were checked key by key
// against materialyoucolor v3.0.4 (see selfTest()).

#include <cstdint>
#include <functional>

#include <qimage.h>
#include <qjsonobject.h>
#include <qstring.h>
#include <qstringlist.h>

namespace qmlhost::material {

// tonalspot vibrant expressive fidelity fruitsalad monochrome neutral rainbow content (CLI order).
QStringList variants();

// The CLI's get_thumb: RGB, fitted into 128x128 keeping the aspect ratio (nearest), then a JPEG
// round trip at quality 75, because the CLI quantizes the saved thumbnail.jpg. `jpegOut` receives
// the encoded JPEG (empty when the qjpeg plugin is missing).
QImage thumbnail(const QImage& img, QByteArray* jpegOut = nullptr);

// Celebi quantization (Wu + WSMeans, 128 colours, every pixel) plus the CLI's own Score -> ARGB.
uint32_t scoreThumbnail(const QImage& thumb);

// Smart options (wallpaper.py get_smart_opts): variant from colourfulness, mode from the tone of
// the mean colour (> 60 -> light).
QString smartVariant(const QImage& thumb);
QString smartMode(const QImage& thumb);

// generator.py gen_scheme: every colour key the CLI writes to scheme.json, as lower-case 6-digit
// hex without '#'. The success* roles use the CLI's literal upper-case strings.
// variant: one of variants() (anything else behaves like the CLI: vibrant).
// mode: "light" | "dark". flavour: "default" | "hard".
QJsonObject generate(uint32_t primaryArgb, const QString& variant, const QString& mode, const QString& flavour);

// Golden checks against materialyoucolor v3.0.4 + the CLI's generator/score.
bool selfTest(const std::function<void(const QString&, bool, const QString&)>& check);

} // namespace qmlhost::material
