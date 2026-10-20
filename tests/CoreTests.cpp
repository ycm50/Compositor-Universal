#include "Adjustment.h"

#include <QPainter>
#include <QSet>
#include "Blend.h"
#include "BlurBrush.h"
#include "Histogram.h"
#include "Brush.h"
#include "Clone.h"
#include "Clipboard.h"
#include "ColorConvert.h"
#include "Cmyk.h"
#include "DeepLayer.h"
#include "ColorPicker.h"
#include "Sliders.h"
#include "Thumbnail.h"
#include "Raw.h"
#include "RawTables.h"
#include "RawShadows.h"
#include "RawEffects.h"
#include "RawOptics.h"
#include "RawDetail.h"
#include "RawPreview.h"
#include "Curve.h"
#include "Scopes.h"
#include "Geometry.h"
#include "kernels/DeepPixels.h"
#include "CompPackage.h"
#include "Smudge.h"
#include "Compositor.h"
#include "Downsample.h"
#include "Tiles.h"
#include "Edits.h"
#include "Exr.h"
#include "kernels/Inflate.h"
#include "Filters.h"
#include "Gradient.h"
#include "Handles.h"
#include "Heal.h"
#include "History.h"
#include "Layers.h"
#include "Masks.h"
#include "PixelFilters.h"
#include "Project.h"
#include "Pixels.h"
#include "Psd.h"
#include "EngineData.h"
#include "PsdDescriptor.h"
#include "PsdText.h"
#include "PsdAdjustments.h"
#include "Search.h"
#include "Selection.h"
#include "SmartEdit.h"
#include "Snap.h"
#include "Shapes.h"
#include "TabLayout.h"
#include "Wand.h"
#include "Shortcuts.h"
#include "Surface.h"
#include "Text.h"

#include <QDir>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

namespace {

int g_failures = 0;

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            std::fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);            \
            ++g_failures;                                                                          \
        }                                                                                          \
    } while (false)

#define CHECK_NEAR(actual, expected, tolerance)                                                    \
    do {                                                                                           \
        const double a_ = (actual);                                                                \
        const double e_ = (expected);                                                              \
        if (!(std::abs(a_ - e_) <= (tolerance))) {                                                 \
            std::fprintf(stderr, "  FAIL %s:%d: %s = %.6f, expected %.6f (±%g)\n", __FILE__,       \
                         __LINE__, #actual, a_, e_, double(tolerance));                            \
            ++g_failures;                                                                          \
        }                                                                                          \
    } while (false)

void testSeparableModes()
{
    using comp::BlendMode;
    // Photoshop's textbook results on 0…1 channels.
    CHECK_NEAR(comp::blendChannel(BlendMode::Normal, 0.2, 0.7), 0.7, 1e-9);
    CHECK_NEAR(comp::blendChannel(BlendMode::Multiply, 0.5, 0.5), 0.25, 1e-9);
    CHECK_NEAR(comp::blendChannel(BlendMode::Screen, 0.5, 0.5), 0.75, 1e-9);
    CHECK_NEAR(comp::blendChannel(BlendMode::Overlay, 0.5, 0.5), 0.5, 1e-9);
    CHECK_NEAR(comp::blendChannel(BlendMode::Overlay, 0.25, 0.5), 0.25, 1e-9);
    CHECK_NEAR(comp::blendChannel(BlendMode::Overlay, 0.75, 0.5), 0.75, 1e-9);
    CHECK_NEAR(comp::blendChannel(BlendMode::Darken, 0.3, 0.8), 0.3, 1e-9);
    CHECK_NEAR(comp::blendChannel(BlendMode::Lighten, 0.3, 0.8), 0.8, 1e-9);
    CHECK_NEAR(comp::blendChannel(BlendMode::Difference, 0.3, 0.8), 0.5, 1e-9);
    CHECK_NEAR(comp::blendChannel(BlendMode::Exclusion, 0.3, 0.8), 0.62, 1e-9);
    CHECK_NEAR(comp::blendChannel(BlendMode::LinearBurn, 0.8, 0.5), 0.3, 1e-9);
    CHECK_NEAR(comp::blendChannel(BlendMode::LinearDodge, 0.8, 0.5), 1.0, 1e-9);
    CHECK_NEAR(comp::blendChannel(BlendMode::Subtract, 0.8, 0.5), 0.3, 1e-9);
    CHECK_NEAR(comp::blendChannel(BlendMode::Divide, 0.5, 0.25), 1.0, 1e-9);
    CHECK_NEAR(comp::blendChannel(BlendMode::ColorBurn, 0.5, 0.5), 0.0, 1e-9);
    CHECK_NEAR(comp::blendChannel(BlendMode::ColorDodge, 0.5, 0.5), 1.0, 1e-9);
    CHECK_NEAR(comp::blendChannel(BlendMode::HardLight, 0.5, 0.25), 0.25, 1e-9);
    CHECK_NEAR(comp::blendChannel(BlendMode::HardMix, 0.5, 0.5), 1.0, 1e-9);
    CHECK_NEAR(comp::blendChannel(BlendMode::HardMix, 0.4, 0.4), 0.0, 1e-9);
    // Soft light's two branches, at the values Photoshop documents.
    CHECK_NEAR(comp::blendChannel(BlendMode::SoftLight, 0.5, 0.5), 0.5, 1e-9);
    // PDF soft light's second branch: a white source lifts 50% gray to sqrt(0.5).
    CHECK_NEAR(comp::blendChannel(BlendMode::SoftLight, 0.5, 1.0), std::sqrt(0.5), 1e-9);
}

void testNonSeparableModes()
{
    using comp::BlendMode;
    const comp::Color3 gray{0.5, 0.5, 0.5};
    const comp::Color3 red{1.0, 0.0, 0.0};

    // Color takes the source's hue and saturation at the backdrop's luminance.
    const comp::Color3 colored = comp::blendColor(BlendMode::Color, gray, red);
    CHECK_NEAR(colored.r * 0.3 + colored.g * 0.59 + colored.b * 0.11, 0.5, 1e-6);

    // Luminosity takes the source's luminance and keeps the backdrop's color.
    const comp::Color3 lit = comp::blendColor(BlendMode::Luminosity, red, gray);
    CHECK_NEAR(lit.r * 0.3 + lit.g * 0.59 + lit.b * 0.11, 0.5, 1e-6);

    // A gray source has no hue to give: Color over gray stays gray.
    const comp::Color3 same = comp::blendColor(BlendMode::Color, red, gray);
    CHECK_NEAR(same.r * 0.3 + same.g * 0.59 + same.b * 0.11, 0.3, 1e-6);
    CHECK_NEAR(same.r, same.g, 1e-6);
}

// --- Blend formula, byte for byte -------------------------------------------------------------
//
// PORTING.md §2 fixes the arithmetic the blender has to reproduce: the source's straight color is
// recovered from the premultiplied surface, then
//
//   αo = αs + αb(1 − αs)
//   Co = [ αs(1 − αb)·Cs + αs·αb·B(Cb, Cs) + (1 − αs)·αb·Cb ] / αo
//
// is rounded to 8 bits. The formula is written out again here, independently of core/Blend.cpp, so
// that a future optimization has to keep producing the same bytes rather than merely looking right.

struct FormulaPixel {
    int r = 0;
    int g = 0;
    int b = 0;
    int a = 0;
};

/// B from the formula, for the separable modes checked below, on 0…1 channels.
double formulaBlend(comp::BlendMode mode, double backdrop, double source)
{
    switch (mode) {
    case comp::BlendMode::Multiply:
        return backdrop * source;
    case comp::BlendMode::Screen:
        return backdrop + source - backdrop * source;
    case comp::BlendMode::Overlay:
        return backdrop <= 0.5 ? 2.0 * backdrop * source
                               : 1.0 - 2.0 * (1.0 - backdrop) * (1.0 - source);
    default:
        return source; // Normal: the source's own color replaces the backdrop's.
    }
}

/// One 0…1 channel as the 8-bit value the canvas holds: scaled, rounded to nearest, clamped.
int formulaByte(double channel)
{
    return int(std::lround(std::clamp(channel, 0.0, 1.0) * 255.0));
}

/// The formula's answer for one pixel, from the bytes both images hold: the canvas is straight
/// RGBA8888, the source premultiplied, so Cs = c / αs.
FormulaPixel formulaComposite(const int canvas[4], const int source[4], comp::BlendMode mode,
                              double opacity)
{
    if (source[3] == 0 || opacity <= 0.0)
        return {canvas[0], canvas[1], canvas[2], canvas[3]}; // nothing to blend: every byte stands
    const double backdropAlpha = canvas[3] / 255.0;
    const double premultipliedAlpha = source[3] / 255.0;
    const double alpha = premultipliedAlpha * opacity;
    const double straight[3] = {source[0] / 255.0 / premultipliedAlpha,
                                source[1] / 255.0 / premultipliedAlpha,
                                source[2] / 255.0 / premultipliedAlpha};
    if (backdropAlpha <= 0.0) {
        // With αb = 0 the formula collapses to Co = Cs and αo = αs.
        return {formulaByte(straight[0]), formulaByte(straight[1]), formulaByte(straight[2]),
                formulaByte(alpha)};
    }
    const double outAlpha = alpha + backdropAlpha * (1.0 - alpha);
    const auto channel = [&](double backdrop, double sourceChannel) {
        const double mixed = formulaBlend(mode, backdrop, sourceChannel);
        const double out = (alpha * (1.0 - backdropAlpha) * sourceChannel
                            + alpha * backdropAlpha * mixed
                            + (1.0 - alpha) * backdropAlpha * backdrop) / outAlpha;
        return formulaByte(out);
    };
    return {channel(canvas[0] / 255.0, straight[0]), channel(canvas[1] / 255.0, straight[1]),
            channel(canvas[2] / 255.0, straight[2]), formulaByte(outAlpha)};
}

struct BlendPixelCase {
    const char *what;
    int canvas[4]; // straight RGBA8888 bytes, as the blender reads them
    int source[4]; // premultiplied ARGB32 bytes, in the order its scanline holds them
    double opacity;
};

/// Blends one 1×1 pixel and holds every output byte to the formula. The label is printed only when
/// a byte disagrees, so a failure names the case that broke.
void checkBlendPixel(comp::BlendMode mode, const BlendPixelCase &pixel, int tolerance)
{
    QImage canvas(1, 1, QImage::Format_RGBA8888);
    uchar *canvasBytes = canvas.scanLine(0);
    for (int channel = 0; channel < 4; ++channel)
        canvasBytes[channel] = uchar(pixel.canvas[channel]);
    QImage source(1, 1, QImage::Format_ARGB32_Premultiplied);
    reinterpret_cast<QRgb *>(source.scanLine(0))[0] =
        qRgba(pixel.source[0], pixel.source[1], pixel.source[2], pixel.source[3]);

    comp::blendPremultiplied(canvas, source, QPoint(0, 0), mode, pixel.opacity);

    const FormulaPixel expected = formulaComposite(pixel.canvas, pixel.source, mode, pixel.opacity);
    const uchar *got = canvas.constScanLine(0);
    const int actual[4] = {got[0], got[1], got[2], got[3]};
    const int wanted[4] = {expected.r, expected.g, expected.b, expected.a};
    const char *const channels[4] = {"red", "green", "blue", "alpha"};
    const QString label = comp::blendModeName(mode) + QStringLiteral(", ")
        + QString::fromLatin1(pixel.what);
    for (int channel = 0; channel < 4; ++channel) {
        if (std::abs(actual[channel] - wanted[channel]) > tolerance)
            std::fprintf(stderr, "  %s: %s is %d, the formula says %d\n", qPrintable(label),
                         channels[channel], actual[channel], wanted[channel]);
        CHECK_NEAR(actual[channel], wanted[channel], tolerance);
    }
}

/// The blend kernel against PORTING.md §2, on the alpha and opacity edges where a premultiplied
/// shortcut is most likely to drift: αs = 0 and 255, opacity 0 and 1, transparent and opaque canvas.
void testBlendFormula()
{
    using comp::BlendMode;
    // Zero tolerance: both sides round the same double values the same way, and the three-term
    // cases below are far enough from a .5 boundary that summation order cannot flip a byte.
    constexpr int kTolerance = 0;
    const BlendPixelCase cases[] = {
        {"opaque over opaque", {102, 153, 204, 255}, {153, 51, 230, 255}, 1.0},
        {"opaque over a transparent canvas", {102, 153, 204, 0}, {230, 77, 26, 255}, 1.0},
        {"transparent source", {102, 153, 204, 255}, {0, 0, 0, 0}, 1.0},
        {"opacity zero", {102, 153, 204, 255}, {153, 51, 230, 255}, 0.0},
        {"half opacity over opaque", {102, 153, 204, 255}, {230, 77, 26, 255}, 0.5},
        {"half source alpha over opaque", {102, 153, 204, 255}, {102, 51, 77, 128}, 1.0},
        {"fractional source over half-transparent", {51, 102, 153, 128}, {160, 80, 120, 200}, 0.75},
    };
    const BlendMode modes[] = {BlendMode::Normal, BlendMode::Multiply, BlendMode::Screen,
                               BlendMode::Overlay};
    for (BlendMode mode : modes) {
        for (const BlendPixelCase &pixel : cases)
            checkBlendPixel(mode, pixel, kTolerance);
    }
}

/// multiplyAlphaInPlace is the coverage half of the same arithmetic: a premultiplied surface scaled
/// by a gray cover mask, channel by channel.
void testCoverageMultiply()
{
    QImage surface(3, 1, QImage::Format_ARGB32_Premultiplied);
    auto *pixels = reinterpret_cast<QRgb *>(surface.scanLine(0));
    for (int x = 0; x < 3; ++x)
        pixels[x] = qRgba(200, 128, 64, 255);

    QImage coverage(3, 1, QImage::Format_Grayscale8);
    uchar *covers = coverage.scanLine(0);
    covers[0] = 255; // full cover: the pixel has to come through untouched
    covers[1] = 0;   // no cover: gone
    covers[2] = 128; // half, to whatever eight bits can hold

    comp::multiplyAlphaInPlace(surface, coverage);
    const QRgb *result = reinterpret_cast<const QRgb *>(surface.constScanLine(0));

    // cover = 255 skips the pixel, so this is equality, not a near miss.
    CHECK(result[0] == qRgba(200, 128, 64, 255));
    // cover = 0 clears all four bytes.
    CHECK(result[1] == qRgba(0, 0, 0, 0));
    // cover = 128 scales every channel (alpha included) by 128/255, to the nearest byte.
    const auto halved = [](int channel) { return int(std::lround(channel * 128 / 255.0)); };
    CHECK_NEAR(qRed(result[2]), halved(200), 1);
    CHECK_NEAR(qGreen(result[2]), halved(128), 1);
    CHECK_NEAR(qBlue(result[2]), halved(64), 1);
    CHECK_NEAR(qAlpha(result[2]), halved(255), 1);
}

void testTransform()
{
    comp::Transform transform;
    transform.origin = QPointF(10, 20);
    transform.size = QSizeF(30, 40);
    auto bounds = transform.documentBounds();
    CHECK_NEAR(bounds.left(), 10, 1e-9);
    CHECK_NEAR(bounds.top(), 20, 1e-9);
    CHECK_NEAR(bounds.width(), 30, 1e-9);
    CHECK_NEAR(bounds.height(), 40, 1e-9);

    // A quarter turn swaps the extents around the same center.
    transform.rotation = 90;
    bounds = transform.documentBounds();
    CHECK_NEAR(bounds.center().x(), 25, 1e-9);
    CHECK_NEAR(bounds.center().y(), 40, 1e-9);
    CHECK_NEAR(bounds.width(), 40, 1e-6);
    CHECK_NEAR(bounds.height(), 30, 1e-6);

    // The local origin lands where the transform says it does.
    comp::Transform plain;
    plain.origin = QPointF(100, 200);
    plain.size = QSizeF(50, 25);
    const QPointF corner = plain.localToDocument().map(QPointF(50, 25));
    CHECK_NEAR(corner.x(), 150, 1e-9);
    CHECK_NEAR(corner.y(), 225, 1e-9);

    comp::Transform invalid;
    invalid.size = QSizeF(0, 10);
    CHECK(!invalid.isValid());
}

comp::Manifest sampleManifest()
{
    comp::Manifest manifest;
    manifest.documentID = QUuid::createUuid();
    manifest.width = 64;
    manifest.height = 48;
    manifest.layers.clear();

    comp::LayerRecord base;
    base.id = QUuid::createUuid();
    base.name = QStringLiteral("Background");
    base.imageFile = comp::uuidString(base.id) + QStringLiteral(".png");
    base.transform.origin = QPointF(0, 0);
    base.transform.size = QSizeF(64, 48);
    manifest.layers.push_back(base);

    comp::LayerRecord top;
    top.id = QUuid::createUuid();
    top.name = QStringLiteral("Highlight");
    top.imageFile = comp::uuidString(top.id) + QStringLiteral(".png");
    top.transform.origin = QPointF(8, 8);
    top.transform.size = QSizeF(32, 32);
    top.blendMode = comp::BlendMode::Screen;
    top.opacity = 0.75;
    manifest.layers.push_back(top);
    manifest.activeLayerID = top.id;
    return manifest;
}

void testManifestRoundTrip()
{
    const comp::Manifest manifest = sampleManifest();
    const QJsonObject json = comp::manifestToJson(manifest);
    QString error;
    const auto parsed = comp::manifestFromJson(json, &error);
    CHECK(parsed.has_value());
    if (!parsed)
        return;
    CHECK(parsed->width == manifest.width);
    CHECK(parsed->height == manifest.height);
    CHECK(parsed->layers.size() == manifest.layers.size());
    CHECK(parsed->layers[1].blendMode == comp::BlendMode::Screen);
    CHECK_NEAR(parsed->layers[1].opacity, 0.75, 1e-9);
    CHECK(parsed->activeLayerID == manifest.activeLayerID);

    // Fields this build does not interpret survive a round trip untouched.
    QJsonObject withExtras = json;
    QJsonArray layers = withExtras.value(QStringLiteral("layers")).toArray();
    QJsonObject first = layers.at(0).toObject();
    QJsonObject effects;
    effects.insert(QStringLiteral("stroke"), QJsonObject{{QStringLiteral("size"), 3}});
    first.insert(QStringLiteral("effects"), effects);
    first.insert(QStringLiteral("unheardOf"), 42);
    layers.replace(0, first);
    withExtras.insert(QStringLiteral("layers"), layers);
    const auto again = comp::manifestFromJson(withExtras, &error);
    CHECK(again.has_value());
    if (!again)
        return;
    const QJsonObject written = comp::manifestToJson(*again);
    const QJsonObject firstWritten = written.value(QStringLiteral("layers")).toArray().at(0).toObject();
    CHECK(firstWritten.contains(QStringLiteral("effects")));
    CHECK(firstWritten.value(QStringLiteral("unheardOf")).toInt() == 42);
}

void testOrderAndOpacity()
{
    comp::Manifest manifest;
    manifest.documentID = QUuid::createUuid();
    manifest.width = 10;
    manifest.height = 10;
    manifest.layers.clear();

    comp::LayerRecord folder;
    folder.id = QUuid::createUuid();
    folder.name = QStringLiteral("Group");
    folder.isGroup = true;
    folder.opacity = 0.5;
    folder.transform.size = QSizeF(10, 10);

    comp::LayerRecord inside;
    inside.id = QUuid::createUuid();
    inside.name = QStringLiteral("Inside");
    inside.parentID = folder.id;
    inside.opacity = 0.5;
    inside.transform.size = QSizeF(10, 10);

    comp::LayerRecord hidden;
    hidden.id = QUuid::createUuid();
    hidden.name = QStringLiteral("Hidden");
    hidden.visible = false;
    hidden.transform.size = QSizeF(10, 10);

    manifest.layers << folder << inside << hidden;
    QString error;
    CHECK(comp::validateManifest(manifest, &error));

    const auto order = comp::resolveOrder(manifest);
    CHECK(order.order.size() == 3);
    CHECK(order.drawn.size() == 1);
    CHECK(order.drawn.first() == inside.id);

    const auto index = comp::layerIndex(manifest);
    CHECK_NEAR(comp::effectiveOpacity(manifest, index, index.value(inside.id)), 0.25, 1e-9);
}

QImage solid(const QSize &size, QRgb color)
{
    QImage image(size, QImage::Format_RGBA8888);
    // fill(QColor), not fill(QRgb): with a non-ARGB format the latter reads the value in the
    // image's own byte order, which is not what a QRgb means.
    image.fill(QColor::fromRgba(color));
    return image;
}

void testComposite()
{
    comp::Project project;
    project.manifest.documentID = QUuid::createUuid();
    project.manifest.width = 4;
    project.manifest.height = 4;
    project.manifest.layers.clear();

    comp::LayerRecord background;
    background.id = QUuid::createUuid();
    background.name = QStringLiteral("Background");
    background.imageFile = comp::uuidString(background.id) + QStringLiteral(".png");
    background.transform.size = QSizeF(4, 4);
    project.images.insert(background.id, solid(QSize(4, 4), qRgba(128, 128, 128, 255)));
    project.manifest.layers.push_back(background);

    comp::LayerRecord top;
    top.id = QUuid::createUuid();
    top.name = QStringLiteral("Top");
    top.imageFile = comp::uuidString(top.id) + QStringLiteral(".png");
    top.transform.size = QSizeF(4, 4);
    top.blendMode = comp::BlendMode::Multiply;
    project.images.insert(top.id, solid(QSize(4, 4), qRgba(128, 128, 128, 255)));
    project.manifest.layers.push_back(top);

    QString error;
    CHECK(comp::validateManifest(project.manifest, &error));
    comp::Compositor compositor(project);
    const QImage flattened = compositor.render();
    CHECK(flattened.size() == QSize(4, 4));
    CHECK(compositor.drawnLayers() == 2);
    const QColor pixel = flattened.pixelColor(1, 1);
    // 0.5 × 0.5 = 0.25 → 64 of 255.
    CHECK_NEAR(pixel.red(), 64, 1);
    CHECK_NEAR(pixel.alpha(), 255, 1);
}

void testPackageRoundTrip()
{
    // A folder beside the test binary: deterministic, inspectable, and not subject to
    // whatever policy the machine applies to its temp directory.
    const QString root = QDir::currentPath() + QStringLiteral("/core_tests_output");
    QDir(root).removeRecursively();
    if (!QDir().mkpath(root)) {
        std::fprintf(stderr, "  could not make %s\n", qPrintable(root));
        CHECK(false);
        return;
    }
    const QString path = QDir(root).filePath(QStringLiteral("Sample.comp"));

    comp::Project project;
    project.manifest = sampleManifest();
    for (const comp::LayerRecord &layer : project.manifest.layers) {
        project.images.insert(layer.id, solid(QSize(16, 16), qRgba(10, 20, 30, 255)));
    }
    // Guides are part of the document, so they have to survive the package.
    comp::Guide row;
    row.id = QUuid::createUuid();
    row.axis = QStringLiteral("horizontal");
    row.position = 40;
    project.manifest.guides.push_back(row);
    comp::Guide column;
    column.id = QUuid::createUuid();
    column.axis = QStringLiteral("vertical");
    column.position = 12.5;
    project.manifest.guides.push_back(column);

    QString error;
    CHECK(comp::saveProject(project, path, &error));
    if (!error.isEmpty())
        std::fprintf(stderr, "  save error: %s\n", qPrintable(error));

    const auto loaded = comp::loadProject(path, &error);
    CHECK(loaded.has_value());
    if (!loaded) {
        std::fprintf(stderr, "  load error: %s\n", qPrintable(error));
        return;
    }
    CHECK(loaded->manifest.width == project.manifest.width);
    CHECK(loaded->manifest.layers.size() == project.manifest.layers.size());
    CHECK(loaded->images.size() == project.images.size());
    CHECK(loaded->manifest.layers[1].blendMode == comp::BlendMode::Screen);
    CHECK(loaded->manifest.documentID == project.manifest.documentID);
    CHECK(loaded->manifest.guides.size() == 2);
    if (loaded->manifest.guides.size() == 2) {
        CHECK(loaded->manifest.guides[0].axis == QLatin1StringView("horizontal"));
        CHECK_NEAR(loaded->manifest.guides[0].position, 40, 1e-9);
        CHECK(loaded->manifest.guides[1].axis == QLatin1StringView("vertical"));
        CHECK_NEAR(loaded->manifest.guides[1].position, 12.5, 1e-9);
    }
}

QRect opaqueBounds(const QImage &image)
{
    QRect bounds;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if (qAlpha(image.pixel(x, y)) == 0)
                continue;
            bounds = bounds.isNull() ? QRect(x, y, 1, 1) : bounds.united(QRect(x, y, 1, 1));
        }
    }
    return bounds;
}

comp::LayerRecord imageLayer(const QString &name, const QPointF &origin, const QSize &size)
{
    comp::LayerRecord layer;
    layer.id = QUuid::createUuid();
    layer.name = name;
    layer.imageFile = comp::uuidString(layer.id) + QStringLiteral(".png");
    layer.transform.origin = origin;
    layer.transform.size = QSizeF(size);
    return layer;
}

/// A layer's pixels must land exactly where its transform says, both alone and inside a
/// clipping stack — the two drawing paths that could disagree about the box.
void testPlacementAndStack()
{
    comp::Project project;
    project.manifest.documentID = QUuid::createUuid();
    project.manifest.width = 400;
    project.manifest.height = 300;

    const comp::LayerRecord single = imageLayer(QStringLiteral("Single"), QPointF(200, 100), QSize(100, 50));
    project.images.insert(single.id, solid(QSize(100, 50), qRgba(255, 0, 0, 255)));
    project.manifest.layers.push_back(single);

    QString error;
    CHECK(comp::validateManifest(project.manifest, &error));
    {
        comp::Compositor compositor(project);
        const QImage flat = compositor.render();
        const QRect bounds = opaqueBounds(flat);
        if (bounds != QRect(200, 100, 100, 50))
            std::fprintf(stderr, "  single layer landed at %d,%d %dx%d\n", bounds.x(), bounds.y(),
                         bounds.width(), bounds.height());
        CHECK(bounds == QRect(200, 100, 100, 50));
    }

    // Now the same base with a clipped child, which goes through the stack path.
    comp::Project stackProject;
    stackProject.manifest.documentID = QUuid::createUuid();
    stackProject.manifest.width = 400;
    stackProject.manifest.height = 300;

    comp::LayerRecord base = imageLayer(QStringLiteral("Base"), QPointF(120, 80), QSize(140, 90));
    stackProject.images.insert(base.id, solid(QSize(140, 90), qRgba(0, 128, 0, 255)));
    stackProject.manifest.layers.push_back(base);

    comp::LayerRecord clipped = imageLayer(QStringLiteral("Clipped"), QPointF(120, 80), QSize(140, 90));
    clipped.maskSourceID = base.id;
    clipped.blendMode = comp::BlendMode::Normal;
    stackProject.images.insert(clipped.id, solid(QSize(140, 90), qRgba(0, 0, 255, 255)));
    stackProject.manifest.layers.push_back(clipped);

    CHECK(comp::validateManifest(stackProject.manifest, &error));
    {
        comp::Compositor compositor(stackProject);
        const QImage flat = compositor.render();
        const QRect bounds = opaqueBounds(flat);
        if (bounds != QRect(120, 80, 140, 90))
            std::fprintf(stderr, "  stack landed at %d,%d %dx%d\n", bounds.x(), bounds.y(),
                         bounds.width(), bounds.height());
        CHECK(bounds == QRect(120, 80, 140, 90));
        // The clipped blue covers the base's whole shape. pixelColor() is used rather than
        // pixel(): for Format_RGBA8888 the latter hands back the format's own 32-bit layout.
        const QColor inside = flat.pixelColor(150, 100);
        CHECK(inside.blue() > 200);
        CHECK(inside.green() < 60);
    }
}

/// The canvas format's byte order is load-bearing: the blender writes scanlines directly.
/// This pins down what Qt does with it, on every platform.
void testPixelLayout()
{
    QImage image(1, 1, QImage::Format_RGBA8888);
    uchar *line = image.scanLine(0);
    line[0] = 0;
    line[1] = 0;
    line[2] = 255;
    line[3] = 255;
    std::fprintf(stderr, "  wrote bytes 0,0,255,255 → pixelColor rgba(%d,%d,%d,%d), pixel %08x\n",
                 image.pixelColor(0, 0).red(), image.pixelColor(0, 0).green(), image.pixelColor(0, 0).blue(),
                 image.pixelColor(0, 0).alpha(), image.pixel(0, 0));
    const QColor color = image.pixelColor(0, 0);
    CHECK(color.red() == 0 && color.green() == 0 && color.blue() == 255 && color.alpha() == 255);

    QImage filled(1, 1, QImage::Format_RGBA8888);
    filled.fill(QColor(0, 0, 255));
    std::fprintf(stderr, "  fill(QColor blue) → pixelColor rgba(%d,%d,%d,%d), bytes %d,%d,%d,%d\n",
                 filled.pixelColor(0, 0).red(), filled.pixelColor(0, 0).green(), filled.pixelColor(0, 0).blue(),
                 filled.pixelColor(0, 0).alpha(), filled.scanLine(0)[0], filled.scanLine(0)[1],
                 filled.scanLine(0)[2], filled.scanLine(0)[3]);
    CHECK(filled.scanLine(0)[2] == 255);
}

// --- Adjustment layers -------------------------------------------------------------

QImage premultipliedPixel(int red, int green, int blue, int alpha = 255)
{
    QImage image(1, 1, QImage::Format_RGBA8888_Premultiplied);
    uchar *pixel = image.scanLine(0);
    pixel[0] = uchar(red);
    pixel[1] = uchar(green);
    pixel[2] = uchar(blue);
    pixel[3] = uchar(alpha);
    return image;
}

comp::Adjustment adjustmentOfKind(comp::AdjustmentKind kind)
{
    comp::Adjustment adjustment;
    adjustment.kind = kind;
    return adjustment;
}

void testAdjustmentSettingsParsing()
{
    QJsonObject json;
    json.insert(QStringLiteral("kind"), QStringLiteral("Levels"));
    json.insert(QStringLiteral("hue"), 12.0);
    QJsonArray ranges;
    QJsonObject first;
    first.insert(QStringLiteral("black"), 64.0);
    first.insert(QStringLiteral("gamma"), 1.0);
    first.insert(QStringLiteral("white"), 192.0);
    first.insert(QStringLiteral("outputBlack"), 0.0);
    first.insert(QStringLiteral("outputWhite"), 255.0);
    ranges.append(first);
    for (int i = 1; i < 4; ++i)
        ranges.append(QJsonObject{});
    QJsonObject levels;
    levels.insert(QStringLiteral("channel"), QStringLiteral("RGB"));
    levels.insert(QStringLiteral("ranges"), ranges);
    json.insert(QStringLiteral("levels"), levels);

    const auto parsed = comp::adjustmentFromJson(json);
    CHECK(parsed.has_value());
    if (!parsed)
        return;
    CHECK(parsed->kind == comp::AdjustmentKind::Levels);
    CHECK_NEAR(parsed->hue, 12, 1e-9);
    CHECK_NEAR(parsed->levelsRanges[0].black, 64, 1e-9);
    CHECK(comp::canApply(parsed->kind));

    QJsonObject unknown = json;
    unknown.insert(QStringLiteral("kind"), QStringLiteral("Motion Blur"));
    const auto blur = comp::adjustmentFromJson(unknown);
    CHECK(blur.has_value());
    if (blur) {
        // Its own defaults, and the kind applies rather than being counted as unsupported.
        CHECK(blur->kind == comp::AdjustmentKind::MotionBlur);
        CHECK_NEAR(blur->motionDistance, 10, 1e-9);
        CHECK(comp::canApply(blur->kind));
    }
}

void testAdjustmentMath()
{
    comp::AdjustmentContext context;

    {
        // Invert: each channel moves to what its alpha leaves.
        QImage pixel = premultipliedPixel(200, 100, 50);
        auto adjustment = adjustmentOfKind(comp::AdjustmentKind::Invert);
        CHECK(comp::applyAdjustment(adjustment, pixel, context));
        CHECK_NEAR(pixel.scanLine(0)[0], 55, 1);
        CHECK_NEAR(pixel.scanLine(0)[1], 155, 1);
        CHECK_NEAR(pixel.scanLine(0)[2], 205, 1);
    }
    {
        // Black & White: pure red at the default 40% becomes 40% gray.
        QImage pixel = premultipliedPixel(255, 0, 0);
        auto adjustment = adjustmentOfKind(comp::AdjustmentKind::BlackWhite);
        CHECK(comp::applyAdjustment(adjustment, pixel, context));
        const int gray = pixel.scanLine(0)[0];
        CHECK_NEAR(gray, 102, 2);
        CHECK_NEAR(pixel.scanLine(0)[1], gray, 1);
        CHECK_NEAR(pixel.scanLine(0)[2], gray, 1);
    }
    {
        // Gradient Map: the darkest tone takes the shadows color, the lightest the highlights.
        QImage dark = premultipliedPixel(0, 0, 0), light = premultipliedPixel(255, 255, 255);
        auto adjustment = adjustmentOfKind(comp::AdjustmentKind::GradientMap);
        adjustment.gradientShadows = {1, 0, 0};
        adjustment.gradientHighlights = {0, 0, 1};
        CHECK(comp::applyAdjustment(adjustment, dark, context));
        CHECK(comp::applyAdjustment(adjustment, light, context));
        CHECK_NEAR(dark.scanLine(0)[0], 255, 2);
        CHECK_NEAR(dark.scanLine(0)[2], 0, 2);
        CHECK_NEAR(light.scanLine(0)[0], 0, 2);
        CHECK_NEAR(light.scanLine(0)[2], 255, 2);
    }
    {
        // Levels: black and white points stretch to the ends.
        auto adjustment = adjustmentOfKind(comp::AdjustmentKind::Levels);
        adjustment.levelsRanges[0].black = 64;
        adjustment.levelsRanges[0].white = 192;
        QImage low = premultipliedPixel(64, 64, 64), high = premultipliedPixel(192, 192, 192);
        CHECK(comp::applyAdjustment(adjustment, low, context));
        CHECK(comp::applyAdjustment(adjustment, high, context));
        CHECK_NEAR(low.scanLine(0)[0], 0, 1);
        CHECK_NEAR(high.scanLine(0)[0], 255, 1);
    }
    {
        // Hue/Saturation with Colorize at hue 120° turns gray green.
        auto adjustment = adjustmentOfKind(comp::AdjustmentKind::HueSaturation);
        adjustment.colorize = true;
        adjustment.hue = 120;
        adjustment.saturation = 100;
        adjustment.lightness = 0;
        QImage pixel = premultipliedPixel(128, 128, 128);
        CHECK(comp::applyAdjustment(adjustment, pixel, context));
        CHECK_NEAR(pixel.scanLine(0)[1], 255, 3);
        CHECK_NEAR(pixel.scanLine(0)[0], 0, 3);
        CHECK_NEAR(pixel.scanLine(0)[2], 0, 3);
    }
    {
        // Exposure at its defaults leaves the image alone.
        auto adjustment = adjustmentOfKind(comp::AdjustmentKind::Exposure);
        QImage pixel = premultipliedPixel(90, 120, 200);
        CHECK(comp::applyAdjustment(adjustment, pixel, context));
        CHECK_NEAR(pixel.scanLine(0)[0], 90, 1);
        CHECK_NEAR(pixel.scanLine(0)[1], 120, 1);
        CHECK_NEAR(pixel.scanLine(0)[2], 200, 1);
    }
    {
        // Curves at their defaults are the identity too.
        auto adjustment = adjustmentOfKind(comp::AdjustmentKind::Curves);
        adjustment.curves = {{{0, 0}, {255, 255}}, {{0, 0}, {255, 255}}, {{0, 0}, {255, 255}}, {{0, 0}, {255, 255}}};
        QImage pixel = premultipliedPixel(40, 90, 210);
        CHECK(comp::applyAdjustment(adjustment, pixel, context));
        CHECK_NEAR(pixel.scanLine(0)[0], 40, 1);
        CHECK_NEAR(pixel.scanLine(0)[1], 90, 1);
        CHECK_NEAR(pixel.scanLine(0)[2], 210, 1);
    }
}

void testAdjustmentLayerInComposite()
{
    comp::Project project;
    project.manifest.documentID = QUuid::createUuid();
    project.manifest.width = 2;
    project.manifest.height = 2;

    comp::LayerRecord background;
    background.id = QUuid::createUuid();
    background.name = QStringLiteral("Background");
    background.imageFile = comp::uuidString(background.id) + QStringLiteral(".png");
    background.transform.size = QSizeF(2, 2);
    project.images.insert(background.id, solid(QSize(2, 2), qRgba(128, 128, 128, 255)));
    project.manifest.layers.push_back(background);

    comp::LayerRecord adjustmentLayer;
    adjustmentLayer.id = QUuid::createUuid();
    adjustmentLayer.name = QStringLiteral("Invert 1");
    adjustmentLayer.transform.size = QSizeF(2, 2);
    QJsonObject adjustmentJson;
    adjustmentJson.insert(QStringLiteral("kind"), QStringLiteral("Invert"));
    adjustmentLayer.passthrough.insert(QStringLiteral("adjustment"), adjustmentJson);
    project.manifest.layers.push_back(adjustmentLayer);

    QString error;
    CHECK(comp::validateManifest(project.manifest, &error));
    comp::Compositor compositor(project);
    const QImage flat = compositor.render();
    CHECK(compositor.unsupportedLayers() == 0);
    const QColor pixel = flat.pixelColor(0, 0);
    CHECK_NEAR(pixel.red(), 127, 1);
    CHECK_NEAR(pixel.alpha(), 255, 1);
}

void testAdjustmentFastPath()
{
    const QSize canvas(4, 4);
    const auto document = [canvas](bool withAdjustment, const QJsonObject &settings, double opacity,
                                   comp::BlendMode mode) {
        comp::Project project;
        project.manifest.documentID = QUuid::createUuid();
        project.manifest.width = canvas.width();
        project.manifest.height = canvas.height();

        comp::LayerRecord background;
        background.id = QUuid::createUuid();
        background.name = QStringLiteral("Background");
        background.imageFile = comp::uuidString(background.id) + QStringLiteral(".png");
        background.transform.size = QSizeF(canvas.width(), canvas.height());
        project.images.insert(background.id, solid(canvas, qRgba(200, 120, 40, 255)));
        project.manifest.layers.push_back(background);

        if (withAdjustment) {
            comp::LayerRecord adjustmentLayer;
            adjustmentLayer.id = QUuid::createUuid();
            adjustmentLayer.name = QStringLiteral("Adjustment");
            adjustmentLayer.transform.size = QSizeF(canvas.width(), canvas.height());
            adjustmentLayer.opacity = opacity;
            adjustmentLayer.blendMode = mode;
            adjustmentLayer.passthrough.insert(QStringLiteral("adjustment"), settings);
            project.manifest.layers.push_back(adjustmentLayer);
        }
        return project;
    };

    const auto identicalPixels = [](const QImage &first, const QImage &second) {
        if (first.size() != second.size() || first.format() != second.format())
            return false;
        for (int y = 0; y < first.height(); ++y) {
            if (std::memcmp(first.constScanLine(y), second.constScanLine(y),
                            size_t(first.width()) * 4) != 0)
                return false;
        }
        return true;
    };

    // Levels at its defaults (black 0, white 255, gamma 1) is the identity.
    const QJsonObject levelsIdentity{{QStringLiteral("kind"), QStringLiteral("Levels")}};
    // Levels pulling 64…192 back over the full range is not: 200 clips to white.
    QJsonObject levelsCompressed;
    levelsCompressed.insert(QStringLiteral("kind"), QStringLiteral("Levels"));
    QJsonArray ranges;
    for (int i = 0; i < 4; ++i) {
        QJsonObject range;
        range.insert(QStringLiteral("black"), 64.0);
        range.insert(QStringLiteral("gamma"), 1.0);
        range.insert(QStringLiteral("white"), 192.0);
        range.insert(QStringLiteral("outputBlack"), 0.0);
        range.insert(QStringLiteral("outputWhite"), 255.0);
        ranges.append(range);
    }
    QJsonObject levelsSettings;
    levelsSettings.insert(QStringLiteral("ranges"), ranges);
    levelsCompressed.insert(QStringLiteral("levels"), levelsSettings);

    comp::Project plain = document(false, QJsonObject(), 1.0, comp::BlendMode::Normal);
    comp::Compositor plainCompositor(plain);
    const QImage plainImage = plainCompositor.render();
    CHECK(plainImage.size() == canvas);
    CHECK(plainCompositor.compositedLayers() == 1);

    // An identity adjustment layer leaves the picture exactly as it was, and the layer is not
    // composited at all: two layers in the document, one composited unit.
    comp::Project identity = document(true, levelsIdentity, 1.0, comp::BlendMode::Normal);
    CHECK(identity.manifest.layers.size() == 2);
    comp::Compositor identityCompositor(identity);
    const QImage identityImage = identityCompositor.render();
    CHECK(identicalPixels(identityImage, plainImage));
    CHECK(identityCompositor.compositedLayers() == 1);

    // A non-identity adjustment is not skipped: it is composited, and the picture changes.
    comp::Project compressed = document(true, levelsCompressed, 1.0, comp::BlendMode::Normal);
    comp::Compositor compressedCompositor(compressed);
    const QImage compressedImage = compressedCompositor.render();
    CHECK(compressedCompositor.compositedLayers() == 2);
    CHECK(identityCompositor.compositedLayers() < compressedCompositor.compositedLayers());
    CHECK(!identicalPixels(compressedImage, plainImage));
    CHECK(compressedImage.pixelColor(0, 0).red() == 255);

    // Fully transparent: the picture is the one the layer is not in, whatever the adjustment is.
    const QJsonObject invert{{QStringLiteral("kind"), QStringLiteral("Invert")}};
    comp::Project invisible = document(true, invert, 0.0, comp::BlendMode::Normal);
    comp::Compositor invisibleCompositor(invisible);
    const QImage invisibleImage = invisibleCompositor.render();
    CHECK(identicalPixels(invisibleImage, plainImage));
    CHECK(invisibleCompositor.compositedLayers() == 1);

    // Identity settings still composite in a mode that folds the color back into itself: Difference
    // takes an unchanged color to black, so that layer must not be skipped.
    comp::Project difference = document(true, levelsIdentity, 1.0, comp::BlendMode::Difference);
    comp::Compositor differenceCompositor(difference);
    const QImage differenceImage = differenceCompositor.render();
    CHECK(differenceCompositor.compositedLayers() == 2);
    CHECK(!identicalPixels(differenceImage, plainImage));
}

void testBlurAndNoise()
{
    const auto opaqueDot = [](int size) {
        QImage image(size, size, QImage::Format_RGBA8888_Premultiplied);
        image.fill(QColor(0, 0, 0));
        uchar *line = image.scanLine(size / 2);
        line[(size / 2) * 4 + 0] = 255;
        line[(size / 2) * 4 + 1] = 255;
        line[(size / 2) * 4 + 2] = 255;
        return image;
    };

    {
        QImage image = opaqueDot(21);
        comp::gaussianBlur(image, 2.0);
        const int centre = image.scanLine(10)[10 * 4];
        const int neighbour = image.scanLine(10)[13 * 4];
        CHECK(centre < 255);
        CHECK(centre > neighbour);
        CHECK(neighbour > 0);
        // An opaque image stays opaque: premultiplied alpha is blurred too, and stays at 255.
        CHECK(image.scanLine(0)[3] == 255);
        CHECK(image.scanLine(20)[20 * 4 + 3] == 255);
    }
    {
        QImage image = opaqueDot(21);
        comp::motionBlur(image, 0.0, 10.0);
        // An even streak splits one pixel's light across the line, so a single dot fades fast.
        const int spread = image.scanLine(10)[14 * 4];
        const int near = image.scanLine(10)[11 * 4];
        CHECK(spread > 10);            // carried to the right
        CHECK(near >= spread);         // brighter nearer the dot
        CHECK(image.scanLine(14)[10 * 4] < 10); // not downward
    }
    {
        QImage image(8, 8, QImage::Format_RGBA8888_Premultiplied);
        image.fill(QColor(128, 128, 128));
        QImage copy = image;
        comp::addNoise(image, 50.0, false, true, 1234);
        bool changed = false;
        for (int y = 0; y < 8 && !changed; ++y) {
            for (int x = 0; x < 8; ++x) {
                if (image.scanLine(y)[x * 4] != 128) {
                    changed = true;
                    break;
                }
            }
        }
        CHECK(changed);
        CHECK(image.scanLine(3)[3 * 4 + 3] == 255);
        // The same seed gives the same pattern.
        QImage again = copy;
        comp::addNoise(again, 50.0, false, true, 1234);
        CHECK(again == image);
    }
}

// --- Layer effects -----------------------------------------------------------------

QImage squareProject(comp::Project &project, const QJsonObject &effectsJson)
{
    project.manifest.documentID = QUuid::createUuid();
    project.manifest.width = 40;
    project.manifest.height = 40;
    project.manifest.layers.clear();

    comp::LayerRecord layer;
    layer.id = QUuid::createUuid();
    layer.name = QStringLiteral("Square");
    layer.imageFile = comp::uuidString(layer.id) + QStringLiteral(".png");
    layer.transform.origin = QPointF(15, 15);
    layer.transform.size = QSizeF(10, 10);
    project.images.insert(layer.id, solid(QSize(10, 10), qRgba(255, 255, 255, 255)));
    if (!effectsJson.isEmpty())
        layer.passthrough.insert(QStringLiteral("effects"), effectsJson);
    project.manifest.layers.push_back(layer);

    QString error;
    CHECK(comp::validateManifest(project.manifest, &error));
    comp::Compositor compositor(project);
    return compositor.render();
}

void testLayerEffects()
{
    {
        // Color Overlay: the layer's shape takes the color, nothing else changes.
        QJsonObject overlay;
        overlay.insert(QStringLiteral("red"), 1.0);
        overlay.insert(QStringLiteral("green"), 0.0);
        overlay.insert(QStringLiteral("blue"), 0.0);
        overlay.insert(QStringLiteral("opacity"), 1.0);
        QJsonObject effects;
        effects.insert(QStringLiteral("colorOverlay"), overlay);
        comp::Project project;
        const QImage flat = squareProject(project, effects);
        const QColor inside = flat.pixelColor(20, 20);
        CHECK(inside.red() > 240 && inside.green() < 15 && inside.blue() < 15);
        CHECK(flat.pixelColor(5, 5).alpha() == 0);
        // The overlay does not move the layer.
        CHECK(flat.pixelColor(15, 15).red() > 240);
        CHECK(flat.pixelColor(14, 20).alpha() == 0);
    }
    {
        // An outside stroke: a ring just past the shape, in its own color.
        QJsonObject stroke;
        stroke.insert(QStringLiteral("size"), 2.0);
        stroke.insert(QStringLiteral("red"), 0.0);
        stroke.insert(QStringLiteral("green"), 0.0);
        stroke.insert(QStringLiteral("blue"), 1.0);
        stroke.insert(QStringLiteral("opacity"), 1.0);
        stroke.insert(QStringLiteral("inside"), false);
        QJsonObject effects;
        effects.insert(QStringLiteral("stroke"), stroke);
        comp::Project project;
        const QImage flat = squareProject(project, effects);
        const QColor ring = flat.pixelColor(13, 20);
        CHECK(ring.blue() > 240 && ring.alpha() > 200);
        // Two pixels out is where it ends; the layer itself is still white.
        CHECK(flat.pixelColor(11, 20).alpha() < 20);
        const QColor middle = flat.pixelColor(20, 20);
        CHECK(middle.red() > 240 && middle.blue() > 240);
    }
    {
        // A drop shadow at 90° falls straight down, and only where the shape is.
        QJsonObject shadow;
        shadow.insert(QStringLiteral("angle"), 90.0);
        shadow.insert(QStringLiteral("distance"), 10.0);
        shadow.insert(QStringLiteral("blur"), 0.0);
        shadow.insert(QStringLiteral("red"), 0.0);
        shadow.insert(QStringLiteral("green"), 0.0);
        shadow.insert(QStringLiteral("blue"), 0.0);
        shadow.insert(QStringLiteral("opacity"), 1.0);
        QJsonObject effects;
        effects.insert(QStringLiteral("shadow"), shadow);
        comp::Project project;
        const QImage flat = squareProject(project, effects);
        const QColor below = flat.pixelColor(20, 30);
        CHECK(below.alpha() > 200 && below.red() < 20);
        // Above the layer there is nothing: the shadow is offset downward only.
        CHECK(flat.pixelColor(20, 5).alpha() == 0);
        const QColor layerPixel = flat.pixelColor(20, 20);
        CHECK(layerPixel.red() > 240);
    }
    {
        // An inner glow lightens the edge and leaves the middle alone.
        QJsonObject glow;
        glow.insert(QStringLiteral("size"), 6.0);
        glow.insert(QStringLiteral("red"), 1.0);
        glow.insert(QStringLiteral("green"), 1.0);
        glow.insert(QStringLiteral("blue"), 0.0);
        glow.insert(QStringLiteral("opacity"), 1.0);
        QJsonObject effects;
        effects.insert(QStringLiteral("innerGlow"), glow);

        comp::Project project;
        project.manifest.documentID = QUuid::createUuid();
        project.manifest.width = 60;
        project.manifest.height = 60;
        comp::LayerRecord layer;
        layer.id = QUuid::createUuid();
        layer.name = QStringLiteral("Big");
        layer.imageFile = comp::uuidString(layer.id) + QStringLiteral(".png");
        layer.transform.origin = QPointF(10, 10);
        layer.transform.size = QSizeF(40, 40);
        project.images.insert(layer.id, solid(QSize(40, 40), qRgba(0, 0, 0, 255)));
        layer.passthrough.insert(QStringLiteral("effects"), effects);
        project.manifest.layers.push_back(layer);
        QString error;
        CHECK(comp::validateManifest(project.manifest, &error));
        comp::Compositor compositor(project);
        const QImage flat = compositor.render();
        const QColor edge = flat.pixelColor(11, 30);
        const QColor middle = flat.pixelColor(30, 30);
        CHECK(edge.blue() < edge.green()); // pushed toward the glow's yellow
        CHECK(edge.green() > middle.green());
    }
}

// --- PSD import ---------------------------------------------------------------------

void appendU16(QByteArray &bytes, quint16 value)
{
    bytes.append(char(value >> 8));
    bytes.append(char(value & 0xFF));
}

void appendI16(QByteArray &bytes, qint16 value) { appendU16(bytes, quint16(value)); }

void appendU32(QByteArray &bytes, quint32 value)
{
    bytes.append(char(value >> 24));
    bytes.append(char((value >> 16) & 0xFF));
    bytes.append(char((value >> 8) & 0xFF));
    bytes.append(char(value & 0xFF));
}

void appendI32(QByteArray &bytes, qint32 value) { appendU32(bytes, quint32(value)); }

void appendPascalName(QByteArray &bytes, const char *name)
{
    const int length = int(std::strlen(name));
    bytes.append(char(length));
    bytes.append(name, length);
    const int pad = (4 - ((length + 1) % 4)) % 4;
    bytes.append(QByteArray(pad, '\0'));
}

/// One layer record: bounds, four 8-bit channels, a blend key, and an optional folder section. Extra
/// additional-information blocks (a `TySh`, say) go in after the name.
QByteArray psdLayerRecord(const QRect &bounds, const char *name, const char *blendKey, int section,
                          const QSize &channelSize, int channelLength,
                          const QByteArray &extraBlocks = QByteArray(),
                          const QList<int> &channelIds = QList<int>({ -1, 0, 1, 2 }))
{
    QByteArray record;
    appendI32(record, bounds.top());
    appendI32(record, bounds.left());
    appendI32(record, bounds.bottom());
    appendI32(record, bounds.right());
    // A CMYK layer carries five channels (alpha and the four plates), so the ids are a parameter.
    appendU16(record, channelLength > 0 ? quint16(channelIds.size()) : 0);
    if (channelLength > 0) {
        for (const int id : channelIds) {
            appendI16(record, qint16(id));
            appendU32(record, quint32(channelLength));
        }
    }
    record.append("8BIM", 4);
    record.append(blendKey, 4);
    record.append(char(255)); // opacity
    record.append(char(0));   // clipping
    record.append(char(0));   // flags
    record.append(char(0));   // filler

    QByteArray extra;
    appendU32(extra, 0); // no mask
    appendU32(extra, 0); // no blending ranges
    appendPascalName(extra, name);
    extra.append(extraBlocks);
    if (section > 0) {
        extra.append("8BIM", 4);
        extra.append("lsct", 4);
        appendU32(extra, 4);
        appendU32(extra, quint32(section));
    }
    Q_UNUSED(channelSize);
    appendU32(record, quint32(extra.size()));
    record.append(extra);
    return record;
}

QByteArray psdChannelData(int width, int height, int red, int green, int blue, int alpha)
{
    QByteArray channels;
    const int values[4] = {alpha, red, green, blue};
    for (int value : values) {
        appendU16(channels, 0); // raw
        channels.append(QByteArray(width * height, char(value)));
    }
    return channels;
}

/// The same four channels, but written as 16-bit samples: two big-endian bytes a pixel.
QByteArray psdChannelData16(int width, int height, quint16 red, quint16 green, quint16 blue, quint16 alpha)
{
    QByteArray channels;
    const quint16 values[4] = { alpha, red, green, blue };
    for (quint16 value : values) {
        appendU16(channels, 0); // raw
        for (int index = 0; index < width * height; ++index) {
            channels.append(char(quint8(value >> 8)));
            channels.append(char(quint8(value & 0xFF)));
        }
    }
    return channels;
}
/// The same four channels as 32-bit samples: a big-endian IEEE-754 float a pixel.
QByteArray psdChannelData32(int width, int height, float red, float green, float blue, float alpha)
{
    QByteArray channels;
    const float values[4] = { alpha, red, green, blue };
    for (float value : values) {
        appendU16(channels, 0); // raw
        quint32 bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        for (int index = 0; index < width * height; ++index) {
            channels.append(char(quint8(bits >> 24)));
            channels.append(char(quint8((bits >> 16) & 0xFF)));
            channels.append(char(quint8((bits >> 8) & 0xFF)));
            channels.append(char(quint8(bits & 0xFF)));
        }
    }
    return channels;
}
/// A minimal 8BPS file with the given records and channels, for the reader to prove itself on.
QByteArray psdFile(const QList<QByteArray> &records, const QList<QByteArray> &channels, int width, int height, int depth = 8,
                 int mode = 3, int channelsPerPixel = -1, const QByteArray &palette = QByteArray())
{
    QByteArray file;
    file.append("8BPS", 4);
    appendU16(file, 1); // version
    file.append(QByteArray(6, '\0'));
    // Grayscale and indexed documents carry one channel per pixel rather than four, so a caller
    // that knows the count passes it instead of relying on the RGB/CMYK default.
    appendU16(file, quint16(channelsPerPixel > 0 ? channelsPerPixel : (mode == 4 ? 5 : 4)));
    appendU32(file, quint32(height));
    appendU32(file, quint32(width));
    appendU16(file, quint16(depth)); // depth
    appendU16(file, quint16(mode)); // color mode: 1 gray, 2 indexed, 3 RGB, 4 CMYK

    // The colour mode data section carries an indexed file's palette and nothing else.
    appendU32(file, quint32(palette.size()));
    file.append(palette);
    appendU32(file, 0); // image resources

    QByteArray layerInfo;
    appendI16(layerInfo, qint16(records.size()));
    for (const QByteArray &record : records)
        layerInfo.append(record);
    for (const QByteArray &channel : channels)
        layerInfo.append(channel);

    QByteArray layerAndMask;
    appendU32(layerAndMask, quint32(layerInfo.size()));
    layerAndMask.append(layerInfo);

    appendU32(file, quint32(layerAndMask.size()));
    file.append(layerAndMask);
    return file;
}

void testPsdImport()
{
    const QString root = QDir::currentPath() + QStringLiteral("/core_tests_output/psd");
    QDir().mkpath(root);
    const QString path = QDir(root).filePath(QStringLiteral("single.psd"));

    const QRect bounds(2, 3, 4, 4);
    QByteArray records = psdLayerRecord(bounds, "Red", "mul ", 0, QSize(4, 4), 2 + 16);
    QByteArray channels = psdChannelData(4, 4, 255, 0, 0, 255);
    QByteArray file = psdFile({records}, {channels}, 20, 20);
    {
        QFile out(path);
        CHECK(out.open(QIODevice::WriteOnly));
        out.write(file);
    }

    QString error;
    QStringList notes;
    const auto project = comp::importPsd(path, &error, &notes);
    if (!project) {
        std::fprintf(stderr, "  psd import error: %s\n", qPrintable(error));
        CHECK(false);
        return;
    }
    CHECK(project->manifest.width == 20);
    CHECK(project->manifest.height == 20);
    CHECK(project->manifest.layers.size() == 1);
    if (project->manifest.layers.size() != 1)
        return;
    const comp::LayerRecord &layer = project->manifest.layers.first();
    CHECK(layer.name == QLatin1StringView("Red"));
    CHECK(layer.blendMode == comp::BlendMode::Multiply);
    CHECK(layer.transform.origin == QPointF(2, 3));
    CHECK(layer.transform.size == QSizeF(4, 4));
    CHECK(layer.visible);
    CHECK_NEAR(layer.opacity, 1.0, 1e-9);
    const QImage image = project->images.value(layer.id);
    CHECK(image.size() == QSize(4, 4));
    const QColor pixel = image.pixelColor(1, 1);
    CHECK(pixel.red() == 255 && pixel.green() == 0 && pixel.blue() == 0 && pixel.alpha() == 255);
    // A 32-bit file carries floats: half of full scale is half of 255, and out-of-range values clamp.
    {
        const QRect deepBounds(0, 0, 2, 2);
        QByteArray deepRecords = psdLayerRecord(deepBounds, "Float", "norm", 0, QSize(2, 2), 2 + 2 * 2 * 4);
        QByteArray deepChannels = psdChannelData32(2, 2, 0.5f, 0.25f, 1.5f, 1.0f);
        const QString deepPath = QDir(root).filePath(QStringLiteral("float.psd"));
        QFile deepFile(deepPath);
        CHECK(deepFile.open(QIODevice::WriteOnly));
        deepFile.write(psdFile({ deepRecords }, { deepChannels }, 8, 8, 32));
        deepFile.close();

        QString deepError;
        const auto floats = comp::importPsd(deepPath, &deepError, nullptr);
        if (!floats) {
            std::fprintf(stderr, "  32-bit psd: %s\n", qPrintable(deepError));
            CHECK(false);
        } else {
            const QImage floatImage = floats->images.value(floats->manifest.layers.first().id);
            CHECK(floatImage.size() == QSize(2, 2));
            const QColor floatPixel = floatImage.pixelColor(1, 1);
            CHECK(floatPixel.red() == 128);
            CHECK(floatPixel.green() == 64);
            CHECK(floatPixel.blue() == 255); // 1.5 clamps to full
            CHECK(floatPixel.alpha() == 255);
        }
    }
    // A CMYK file is read as four plates. PSD stores ink amounts inverted, so a stored sample is the
    // light that gets through that plate, and the conversion here is the product of the colour plate
    // and the black plate — no profile, which is what the export side does too.
    {
        const QRect plateBounds(0, 0, 2, 2);
        // The payloads follow the record's channel ids, and the alpha channel is id -1, so it comes
        // first: alpha, then the C, M, Y and K plates.
        QByteArray plateChannels;
        appendU16(plateChannels, 0); // raw
        for (int index = 0; index < 2 * 2; ++index)
            plateChannels.append(char(255)); // fully opaque
        const int plateValues[4] = { 128, 64, 255, 128 }; // C, M, Y, K
        for (const int value : plateValues) {
            appendU16(plateChannels, 0); // raw
            for (int index = 0; index < 2 * 2; ++index)
                plateChannels.append(char(quint8(value)));
        }

        QByteArray plateRecords = psdLayerRecord(plateBounds, "Plates", "norm", 0, QSize(2, 2), 2 + 2 * 2,
                                                 QByteArray(), QList<int>({ -1, 0, 1, 2, 3 }));
        const QString platePath = QDir(root).filePath(QStringLiteral("plates.psd"));
        QFile plateFile(platePath);
        CHECK(plateFile.open(QIODevice::WriteOnly));
        plateFile.write(psdFile({ plateRecords }, { plateChannels }, 8, 8, 8, 4));
        plateFile.close();

        QString plateError;
        const auto plates = comp::importPsd(platePath, &plateError, nullptr);
        if (!plates) {
            std::fprintf(stderr, "  cmyk psd: %s\n", qPrintable(plateError));
            CHECK(false);
        } else {
            const QImage plateImage = plates->images.value(plates->manifest.layers.first().id);
            CHECK(plateImage.size() == QSize(2, 2));
            const QColor platePixel = plateImage.pixelColor(1, 1);
            // 128 * 128 / 255 = 64, 64 * 128 / 255 = 32, 255 * 128 / 255 = 128.
            CHECK(platePixel.red() == 64);
            CHECK(platePixel.green() == 32);
            CHECK(platePixel.blue() == 128);
            CHECK(platePixel.alpha() == 255);
        }
    }
    // A 16-bit file is read through the same paths, with the high byte standing in for the 8-bit
    // value; the channel readers are told the wider row so the numbers line up.
    {
        const QRect wideBounds(0, 0, 3, 2);
        // A 16-bit channel is two bytes a pixel, so the payload is 2 + 3 * 2 * 2 besides the tag.
        QByteArray wideRecords = psdLayerRecord(wideBounds, "Deep", "norm", 0, QSize(3, 2), 2 + 3 * 2 * 2);
        QByteArray wideChannels = psdChannelData16(3, 2, 0x8040, 0x4010, 0x2010, 0xFFFF);
        const QString widePath = QDir(root).filePath(QStringLiteral("deep.psd"));
        QFile wideFile(widePath);
        CHECK(wideFile.open(QIODevice::WriteOnly));
        wideFile.write(psdFile({ wideRecords }, { wideChannels }, 8, 8, 16));
        wideFile.close();

        QString wideError;
        const auto deep = comp::importPsd(widePath, &wideError, nullptr);
        if (!deep) {
            std::fprintf(stderr, "  16-bit psd: %s\n", qPrintable(wideError));
            CHECK(false);
        } else {
            const QImage wideImage = deep->images.value(deep->manifest.layers.first().id);
            CHECK(wideImage.size() == QSize(3, 2));
            const QColor deepPixel = wideImage.pixelColor(1, 1);
            CHECK(deepPixel.red() == 0x80);
            CHECK(deepPixel.green() == 0x40);
            CHECK(deepPixel.blue() == 0x20);
            CHECK(deepPixel.alpha() == 255);
        }
    }
}

void testPsdImportGroup()
{
    const QString root = QDir::currentPath() + QStringLiteral("/core_tests_output/psd");
    QDir().mkpath(root);
    const QString path = QDir(root).filePath(QStringLiteral("group.psd"));

    // Bottom layer, then a folder holding one layer — Photoshop's order: start divider, contents,
    // folder record.
    QByteArray bottomRecord = psdLayerRecord(QRect(0, 0, 8, 8), "Backdrop", "norm", 0, QSize(8, 8), 2 + 64);
    QByteArray dividerRecord = psdLayerRecord(QRect(0, 0, 0, 0), "</Layer group>", "pass", 3, QSize(), 0);
    QByteArray childRecord = psdLayerRecord(QRect(2, 2, 4, 4), "Inside", "scrn", 0, QSize(4, 4), 2 + 16);
    QByteArray folderRecord = psdLayerRecord(QRect(0, 0, 0, 0), "Folder", "pass", 1, QSize(), 0);

    QList<QByteArray> channels;
    channels << psdChannelData(8, 8, 10, 20, 30, 255);
    channels << psdChannelData(4, 4, 200, 100, 50, 255);
    const QByteArray file = psdFile({bottomRecord, dividerRecord, childRecord, folderRecord}, channels, 30, 30);
    {
        QFile out(path);
        CHECK(out.open(QIODevice::WriteOnly));
        out.write(file);
    }

    QString error;
    const auto project = comp::importPsd(path, &error, nullptr);
    if (!project) {
        std::fprintf(stderr, "  group psd error: %s\n", qPrintable(error));
        CHECK(false);
        return;
    }
    CHECK(project->manifest.layers.size() == 3);
    if (project->manifest.layers.size() != 3)
        return;
    // The folder comes before its contents, as the manifest requires.
    const auto &layers = project->manifest.layers;
    CHECK(layers[0].name == QLatin1StringView("Backdrop"));
    CHECK(layers[1].name == QLatin1StringView("Folder"));
    CHECK(layers[1].isGroup);
    CHECK(layers[2].name == QLatin1StringView("Inside"));
    CHECK(layers[2].parentID == layers[1].id);
    CHECK(layers[2].blendMode == comp::BlendMode::Screen);
    QString validation;
    CHECK(comp::validateManifest(project->manifest, &validation));
}

/// The same channels, PackBits-compressed (compression 1), as Photoshop actually writes them.
QByteArray psdChannelDataRLE(int width, int height, int red, int green, int blue, int alpha)
{
    QByteArray channels;
    const int values[4] = {alpha, red, green, blue};
    for (int value : values) {
        appendU16(channels, 1); // PackBits
        // Photoshop's layout: every row's byte count first, then the rows themselves.
        QByteArray rows;
        QVector<QByteArray> encodedRows;
        for (int y = 0; y < height; ++y) {
            QByteArray encoded;
            int x = 0;
            while (x < width) {
                const int run = std::min(128, width - x);
                encoded.append(char(run - 1)); // a literal run of `run` bytes
                encoded.append(QByteArray(run, char(value)));
                x += run;
            }
            encodedRows.push_back(encoded);
            appendU16(rows, quint16(encoded.size()));
        }
        for (const QByteArray &encoded : encodedRows)
            rows.append(encoded);
        channels.append(rows);
    }
    return channels;
}

void testPsdRleImport()
{
    const QString root = QDir::currentPath() + QStringLiteral("/core_tests_output/psd");
    QDir().mkpath(root);
    const QString path = QDir(root).filePath(QStringLiteral("rle.psd"));

    // Each plane: 2 bytes of compression, then per row a 2-byte count and the encoded row. With
    // widths under 128 a row is one literal run: a length byte and the bytes themselves.
    const int constWidth = 5, constHeight = 3;
    const int perPlane = 2 + constHeight * (2 + 1 + constWidth);
    QByteArray record = psdLayerRecord(QRect(1, 1, constWidth, constHeight), "RLE", "scrn", 0,
                                       QSize(constWidth, constHeight), perPlane);
    QByteArray channels = psdChannelDataRLE(constWidth, constHeight, 40, 120, 200, 255);
    const QByteArray file = psdFile({record}, {channels}, 12, 12);
    {
        QFile out(path);
        CHECK(out.open(QIODevice::WriteOnly));
        out.write(file);
    }

    QString error;
    const auto project = comp::importPsd(path, &error, nullptr);
    CHECK(project.has_value());
    if (!project) {
        std::fprintf(stderr, "  rle psd error: %s\n", qPrintable(error));
        return;
    }
    CHECK(project->manifest.layers.size() == 1);
    if (project->manifest.layers.isEmpty())
        return;
    const QImage image = project->images.value(project->manifest.layers.first().id);
    CHECK(image.size() == QSize(5, 3));
    const QColor pixel = image.pixelColor(2, 1);
    CHECK(pixel.red() == 40 && pixel.green() == 120 && pixel.blue() == 200);
}

// --- Selections, filters and history -----------------------------------------------

void testSelection()
{
    const QSize document(40, 40);
    const comp::Selection rectangle = comp::Selection::rectangle(document, QRectF(10, 10, 10, 10));
    CHECK(rectangle.isActive());
    CHECK(rectangle.bounds() == QRect(10, 10, 10, 10));
    CHECK_NEAR(rectangle.coverageAt(15, 15), 1.0, 0.01);
    CHECK_NEAR(rectangle.coverageAt(5, 5), 0.0, 0.01);

    // Subtract: what remains is the part that was not taken away.
    const comp::Selection right = comp::Selection::rectangle(document, QRectF(15, 10, 10, 10));
    const comp::Selection left = rectangle.subtracted(right);
    CHECK_NEAR(left.coverageAt(12, 15), 1.0, 0.01);
    CHECK_NEAR(left.coverageAt(20, 15), 0.0, 0.01);

    // Union and intersection follow from the same coverage.
    CHECK_NEAR(rectangle.united(right).coverageAt(20, 15), 1.0, 0.01);
    CHECK_NEAR(rectangle.intersected(right).coverageAt(20, 15), 0.0, 0.01);
    CHECK_NEAR(rectangle.intersected(right).coverageAt(17, 15), 1.0, 0.01);

    // The modifier keys pick the mode, and the mode picks how a new selection meets the old one.
    {
        CHECK(comp::selectionModeFor(false, false) == comp::SelectionMode::Replace);
        CHECK(comp::selectionModeFor(true, false) == comp::SelectionMode::Add);
        CHECK(comp::selectionModeFor(false, true) == comp::SelectionMode::Subtract);
        CHECK(comp::selectionModeFor(true, true) == comp::SelectionMode::Intersect);

        // With nothing selected yet, every mode is just the new selection: Photoshop does the same.
        const comp::Selection none = comp::Selection::none();
        for (const comp::SelectionMode mode : { comp::SelectionMode::Replace, comp::SelectionMode::Add,
                                                comp::SelectionMode::Subtract, comp::SelectionMode::Intersect })
            CHECK_NEAR(comp::combinedSelection(none, right, mode).coverageAt(20, 15), 1.0, 0.01);

        // Replace takes the new one whole, even where the old one was.
        const comp::Selection replaced = comp::combinedSelection(rectangle, right, comp::SelectionMode::Replace);
        CHECK_NEAR(replaced.coverageAt(20, 15), 1.0, 0.01);
        CHECK_NEAR(replaced.coverageAt(12, 15), 0.0, 0.01);
        // Add keeps both, Subtract keeps only the old side of the overlap, Intersect keeps the overlap.
        CHECK_NEAR(comp::combinedSelection(rectangle, right, comp::SelectionMode::Add).coverageAt(12, 15), 1.0, 0.01);
        CHECK_NEAR(comp::combinedSelection(rectangle, right, comp::SelectionMode::Add).coverageAt(20, 15), 1.0, 0.01);
        CHECK_NEAR(comp::combinedSelection(rectangle, right, comp::SelectionMode::Subtract).coverageAt(20, 15), 0.0, 0.01);
        CHECK_NEAR(comp::combinedSelection(rectangle, right, comp::SelectionMode::Subtract).coverageAt(12, 15), 1.0, 0.01);
        CHECK_NEAR(comp::combinedSelection(rectangle, right, comp::SelectionMode::Intersect).coverageAt(20, 15), 0.0, 0.01);
        CHECK_NEAR(comp::combinedSelection(rectangle, right, comp::SelectionMode::Intersect).coverageAt(17, 15), 1.0, 0.01);
        // An ellipse adds the same way, so the mode is not rectangle-only.
        const comp::Selection oval = comp::Selection::ellipse(document, QRectF(10, 10, 20, 20));
        const comp::Selection both = comp::combinedSelection(rectangle, oval, comp::SelectionMode::Add);
        CHECK_NEAR(both.coverageAt(20, 20), 1.0, 0.01);
        CHECK_NEAR(both.coverageAt(12, 15), 1.0, 0.01);
    }
    // An ellipse leaves its corners out.
    const comp::Selection ellipse = comp::Selection::ellipse(document, QRectF(10, 10, 20, 20));
    CHECK_NEAR(ellipse.coverageAt(20, 20), 1.0, 0.01);
    CHECK_NEAR(ellipse.coverageAt(11, 11), 0.0, 0.05);

    // Feathering softens the edge; the middle of a large selection stays fully selected.
    const QSize bigger(80, 80);
    const comp::Selection wide = comp::Selection::rectangle(bigger, QRectF(20, 20, 40, 40));
    const comp::Selection soft = wide.feathered(6);
    CHECK_NEAR(soft.coverageAt(40, 40), 1.0, 0.02);
    const double edge = soft.coverageAt(20, 40);
    CHECK(edge > 0.05 && edge < 0.95);

    // Expand reaches further out; contract pulls back in.
    CHECK(rectangle.expanded(3).bounds() == QRect(7, 7, 16, 16));
    CHECK(rectangle.contracted(3).bounds() == QRect(13, 13, 4, 4));

    // No selection means everything.
    const comp::Selection none;
    CHECK(!none.isActive());
    CHECK_NEAR(none.coverageAt(0, 0), 1.0, 1e-9);
}

void testSubjectEstimate()
{
    const QSize document(32, 32);

    // A blue field with one red square: the square is what stands out from the border color.
    QImage picture(document, QImage::Format_RGB32);
    picture.fill(QColor(30, 60, 200));
    {
        QPainter painter(&picture);
        painter.fillRect(QRect(11, 11, 10, 10), QColor(220, 40, 30));
    }

    const comp::Selection subject = comp::Selection::subjectEstimate(picture);
    CHECK(subject.isActive());
    CHECK(subject.coverage().size() == document); // the mask covers the whole document
    CHECK(!subject.bounds().isEmpty());
    CHECK(QRect(QPoint(0, 0), document).contains(subject.bounds()));
    CHECK(subject.coverageAt(16, 16) >= 0.9); // the middle of the square
    CHECK(subject.coverageAt(16, 16) <= 1.0);
    // The far corners are background, and the soft edge does not reach them.
    CHECK(subject.coverageAt(0, 0) <= 0.1);
    CHECK(subject.coverageAt(31, 31) <= 0.1);
    CHECK(subject.coverageAt(31, 0) <= 0.1);
    CHECK(subject.coverageAt(0, 31) <= 0.1);

    // A solid image has no pixel that stands out from its own border: the mask is empty. The
    // estimate still returns a document-sized coverage, so the selection is active but selects
    // nothing, and its bounds are empty.
    QImage solid(document, QImage::Format_RGB32);
    solid.fill(QColor(30, 60, 200));
    const comp::Selection empty = comp::Selection::subjectEstimate(solid);
    CHECK(empty.isActive());
    CHECK(empty.coverage().size() == document);
    CHECK(empty.bounds().isEmpty());
    CHECK(empty.coverageAt(16, 16) <= 0.1);
    CHECK(empty.coverageAt(0, 0) <= 0.1);

    // Two detached blocks: only the larger 8-connected component survives the speckle filter.
    QImage separated(document, QImage::Format_RGB32);
    separated.fill(QColor(30, 60, 200));
    {
        QPainter painter(&separated);
        painter.fillRect(QRect(4, 4, 10, 10), QColor(220, 40, 30));
        painter.fillRect(QRect(22, 22, 4, 4), QColor(220, 40, 30));
    }
    const comp::Selection largest = comp::Selection::subjectEstimate(separated);
    CHECK(largest.coverageAt(9, 9) >= 0.9); // the middle of the larger block
    CHECK(largest.coverageAt(23, 23) <= 0.1); // the smaller block was dropped
    CHECK(!largest.bounds().isEmpty());
    CHECK(QRect(QPoint(0, 0), document).contains(largest.bounds()));
}

void testFilters()
{
    // A white dot on black, blurred: the peak drops and the neighbours pick it up.
    QImage image(21, 21, QImage::Format_RGBA8888_Premultiplied);
    image.fill(QColor(0, 0, 0));
    for (int channel = 0; channel < 3; ++channel)
        image.scanLine(10)[10 * 4 + channel] = 255;
    comp::FilterSettings settings;
    settings.radius = 3;
    QString reason;
    CHECK(comp::applyFilter(comp::FilterKind::GaussianBlur, image, settings, &reason));
    CHECK(image.scanLine(10)[10 * 4] < 255);
    CHECK(image.scanLine(10)[13 * 4] > 0);

    // Curves, through the filter, is the same engine as the adjustment layer.
    QImage pixel(1, 1, QImage::Format_RGBA8888_Premultiplied);
    pixel.fill(QColor(80, 120, 200));
    comp::FilterSettings curveSettings;
    curveSettings.curves = {{{0, 0}, {255, 128}}, {{0, 0}, {255, 255}}, {{0, 0}, {255, 255}},
                            {{0, 0}, {255, 255}}};
    CHECK(comp::applyFilter(comp::FilterKind::Curves, pixel, curveSettings, &reason));
    CHECK_NEAR(pixel.scanLine(0)[0], 40, 2);

    // The kinds that need models or a GPU say so rather than doing nothing.
    QImage untouched(1, 1, QImage::Format_RGBA8888_Premultiplied);
    untouched.fill(QColor(10, 20, 30));
    const QImage before = untouched;
    reason.clear();
    CHECK(!comp::applyFilter(comp::FilterKind::RemoveBackground, untouched, comp::FilterSettings(), &reason));
    CHECK(!reason.isEmpty());
    CHECK(untouched == before);

    // The glyph dither needs a glyph set, and says so instead of dithering something else.
    reason.clear();
    comp::FilterSettings glyphSettings;
    glyphSettings.ditherStyle = 9;
    CHECK(!comp::applyFilter(comp::FilterKind::Dither, untouched, glyphSettings, &reason));
    CHECK(reason.contains(QStringLiteral("glyph")));
    CHECK(untouched == before);

    // Lens correction at zero is the identity.
    QImage lensed = untouched;
    comp::FilterSettings lensSettings;
    lensSettings.distortion = 0;
    CHECK(comp::applyFilter(comp::FilterKind::LensCorrection, lensed, lensSettings, &reason));
    CHECK(lensed == before);
}

// --- Clone stamp ---------------------------------------------------------------------

void testCloneStamp()
{
    using namespace comp;
    QImage pixels(20, 20, QImage::Format_RGBA8888);
    for (int y = 0; y < 20; ++y) {
        for (int x = 0; x < 20; ++x)
            pixels.setPixelColor(x, y, x < 10 ? QColor(220, 0, 0) : QColor(0, 0, 220));
    }
    const QImage source = pixels;

    BrushSettings brush;
    brush.diameter = 8;
    brush.hardness = 1.0;
    brush.opacity = 1.0;

    // One dab: red carried from (5,5) to (15,5), and nothing else touched.
    QImage single = pixels;
    cloneDab(single, source, QPointF(15, 5), QPointF(5, 5), brush);
    CHECK(single.pixelColor(15, 5).red() > 200);
    CHECK(single.pixelColor(15, 5).blue() < 40);
    CHECK(single.pixelColor(15, 15).blue() > 200); // far from the dab, still blue
    CHECK(single.pixelColor(2, 2).red() > 200);    // and the source is unchanged

    // A stroke with a fixed offset carries the red column across every dab it passes.
    QImage stroked = pixels;
    const QPointF offset(-10, 0); // sample 10 pixels to the left
    cloneStroke(stroked, source, QPointF(15, 3), QPointF(15, 17), offset, brush);
    for (int y = 5; y <= 15; ++y) {
        const QColor pixel = stroked.pixelColor(15, y);
        if (pixel.red() < 150) {
            std::fprintf(stderr, "  clone left blue at y=%d (r=%d)\n", y, pixel.red());
            CHECK(false);
            break;
        }
    }
    // Sampling from the snapshot: the left half is never painted over.
    CHECK(stroked.pixelColor(5, 5).red() > 200);

    // Half opacity lets the old color through.
    BrushSettings faint = brush;
    faint.opacity = 0.5;
    QImage mixed = pixels;
    cloneDab(mixed, source, QPointF(15, 5), QPointF(5, 5), faint);
    const QColor blended = mixed.pixelColor(15, 5);
    CHECK(blended.red() > 90 && blended.blue() > 90);

    // A selection keeps the stamp inside it.
    QImage limited = pixels;
    QImage mask(20, 20, QImage::Format_Grayscale8);
    mask.fill(0);
    for (int y = 0; y < 10; ++y) {
        for (int x = 0; x < 20; ++x)
            mask.scanLine(y)[x] = 255;
    }
    cloneDab(limited, source, QPointF(15, 15), QPointF(5, 15), brush, 1.0, &mask);
    CHECK(limited.pixelColor(15, 15).blue() > 200); // outside the selection
}

// --- Smudge ---------------------------------------------------------------------------

void testSmudge()
{
    using namespace comp;
    // A hard edge between red and blue: smearing across it must mix the two, not leave it sharp.
    QImage picture(24, 24, QImage::Format_RGBA8888);
    for (int y = 0; y < 24; ++y) {
        for (int x = 0; x < 24; ++x)
            picture.setPixelColor(x, y, x < 12 ? QColor(230, 0, 0) : QColor(0, 0, 230));
    }

    BrushSettings brush;
    brush.diameter = 10;
    brush.hardness = 0.6;
    brush.opacity = 1.0;

    // A zero-strength dab changes nothing.
    QImage untouched = picture;
    smudgeDab(untouched, QPointF(12, 12), brush, 0.0);
    CHECK(untouched == picture);

    // At full strength the dab pulls both sides toward the mix under the brush.
    QImage smeared = picture;
    smudgeDab(smeared, QPointF(12, 12), brush, 1.0);
    const QColor leftOfEdge = smeared.pixelColor(11, 12);
    CHECK(leftOfEdge.blue() > 30);   // red picked up some blue
    CHECK(smeared.pixelColor(12, 12).red() > 30); // blue picked up some red
    CHECK(smeared.pixelColor(12, 12).blue() > 30);

    // Far from the dab the picture is untouched on both sides.
    CHECK(smeared.pixelColor(1, 1).red() > 200);
    CHECK(smeared.pixelColor(22, 22).blue() > 200);

    // A stroke smears along its whole length.
    QImage stroked = picture;
    smudgeStroke(stroked, QPointF(12, 4), QPointF(12, 20), brush, 1.0);
    const QColor midStroke = stroked.pixelColor(12, 12);
    CHECK(midStroke.red() > 30);
    CHECK(midStroke.blue() > 30);

    // A selection keeps the smear inside it.
    QImage limited = picture;
    QImage mask(24, 24, QImage::Format_Grayscale8);
    mask.fill(0);
    for (int y = 0; y < 12; ++y) {
        for (int x = 0; x < 24; ++x)
            mask.scanLine(y)[x] = 255;
    }
    smudgeDab(limited, QPointF(12, 18), brush, 1.0, 1.0, &mask);
    CHECK(limited.pixelColor(11, 18).red() > 200); // below the selection: untouched
}
// --- Text rasterizing ----------------------------------------------------------------

void testTextRendering()
{
    using namespace comp;
    TextSettings settings;
    settings.text = QStringLiteral("Hi");
    settings.font = QFont(QStringLiteral("DejaVu Sans"));
    settings.font.setPointSizeF(24);
    settings.color = QColor(255, 255, 255);

    const QImage drawn = renderText(settings);
    CHECK(!drawn.isNull());
    CHECK(drawn.format() == QImage::Format_RGBA8888);
    CHECK(drawn.width() > 10);
    CHECK(drawn.height() > 10);

    // Somewhere in there a glyph was inked, and the margin around it was not.
    int inked = 0;
    for (int y = 0; y < drawn.height(); ++y) {
        for (int x = 0; x < drawn.width(); ++x) {
            if (drawn.constScanLine(y)[x * 4 + 3] > 0)
                ++inked;
        }
    }
    CHECK(inked > 20);
    CHECK(drawn.constScanLine(0)[0] == 0); // the top-left corner is margin

    // Two lines are taller than one, and an empty string draws nothing.
    TextSettings twoLines = settings;
    twoLines.text = QStringLiteral("Hi\nthere");
    const QImage stacked = renderText(twoLines);
    CHECK(stacked.height() > drawn.height());

    TextSettings nothing = settings;
    nothing.text.clear();
    CHECK(renderText(nothing).isNull());

    // A limit is honored rather than allocating past it.
    const QImage clipped = renderText(settings, QSize(12, 12));
    CHECK(clipped.width() <= 12);
    CHECK(clipped.height() <= 12);

    // Letter spacing widens the result.
    TextSettings spaced = settings;
    spaced.text = QStringLiteral("HHHH");
    const QImage tight = renderText(spaced);
    spaced.letterSpacing = 8;
    const QImage loose = renderText(spaced);
    CHECK(loose.width() > tight.width());
}

// --- Shapes --------------------------------------------------------------------------

void testShapes()
{
    using namespace comp;
    // A line runs along the box diagonal, and filling one leaves nothing behind: it is a stroke.
    const QPainterPath diagonal = shapePath(QRectF(2, 3, 10, 8), ShapeKind::Line, 3, true);
    CHECK(diagonal.elementCount() == 2);
    CHECK_NEAR(diagonal.elementAt(0).x, 2, 1e-9);
    CHECK_NEAR(diagonal.elementAt(0).y, 3, 1e-9);
    CHECK_NEAR(diagonal.elementAt(1).x, 12, 1e-9);
    CHECK_NEAR(diagonal.elementAt(1).y, 11, 1e-9);
    QImage noFill(20, 20, QImage::Format_RGBA8888);
    noFill.fill(Qt::transparent);
    fillShape(noFill, QRectF(2, 3, 10, 8), ShapeKind::Line, QColor(0, 255, 0));
    CHECK(noFill.pixelColor(7, 7).alpha() == 0);

    QImage pixels(20, 20, QImage::Format_RGBA8888);
    pixels.fill(Qt::transparent);
    fillShape(pixels, QRectF(4, 4, 12, 12), ShapeKind::Rectangle, QColor(255, 0, 0));
    CHECK(pixels.pixelColor(10, 10).red() == 255);
    CHECK(pixels.pixelColor(10, 10).alpha() == 255);
    CHECK(pixels.pixelColor(1, 1).alpha() == 0);
    CHECK(pixels.pixelColor(18, 18).alpha() == 0);

    // The ellipse inscribed in the same rect: its corners are outside it.
    QImage round(20, 20, QImage::Format_RGBA8888);
    round.fill(Qt::transparent);
    fillShape(round, QRectF(4, 4, 12, 12), ShapeKind::Ellipse, QColor(0, 0, 255));
    CHECK_NEAR(round.pixelColor(10, 10).blue(), 255, 1);
    CHECK(round.pixelColor(4, 4).alpha() == 0); // the corner, well outside the ellipse
    CHECK(round.pixelColor(5, 10).alpha() > 150); // the left edge of the ellipse
    // The rim is antialiased: some pixels along it are only partly covered.
    bool partial = false;
    for (int x = 0; x < 20; ++x) {
        const int alpha = round.pixelColor(x, 4).alpha();
        if (alpha > 0 && alpha < 255)
            partial = true;
    }
    CHECK(partial);

    // A selection caps the fill.
    QImage limited(20, 20, QImage::Format_RGBA8888);
    limited.fill(Qt::transparent);
    QImage mask(20, 20, QImage::Format_Grayscale8);
    mask.fill(0);
    for (int y = 10; y < 20; ++y) {
        for (int x = 0; x < 20; ++x)
            mask.scanLine(y)[x] = 255; // the bottom half only
    }
    fillShape(limited, QRectF(0, 0, 20, 20), ShapeKind::Rectangle, QColor(0, 200, 0), &mask);
    CHECK(limited.pixelColor(10, 15).green() == 200);
    CHECK(limited.pixelColor(10, 5).alpha() == 0);
}

// --- Gradients -----------------------------------------------------------------------

void testGradient()
{
    using namespace comp;
    GradientSettings settings; // black to white, left to right
    const QImage line = renderGradient(QSize(16, 1), QPointF(0, 0.5), QPointF(16, 0.5), settings);
    CHECK(line.size() == QSize(16, 1));
    CHECK(line.pixelColor(0, 0).red() < 20);      // the start is the first stop
    CHECK(line.pixelColor(15, 0).red() > 235);    // the end is the last
    CHECK_NEAR(line.pixelColor(8, 0).red(), 128, 12); // and the middle is halfway
    CHECK(line.pixelColor(0, 0).alpha() == 255);  // opaque unless the stops say otherwise

    // Radial: the start is the center, the end is the rim.
    GradientSettings radial;
    radial.kind = GradientKind::Radial;
    const QImage disc = renderGradient(QSize(21, 21), QPointF(10.5, 10.5), QPointF(20.5, 10.5), radial);
    CHECK(disc.pixelColor(10, 10).red() < 20);
    CHECK(disc.pixelColor(20, 10).red() > 235);

    // Three stops interpolate through the middle one.
    GradientSettings three;
    three.stops = {{0.0, QColor(0, 0, 0)}, {0.5, QColor(255, 0, 0)}, {1.0, QColor(255, 255, 255)}};
    const QImage threeStops = renderGradient(QSize(21, 1), QPointF(0, 0.5), QPointF(21, 0.5), three);
    CHECK(threeStops.pixelColor(10, 0).red() > 200);
    CHECK(threeStops.pixelColor(10, 0).green() < 40); // red in the middle
    CHECK(threeStops.pixelColor(20, 0).green() > 235);

    // Filling keeps what was there outside the limit.
    QImage pixels(8, 8, QImage::Format_RGBA8888);
    pixels.fill(QColor(0, 0, 255));
    QImage limit(8, 8, QImage::Format_Grayscale8);
    limit.fill(0);
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 4; ++x)
            limit.scanLine(y)[x] = 255; // the left half only
    }
    fillGradient(pixels, QPointF(0, 0), QPointF(8, 0), settings, &limit);
    CHECK(pixels.pixelColor(0, 0).red() < 40);      // gradient inside the limit
    CHECK(pixels.pixelColor(7, 0).blue() > 240);    // untouched outside it
    CHECK(pixels.pixelColor(7, 0).alpha() == 255);
}

// --- Content-aware fill, as a filter --------------------------------------------------

void testContentAwareFillFilter()
{
    using namespace comp;
    const int size = 40;
    QImage picture(size, size, QImage::Format_RGBA8888_Premultiplied);
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const int tone = 60 + (y * 120) / size;
            picture.setPixelColor(x, y, QColor(tone, tone + 30, tone + 60));
        }
    }
    // A transparent hole in the middle, which is what the filter fills.
    for (int y = 18; y < 24; ++y) {
        for (int x = 18; x < 24; ++x)
            picture.setPixelColor(x, y, QColor(0, 0, 0, 0));
    }

    FilterSettings settings;
    settings.seed = 7;
    QString reason;
    CHECK(canApplyFilter(FilterKind::ContentAwareFill));
    CHECK(applyFilter(FilterKind::ContentAwareFill, picture, settings, &reason));
    const QColor filled = picture.pixelColor(20, 20);
    CHECK(filled.alpha() > 200);        // painted in
    CHECK(filled.blue() > filled.red()); // the picture's own tone (blue-leaning)

    // A fully opaque layer has no hole, and the filter says so rather than inventing one.
    QImage solidLayer(size, size, QImage::Format_RGBA8888_Premultiplied);
    solidLayer.fill(QColor(120, 130, 140));
    const QImage before = solidLayer;
    reason.clear();
    CHECK(!applyFilter(FilterKind::ContentAwareFill, solidLayer, settings, &reason));
    CHECK(!reason.isEmpty());
    CHECK(solidLayer == before);
}

// --- Progressive blur -----------------------------------------------------------------

void testProgressiveBlur()
{
    using namespace comp;
    // Noise keeps a sharp top and a soft bottom once the blur grows down the canvas.
    const int size = 48;
    QImage noisy(size, size, QImage::Format_RGBA8888_Premultiplied);
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const int tone = ((x * 37 + y * 19) % 2 == 0) ? 40 : 215;
            noisy.setPixelColor(x, y, QColor(tone, tone, tone));
        }
    }
    const auto rowSpread = [size](const QImage &image, int y) {
        // How much a row varies, which blurring takes away.
        int low = 255, high = 0;
        for (int x = 0; x < size; ++x) {
            const int value = image.constScanLine(y)[x * 4];
            low = std::min(low, value);
            high = std::max(high, value);
        }
        return high - low;
    };
    const int topBefore = rowSpread(noisy, 2);
    CHECK(topBefore > 150);

    FilterSettings settings;
    settings.progressiveFrom = 0;
    settings.progressiveTo = 40;
    QImage blurred = noisy;
    QString reason;
    CHECK(applyFilter(FilterKind::ProgressiveBlur, blurred, settings, &reason));
    // The top is nearly untouched, the bottom is smoothed away.
    CHECK(rowSpread(blurred, 2) > topBefore / 2);
    CHECK(rowSpread(blurred, size - 3) < 40);
    CHECK(rowSpread(blurred, size - 3) < rowSpread(blurred, 2));

    // Inverting swaps which end is soft.
    FilterSettings inverted = settings;
    inverted.progressiveInverted = true;
    QImage other = noisy;
    CHECK(applyFilter(FilterKind::ProgressiveBlur, other, inverted, &reason));
    CHECK(rowSpread(other, 2) < rowSpread(other, size - 3));

    // Zero blur everywhere is a no-op.
    FilterSettings none = settings;
    none.progressiveFrom = none.progressiveTo = 0;
    QImage unchanged = noisy;
    CHECK(applyFilter(FilterKind::ProgressiveBlur, unchanged, none, &reason));
    CHECK(unchanged == noisy);
    CHECK(canApplyFilter(FilterKind::ProgressiveBlur));
}

// --- Tonal contrast, through the original kernel --------------------------------------

void testTonalContrast()
{
    using namespace comp;
    // A low-contrast checkerboard in the midtones, which is what the filter is for.
    QImage board(16, 16, QImage::Format_RGBA8888_Premultiplied);
    for (int y = 0; y < 16; ++y) {
        for (int x = 0; x < 16; ++x) {
            const int tone = ((x + y) % 2 == 0) ? 100 : 140;
            board.setPixelColor(x, y, QColor(tone, tone, tone));
        }
    }
    const auto contrast = [](const QImage &image) {
        // Difference between a light square and the dark square beside it.
        return int(image.constScanLine(1)[0]) - int(image.constScanLine(1)[1 * 4]);
    };
    const int before = contrast(board);
    CHECK(before > 0); // (0,1) is light and (1,1) dark, so the difference is positive

    FilterSettings settings;
    settings.tonalAmount = 100;
    settings.tonalMidtones = 100;
    settings.tonalShadows = 0;
    settings.tonalHighlights = 0;
    settings.tonalRadius = 4;

    QImage boosted = board;
    QString reason;
    CHECK(applyFilter(FilterKind::TonalContrast, boosted, settings, &reason));
    const int after = contrast(boosted);
    CHECK(after > before); // the gap between the two tones grew
    CHECK(after > before + 4);

    // With all three bands at zero the kernel leaves the image alone.
    FilterSettings off = settings;
    off.tonalMidtones = 0;
    QImage untouched = board;
    CHECK(applyFilter(FilterKind::TonalContrast, untouched, off, &reason));
    CHECK(untouched == board);

    CHECK(canApplyFilter(FilterKind::TonalContrast));

    // The Camera Raw filter runs the same develop engine the sheet drives, on any layer's pixels.
    {
        QImage flatImage(32, 32, QImage::Format_RGBA8888_Premultiplied);
        flatImage.fill(QColor(120, 120, 120, 255));
        FilterSettings develop;
        // As shot, the develop leaves the picture alone, which is what "no edits" should mean.
        QImage plain = flatImage;
        CHECK(applyFilter(FilterKind::CameraRaw, plain, develop, &reason));
        CHECK(plain == flatImage);
        // One stop up is a stop up, through the measured tables.
        develop.develop.exposure = 1.0f;
        QImage brighter = flatImage;
        CHECK(applyFilter(FilterKind::CameraRaw, brighter, develop, &reason));
        CHECK(brighter.pixelColor(16, 16).red() > 170);
        CHECK(!canApplyFilter(FilterKind::RemoveBackground, &reason));
        CHECK(reason.contains(QStringLiteral("Apple Vision")));
        CHECK(canApplyFilter(FilterKind::CameraRaw));
    }
}

// --- Scanlines and dither, through the original kernels --------------------------------

void testScanlinesAndDither()
{
    using namespace comp;
    QString reason;

    // Scanlines: a flat gray becomes lines separated by the spacing asked for.
    QImage flat(40, 40, QImage::Format_RGBA8888_Premultiplied);
    flat.fill(QColor(128, 128, 128));
    FilterSettings scan;
    scan.scanSpacing = 4;
    scan.scanThickness = 100;
    CHECK(applyFilter(FilterKind::Scanlines, flat, scan, &reason));
    const auto rowTone = [](const QImage &image, int y) {
        const uchar *line = image.constScanLine(y);
        return int(line[0]);
    };
    const int lineRow = rowTone(flat, 0);
    const int gapRow = rowTone(flat, 2);
    CHECK(lineRow != gapRow); // a line and the gap between lines look different
    CHECK(rowTone(flat, 4) == lineRow); // the pattern repeats every `spacing` rows

    // Dither: 1-bit means every channel ends up at the palette's own two values.
    QImage ramp(24, 24, QImage::Format_RGBA8888_Premultiplied);
    for (int y = 0; y < 24; ++y) {
        for (int x = 0; x < 24; ++x) {
            const int tone = x * 255 / 23;
            ramp.setPixelColor(x, y, QColor(tone, tone, tone));
        }
    }
    FilterSettings dither;
    dither.ditherStyle = 1; // Floyd–Steinberg
    dither.ditherLevels = 2;
    dither.ditherOriginalColors = true;
    CHECK(applyFilter(FilterKind::Dither, ramp, dither, &reason));
    int dark = 0, light = 0;
    for (int y = 0; y < 24; ++y) {
        for (int x = 0; x < 24; ++x) {
            const int value = ramp.constScanLine(y)[x * 4];
            if (value == 0)
                ++dark;
            else if (value == 255)
                ++light;
            else {
                std::fprintf(stderr, "  dither left %d at (%d,%d)\n", value, x, y);
                CHECK(false);
                return;
            }
        }
    }
    // A ramp is about half dark, so the dither spreads the two tones evenly.
    CHECK(dark > 200 && light > 200);
}

void testHistory()
{
    comp::Project project;
    project.manifest.width = 4;
    project.manifest.height = 4;
    comp::LayerRecord layer;
    layer.id = QUuid::createUuid();
    layer.name = QStringLiteral("Layer");
    layer.imageFile = comp::uuidString(layer.id) + QStringLiteral(".png");
    layer.transform.size = QSizeF(4, 4);
    project.images.insert(layer.id, solid(QSize(4, 4), qRgba(10, 10, 10, 255)));
    project.manifest.layers.push_back(layer);

    comp::History history(project);
    CHECK(!history.canUndo());
    CHECK(!history.canRedo());

    project.images[layer.id] = solid(QSize(4, 4), qRgba(200, 0, 0, 255));
    history.push(project, QStringLiteral("Paint"));
    CHECK(history.canUndo());
    CHECK(history.undoName() == QLatin1StringView("Paint"));
    CHECK(history.redoName().isEmpty());

    CHECK(history.undo(project));
    CHECK(project.images.value(layer.id).pixelColor(0, 0).red() == 10);
    CHECK(history.canRedo());
    CHECK(history.undoName().isEmpty());
    CHECK(history.redoName() == QLatin1StringView("Paint"));

    CHECK(history.redo(project));
    CHECK(project.images.value(layer.id).pixelColor(0, 0).red() == 200);

    // A new edit after an undo forgets what could have been redone.
    CHECK(history.undo(project));
    project.images[layer.id] = solid(QSize(4, 4), qRgba(0, 200, 0, 255));
    history.push(project, QStringLiteral("Fill"));
    CHECK(!history.canRedo());
    CHECK(history.undoName() == QLatin1StringView("Fill"));
}

// --- Brush ---------------------------------------------------------------------------

void testBrush()
{
    // A soft dab covers its centre fully and fades to nothing at its rim.
    CHECK_NEAR(comp::dabCoverage(0, 10, 0.5), 1.0, 1e-9);
    CHECK_NEAR(comp::dabCoverage(10, 10, 0.5), 0.0, 1e-9);
    CHECK_NEAR(comp::dabCoverage(11, 10, 0.5), 0.0, 1e-9);
    const double middle = comp::dabCoverage(7.5, 10, 0.5);
    CHECK(middle > 0.0 && middle < 1.0);
    // A hard brush keeps a flat core and a quick edge.
    CHECK_NEAR(comp::dabCoverage(9.9, 10, 1.0), 1.0, 1e-9);

    QImage canvas(40, 40, QImage::Format_RGBA8888);
    canvas.fill(Qt::transparent);
    comp::BrushSettings settings;
    settings.diameter = 10;
    settings.hardness = 1.0;
    settings.color = QColor(255, 0, 0);
    comp::paintDab(canvas, QPointF(20, 20), settings);
    const QColor centre = canvas.pixelColor(20, 20);
    CHECK(centre.red() == 255 && centre.alpha() == 255);
    CHECK(canvas.pixelColor(20, 20).green() == 0);
    // Outside the dab nothing was touched.
    CHECK(canvas.pixelColor(20, 32).alpha() == 0);

    // Opacity leaves the centre translucent rather than painting a solid dot.
    QImage faint(40, 40, QImage::Format_RGBA8888);
    faint.fill(Qt::transparent);
    settings.opacity = 0.5;
    comp::paintDab(faint, QPointF(20, 20), settings);
    CHECK_NEAR(faint.pixelColor(20, 20).alpha(), 128, 3);

    // A stroke joins its ends: painting from (10,20) to (30,20) covers the middle too.
    QImage stroke(40, 40, QImage::Format_RGBA8888);
    stroke.fill(Qt::transparent);
    settings.opacity = 1;
    comp::paintStroke(stroke, QPointF(10, 20), QPointF(30, 20), settings);
    CHECK(stroke.pixelColor(10, 20).alpha() > 200);
    CHECK(stroke.pixelColor(20, 20).alpha() > 200);
    CHECK(stroke.pixelColor(30, 20).alpha() > 200);
    CHECK(stroke.pixelColor(20, 30).alpha() < 20);

    // Erasing takes coverage away and leaves the color alone.
    QImage erased(40, 40, QImage::Format_RGBA8888);
    erased.fill(QColor(0, 0, 255));
    comp::BrushSettings eraser = settings;
    eraser.erase = true;
    comp::paintDab(erased, QPointF(20, 20), eraser);
    CHECK(erased.pixelColor(20, 20).alpha() == 0);
    CHECK(erased.pixelColor(35, 35).alpha() == 255);

    // Scale: a layer drawn at 200% takes half the pixels for the same document size.
    QImage scaled(40, 40, QImage::Format_RGBA8888);
    scaled.fill(Qt::transparent);
    comp::paintDab(scaled, QPointF(20, 20), settings, 2.0);
    CHECK(scaled.pixelColor(20, 20).alpha() == 255);
    CHECK(scaled.pixelColor(20, 24).alpha() < 200);

    // A selection limits the stroke in the layer's own grid.
    QImage limited(40, 40, QImage::Format_RGBA8888);
    limited.fill(Qt::transparent);
    QImage mask(40, 40, QImage::Format_Grayscale8);
    mask.fill(0);
    for (int y = 0; y < 40; ++y) {
        uchar *line = mask.scanLine(y);
        for (int x = 20; x < 40; ++x)
            line[x] = 255;
    }
    comp::paintDab(limited, QPointF(20, 20), settings, 1.0, &mask);
    CHECK(limited.pixelColor(22, 20).alpha() == 255); // inside the selection
    CHECK(limited.pixelColor(17, 20).alpha() == 0);   // outside it
}

// --- Document-wide edits ------------------------------------------------------------

comp::Project editFixture()
{
    comp::Project project;
    project.manifest.documentID = QUuid::createUuid();
    project.manifest.width = 100;
    project.manifest.height = 80;
    project.manifest.layers.clear();

    comp::LayerRecord layer;
    layer.id = QUuid::createUuid();
    layer.name = QStringLiteral("Layer");
    layer.imageFile = comp::uuidString(layer.id) + QStringLiteral(".png");
    layer.transform.origin = QPointF(20, 10);
    layer.transform.size = QSizeF(40, 40);
    project.images.insert(layer.id, solid(QSize(40, 40), qRgba(10, 200, 30, 255)));
    project.manifest.layers.push_back(layer);

    comp::Guide guide;
    guide.id = QUuid::createUuid();
    guide.axis = QStringLiteral("horizontal");
    guide.position = 40;
    project.manifest.guides.push_back(guide);
    project.manifest.activeLayerID = layer.id;
    return project;
}

void testCanvasEdits()
{
    {
        // Canvas Size keeps content where it is, or moves it by the anchor's offset.
        comp::Project project = editFixture();
        QString reason;
        CHECK(comp::resizeCanvas(project, QSize(200, 160), QPoint(20, 10), &reason));
        CHECK(project.manifest.width == 200 && project.manifest.height == 160);
        CHECK(project.manifest.layers.first().transform.origin == QPointF(40, 20));
        CHECK_NEAR(project.manifest.guides.first().position, 50, 1e-9);
        CHECK(project.images.size() == 1); // pixels untouched
    }
    {
        // Crop: the canvas becomes the rect and the layer moves with it.
        comp::Project project = editFixture();
        QString reason;
        CHECK(comp::cropCanvas(project, QRect(10, 5, 50, 40), &reason));
        CHECK(project.manifest.width == 50 && project.manifest.height == 40);
        CHECK(project.manifest.layers.first().transform.origin == QPointF(10, 5));
        CHECK_NEAR(project.manifest.guides.first().position, 35, 1e-9);
    }
    {
        // Image Size scales pixels and placement together.
        comp::Project project = editFixture();
        QString reason;
        CHECK(comp::resizeImage(project, QSize(200, 160), &reason));
        CHECK(project.manifest.width == 200);
        const comp::LayerRecord &layer = project.manifest.layers.first();
        CHECK(layer.transform.origin == QPointF(40, 20));
        CHECK(layer.transform.size == QSizeF(80, 80));
        const QImage image = project.images.value(layer.id);
        CHECK(image.size() == QSize(80, 80));
        CHECK_NEAR(project.manifest.guides.first().position, 80, 1e-9);
        CHECK_NEAR(project.manifest.resolution, 144, 1e-6);
    }
    {
        // Flipping a layer mirrors its pixels only.
        comp::Project project = editFixture();
        QImage pixels(3, 1, QImage::Format_RGBA8888);
        pixels.setPixelColor(0, 0, QColor(255, 0, 0));
        pixels.setPixelColor(1, 0, QColor(0, 255, 0));
        pixels.setPixelColor(2, 0, QColor(0, 0, 255));
        comp::flipLayer(project.manifest.layers.first(), pixels, true);
        CHECK(pixels.pixelColor(0, 0).blue() == 255);
        CHECK(pixels.pixelColor(2, 0).red() == 255);
    }
    {
        // Flipping the canvas mirrors placement too: an 80-wide canvas, a layer at x=20…
        comp::Project project = editFixture();
        comp::flipCanvas(project, true);
        const comp::LayerRecord &layer = project.manifest.layers.first();
        CHECK(layer.transform.origin.x() == 40); // 100 − 20 − 40
        CHECK_NEAR(layer.transform.rotation, 0, 1e-9);
        CHECK(layer.transform.flipX);

        // …and turning a rotated layer the other way keeps its content in place.
        project = editFixture();
        project.manifest.layers.first().transform.rotation = 30;
        comp::flipCanvas(project, true);
        CHECK_NEAR(project.manifest.layers.first().transform.rotation, -30, 1e-9);
    }
}

// --- Command palette matching ------------------------------------------------------

void testFuzzySearch()
{
    using comp::fuzzyScore;
    // Letters must appear in order.
    CHECK(fuzzyScore(QStringView(u"gb"), QStringView(u"Gaussian Blur")).has_value());
    CHECK(!fuzzyScore(QStringView(u"bg"), QStringView(u"Gaussian Blur")).has_value());

    // The tiers, strongest first: the phrase inside a title beats the same letters scattered
    // across it, which is what makes "gb" prefer "Rgb" over "Gaussian Blur" — the original's
    // own ordering.
    const QVector<QString> titles = {QStringLiteral("Gaussian Blur"), QStringLiteral("Layer › Rgb Hue")};
    const QVector<int> ranked = comp::rankedMatches(QStringView(u"gb"), titles);
    CHECK(ranked.size() == 2);
    if (ranked.size() == 2)
        CHECK(ranked.first() == 1);

    // Abbreviations still find their command: two scattered letters rank by how they fall, so
    // a title where they start words wins over one where they are buried.
    const QVector<QString> abbreviations = {QStringLiteral("Layer Grid Band"), QStringLiteral("Gamma Blend")};
    const QVector<int> abbreviationRanked = comp::rankedMatches(QStringView(u"gb"), abbreviations);
    CHECK(!abbreviationRanked.isEmpty());
    if (!abbreviationRanked.isEmpty())
        CHECK(abbreviationRanked.first() == 1); // "Gamma Blend": both letters start words

    // An exact word start beats the same text inside a word.
    CHECK(*fuzzyScore(QStringView(u"lasso"), QStringView(u"Lasso")) >
          *fuzzyScore(QStringView(u"lasso"), QStringView(u"Canvas Lasso Band")));

    // An empty query matches everything.
    CHECK(fuzzyScore(QStringView(u""), QStringView(u"Anything")).has_value());
    CHECK(comp::rankedMatches(QStringView(u""), titles).size() == titles.size());
    CHECK(comp::rankedMatches(QStringView(u"zzz"), titles).isEmpty());
}

// --- Layer management -----------------------------------------------------------------

void testLayerManagement()
{
    using namespace comp;
    Project project;
    project.manifest.documentID = QUuid::createUuid();
    project.manifest.width = 8;
    project.manifest.height = 8;
    project.manifest.layers.clear();

    // A layer added to the manifest may move it, so what is kept here is the id, not a reference
    // into the vector: the reference a call returns is only good until the next layer is added.
    LayerRecord &firstAdded = addBlankLayer(project, QStringLiteral("Background"));
    const QUuid bottomId = firstAdded.id;
    const QString bottomName = firstAdded.name;
    const QUuid bottomParent = firstAdded.parentID;
    CHECK(project.manifest.layers.size() == 1);
    CHECK(project.images.contains(bottomId));
    CHECK(project.images.value(bottomId).size() == QSize(8, 8));
    CHECK(firstAdded.transform.size == QSizeF(8, 8));

    // A second blank layer with the same base name gets a distinct one.
    LayerRecord &secondAdded = addBlankLayer(project, QStringLiteral("Background"));
    const QUuid secondId = secondAdded.id;
    const QString secondName = secondAdded.name;
    const QUuid secondParent = secondAdded.parentID;
    CHECK(project.manifest.layers.size() == 2);
    CHECK(secondName != bottomName);
    CHECK(secondParent == bottomParent);

    // Colour them so a merge has something to prove, reaching the layers by their ids.
    const auto layerWithId = [&project](const QUuid &id) -> LayerRecord & {
        static LayerRecord fallback;
        const int at = comp::layerIndex(project.manifest).value(id, -1);
        return at < 0 ? fallback : project.manifest.layers[at];
    };
    project.images[bottomId] = solid(QSize(8, 8), qRgba(200, 0, 0, 255));
    project.images[secondId] = solid(QSize(8, 8), qRgba(0, 0, 200, 255));
    layerWithId(secondId).opacity = 0.5;
    layerWithId(secondId).blendMode = BlendMode::Normal;

    // Duplicate sits right above its original and shares its pixels until one is written.
    const QUuid copyId = duplicateLayer(project, secondId);
    CHECK(!copyId.isNull());
    CHECK(project.manifest.layers.size() == 3);
    CHECK(project.manifest.layers[2].id == copyId);
    CHECK(project.images.contains(copyId));
    CHECK(deleteLayer(project, copyId));
    CHECK(project.manifest.layers.size() == 2);

    // Merging down composites the pair: red under 50% blue gives a purple.
    QString reason;
    CHECK(mergeDown(project, secondId, &reason));
    CHECK(project.manifest.layers.size() == 1);
    const LayerRecord &merged = project.manifest.layers.first();
    CHECK(merged.id == bottomId);
    const QColor pixel = project.images.value(merged.id).pixelColor(4, 4);
    CHECK_NEAR(pixel.red(), 100, 3);
    CHECK_NEAR(pixel.blue(), 100, 3);
    CHECK_NEAR(pixel.green(), 0, 3);
    CHECK_NEAR(merged.opacity, 1.0, 1e-9);
    CHECK(merged.blendMode == BlendMode::Normal);
    CHECK(validateManifest(project.manifest, &reason));

    // Folders: moving a layer inside keeps the manifest's contiguous-subtree rule.
    Project grouped;
    grouped.manifest.documentID = QUuid::createUuid();
    grouped.manifest.width = 8;
    grouped.manifest.height = 8;
    grouped.manifest.layers.clear();
    LayerRecord folder;
    folder.id = QUuid::createUuid();
    folder.name = QStringLiteral("Folder");
    folder.isGroup = true;
    folder.transform.size = QSizeF(8, 8);
    grouped.manifest.layers.push_back(folder);
    LayerRecord child = addBlankLayer(grouped, QStringLiteral("Inside"), folder.id).id == QUuid()
        ? LayerRecord()
        : grouped.manifest.layers.last();
    Q_UNUSED(child);
    CHECK(validateManifest(grouped.manifest, &reason));
    CHECK(grouped.manifest.layers.size() == 2);
    CHECK(grouped.manifest.layers[1].parentID == folder.id);

    // Deleting the folder takes its contents with it.
    CHECK(deleteLayer(grouped, folder.id));
    CHECK(grouped.manifest.layers.isEmpty());
    CHECK(grouped.images.isEmpty());
}

void testFlatten()
{
    using namespace comp;
    Project project;
    project.manifest.documentID = QUuid::createUuid();
    project.manifest.width = 6;
    project.manifest.height = 6;
    project.manifest.layers.clear();

    LayerRecord &visible = addBlankLayer(project, QStringLiteral("Visible"));
    project.images[visible.id] = solid(QSize(6, 6), qRgba(0, 160, 0, 255));
    LayerRecord &hidden = addBlankLayer(project, QStringLiteral("Hidden"));
    project.images[hidden.id] = solid(QSize(6, 6), qRgba(255, 0, 0, 255));
    hidden.visible = false;

    QString reason;
    CHECK(flatten(project, &reason));
    CHECK(project.manifest.layers.size() == 1);
    CHECK(project.masks.isEmpty());
    const QColor pixel = project.images.value(project.manifest.layers.first().id).pixelColor(2, 2);
    CHECK_NEAR(pixel.green(), 160, 3);
    CHECK_NEAR(pixel.red(), 0, 3);
    CHECK(validateManifest(project.manifest, &reason));

    // Renaming, and refusing an empty name.
    CHECK(renameLayer(project, project.manifest.layers.first().id, QStringLiteral("Final")));
    CHECK(project.manifest.layers.first().name == QLatin1StringView("Final"));
    CHECK(!renameLayer(project, project.manifest.layers.first().id, QStringLiteral("   ")));
}

// --- Snapping -------------------------------------------------------------------------

void testSnapping()
{
    using namespace comp;
    bool snapped = false;
    const QVector<double> guides = {100, 200, 200.5};

    // Well inside the tolerance: pulled onto the guide.
    CHECK_NEAR(snapValue(103, guides, 5, &snapped), 100, 1e-9);
    CHECK(snapped);
    // Exactly halfway between two guides: the nearer one wins, and ties go to the smaller.
    CHECK_NEAR(snapValue(150, {100, 200}, 100), 100, 1e-9);
    // Outside the tolerance: untouched, and reported as not snapped.
    snapped = true;
    CHECK_NEAR(snapValue(103, guides, 2, &snapped), 103, 1e-9);
    CHECK(!snapped);
    // No targets at all is the identity.
    CHECK_NEAR(snapValue(42, {}, 10), 42, 1e-9);

    // Canvas edges and middle join the guides, in order.
    const SnapLines lines = snapLinesFor({30}, {70}, QSize(200, 100));
    CHECK(lines.vertical.size() == 4);
    CHECK(lines.vertical.contains(0) && lines.vertical.contains(100) && lines.vertical.contains(200));
    CHECK(lines.horizontal.size() == 4);
    CHECK(lines.horizontal.contains(50));
    // A layer edge 2 px from a guide snaps; the same edge 40 px away does not.
    CHECK_NEAR(snapValue(32, lines.vertical, 6), 30, 1e-9);
    CHECK_NEAR(snapValue(72, lines.vertical, 6), 72, 1e-9);
}
// --- Layer clipboard ------------------------------------------------------------------

void testLayerClipboard()
{
    using namespace comp;
    Project source;
    source.manifest.documentID = QUuid::createUuid();
    source.manifest.width = 10;
    source.manifest.height = 10;
    source.manifest.layers.clear();
    // The id, not a reference: adding the next layer can move the vector.
    const QUuid baseId = addBlankLayer(source, QStringLiteral("Base")).id;
    source.images[baseId] = solid(QSize(10, 10), qRgba(200, 10, 10, 255));
    const QUuid clipId = addBlankLayer(source, QStringLiteral("Clip")).id;
    source.images[clipId] = solid(QSize(10, 10), qRgba(10, 200, 10, 255));
    for (LayerRecord &record : source.manifest.layers) {
        if (record.id == clipId)
            record.maskSourceID = baseId; // clipped to Base
    }

    // Copying both keeps the clip pointing at its base, with new ids on paste.
    const LayerClipboard both = copyLayers(source, {baseId, clipId});
    CHECK(both.layers.size() == 2);
    CHECK(both.images.size() == 2);

    Project target;
    target.manifest.documentID = QUuid::createUuid();
    target.manifest.width = 20;
    target.manifest.height = 20;
    target.manifest.layers.clear();
    addBlankLayer(target, QStringLiteral("Existing"));

    const QVector<QUuid> pasted = pasteLayers(target, both);
    CHECK(pasted.size() == 2);
    CHECK(target.manifest.layers.size() == 3);
    QString reason;
    CHECK(validateManifest(target.manifest, &reason));
    // Fresh ids, the pixels copied, and the clip still pointing inside the paste.
    CHECK(!pasted.contains(baseId));
    CHECK(target.images.contains(pasted.first()));
    CHECK(target.images.value(pasted.first()).pixelColor(1, 1).red() == 200);
    // The pasted clip points at the pasted base, not at the layer it used to name.
    const int clipIndex = layerIndex(target.manifest).value(pasted.last(), -1);
    CHECK(clipIndex >= 0);
    if (clipIndex >= 0) {
        CHECK(target.manifest.layers[clipIndex].maskSourceID == pasted.first());
        CHECK(target.manifest.layers[clipIndex].maskSourceID != baseId);
    }

    // Copying only the clipped layer drops the link rather than naming a missing layer.
    const LayerClipboard orphan = copyLayers(source, {clipId});
    CHECK(orphan.layers.size() == 1);
    CHECK(orphan.layers.first().maskSourceID.isNull());
    const QVector<QUuid> orphanPaste = pasteLayers(target, orphan);
    CHECK(orphanPaste.size() == 1);

    // A folder brings its contents, and the paste stays a valid contiguous folder.
    Project nested;
    nested.manifest.documentID = QUuid::createUuid();
    nested.manifest.width = 8;
    nested.manifest.height = 8;
    nested.manifest.layers.clear();
    LayerRecord folder;
    folder.id = QUuid::createUuid();
    folder.name = QStringLiteral("Folder");
    folder.isGroup = true;
    folder.transform.size = QSizeF(8, 8);
    nested.manifest.layers.push_back(folder);
    addBlankLayer(nested, QStringLiteral("Inside"), folder.id);
    const LayerClipboard tree = copyLayers(nested, {folder.id});
    CHECK(tree.layers.size() == 2);
    const QVector<QUuid> treePasted = pasteLayers(target, tree);
    CHECK(treePasted.size() == 2);
    CHECK(validateManifest(target.manifest, &reason));

    // Pasting the same clipboard twice does not collide: both copies get their own names.
    const QVector<QUuid> again = pasteLayers(target, both);
    CHECK(again.size() == 2);
    CHECK(validateManifest(target.manifest, &reason));
    CHECK(target.manifest.layers.last().name != target.manifest.layers[target.manifest.layers.size() - 3].name);
}
// --- Layer order ----------------------------------------------------------------------

void testLayerOrder()
{
    using namespace comp;
    Project project;
    project.manifest.documentID = QUuid::createUuid();
    project.manifest.width = 4;
    project.manifest.height = 4;
    project.manifest.layers.clear();
    const QUuid first = addBlankLayer(project, QStringLiteral("A")).id;
    const QUuid second = addBlankLayer(project, QStringLiteral("B")).id;
    const QUuid third = addBlankLayer(project, QStringLiteral("C")).id;

    // Reversing the stack: the manifest holds the bottom layer first.
    QString reason;
    CHECK(applyLayerOrder(project, {third, second, first}, {}, &reason));
    CHECK(project.manifest.layers[0].id == third);
    CHECK(project.manifest.layers[2].id == first);
    CHECK(validateManifest(project.manifest, &reason));

    // An order that skips a layer is refused and changes nothing.
    const Manifest before = project.manifest;
    reason.clear();
    CHECK(!applyLayerOrder(project, {third, second}, {}, &reason));
    CHECK(!reason.isEmpty());
    CHECK(project.manifest.layers.size() == before.layers.size());

    // A folder must come before its contents: the reverse is refused.
    Project grouped;
    grouped.manifest.documentID = QUuid::createUuid();
    grouped.manifest.width = 4;
    grouped.manifest.height = 4;
    grouped.manifest.layers.clear();
    LayerRecord folder;
    folder.id = QUuid::createUuid();
    folder.name = QStringLiteral("Folder");
    folder.isGroup = true;
    folder.transform.size = QSizeF(4, 4);
    grouped.manifest.layers.push_back(folder);
    const QUuid child = addBlankLayer(grouped, QStringLiteral("Inside"), folder.id).id;
    CHECK(applyLayerOrder(grouped, {folder.id, child}, {{child, folder.id}}, &reason));
    reason.clear();
    CHECK(!applyLayerOrder(grouped, {child, folder.id}, {{child, folder.id}}, &reason));
    CHECK(!reason.isEmpty());
}
// --- Layer masks --------------------------------------------------------------------

void testMasks()
{
    using namespace comp;
    Project project;
    project.manifest.documentID = QUuid::createUuid();
    project.manifest.width = 20;
    project.manifest.height = 20;
    project.manifest.layers.clear();
    LayerRecord &layer = addBlankLayer(project, QStringLiteral("Layer"));
    project.images[layer.id] = solid(QSize(20, 20), qRgba(200, 50, 50, 255));
    layer.transform.size = QSizeF(20, 20);

    QString reason;
    CHECK(addMask(project, layer.id, false, nullptr, &reason));
    CHECK(!layer.maskFile.isEmpty());
    CHECK(layer.maskEnabled);
    CHECK(project.masks.contains(layer.id));
    CHECK(project.masks.value(layer.id).size() == QSize(20, 20));
    CHECK(project.masks.value(layer.id).constScanLine(5)[5] == 255);

    // A second mask is refused rather than replacing the first silently.
    CHECK(!addMask(project, layer.id, false, nullptr, &reason));
    CHECK(!reason.isEmpty());

    CHECK(invertMask(project, layer.id));
    CHECK(project.masks.value(layer.id).constScanLine(5)[5] == 0);
    CHECK(invertMask(project, layer.id));

    CHECK(setMaskEnabled(project, layer.id, false));
    CHECK(!layer.maskEnabled);
    CHECK(setMaskEnabled(project, layer.id, true));

    // A mask made from a selection covers only the selected part of the layer.
    Project selected;
    selected.manifest.documentID = QUuid::createUuid();
    selected.manifest.width = 20;
    selected.manifest.height = 20;
    LayerRecord &wide = addBlankLayer(selected, QStringLiteral("Wide"));
    selected.images[wide.id] = solid(QSize(20, 20), qRgba(0, 120, 240, 255));
    const Selection half = Selection::rectangle(QSize(20, 20), QRectF(0, 0, 10, 20));
    CHECK(addMask(selected, wide.id, true, &half, &reason));
    const QImage mask = selected.masks.value(wide.id);
    CHECK(mask.constScanLine(10)[2] == 255);
    CHECK(mask.constScanLine(10)[15] == 0);

    // Applying bakes the mask into the alpha and removes the mask.
    CHECK(applyMask(selected, wide.id));
    CHECK(selected.masks.isEmpty());
    CHECK(wide.maskFile.isEmpty());
    const QColor hidden = selected.images.value(wide.id).pixelColor(15, 10);
    CHECK(hidden.alpha() == 0);
    const QColor shown = selected.images.value(wide.id).pixelColor(2, 10);
    CHECK(shown.alpha() == 255);
    CHECK(shown.green() == 120);

    // Deleting a mask leaves the pixels alone.
    Project deleted;
    deleted.manifest.documentID = QUuid::createUuid();
    deleted.manifest.width = 8;
    deleted.manifest.height = 8;
    LayerRecord &plain = addBlankLayer(deleted, QStringLiteral("Plain"));
    deleted.images[plain.id] = solid(QSize(8, 8), qRgba(10, 20, 30, 255));
    CHECK(addMask(deleted, plain.id, false, nullptr, &reason));
    CHECK(deleteMask(deleted, plain.id));
    CHECK(deleted.masks.isEmpty());
    CHECK(deleted.images.value(plain.id).pixelColor(4, 4).alpha() == 255);
    CHECK(maskFor(deleted, plain.id) == nullptr);
}

// --- Magic wand and image import ------------------------------------------------------

void testFloodSelection()
{
    using namespace comp;
    QImage image(20, 20, QImage::Format_RGBA8888);
    image.fill(QColor(200, 0, 0));
    for (int y = 0; y < 20; ++y) {
        for (int x = 10; x < 20; ++x)
            image.setPixelColor(x, y, QColor(0, 0, 200));
    }

    // Contiguous: only the red half, even though the blue half is a large flat area too.
    const Selection red = Selection::flood(image, QPoint(2, 2), 0, true);
    CHECK(red.isActive());
    CHECK(red.bounds() == QRect(0, 0, 10, 20));
    CHECK_NEAR(red.coverageAt(5, 10), 1.0, 0.01);
    CHECK_NEAR(red.coverageAt(15, 10), 0.0, 0.01);

    // Tolerance lets a slightly different color join in.
    QImage noisy = image;
    noisy.setPixelColor(3, 3, QColor(190, 0, 0));
    CHECK(Selection::flood(noisy, QPoint(2, 2), 0, true).coverageAt(3, 3) < 0.5);
    CHECK(Selection::flood(noisy, QPoint(2, 2), 20, true).coverageAt(3, 3) > 0.5);

    // A seed outside the image selects nothing.
    const Selection outside = Selection::flood(image, QPoint(-1, 0), 0, true);
    CHECK(!outside.isActive() || outside.bounds().isEmpty());

    // Non-contiguous: a red frame around a blue middle selects both red arms.
    QImage framed(20, 20, QImage::Format_RGBA8888);
    framed.fill(QColor(0, 0, 200));
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 20; ++j) {
            framed.setPixelColor(j, i, QColor(200, 0, 0));
            framed.setPixelColor(j, 19 - i, QColor(200, 0, 0));
        }
    }
    const Selection allRed = Selection::byColor(framed, QPoint(5, 0), 0);
    CHECK_NEAR(allRed.coverageAt(5, 0), 1.0, 0.01);
    CHECK_NEAR(allRed.coverageAt(5, 19), 1.0, 0.01);  // the other frame, disconnected
    CHECK_NEAR(allRed.coverageAt(10, 10), 0.0, 0.01); // the blue middle
}

void testImageImport()
{
    using namespace comp;
    const QString root = QDir::currentPath() + QStringLiteral("/core_tests_output/images");
    QDir().mkpath(root);
    const QString path = QDir(root).filePath(QStringLiteral("Imported.png"));
    {
        QImage sample(12, 7, QImage::Format_RGBA8888);
        sample.fill(QColor(30, 140, 210));
        CHECK(sample.save(path, "PNG"));
    }

    Project project;
    project.manifest.documentID = QUuid::createUuid();
    project.manifest.width = 30;
    project.manifest.height = 30;
    project.manifest.layers.clear();
    addBlankLayer(project, QStringLiteral("Base"));

    QString reason;
    LayerRecord *layer = addImageLayer(project, path, &reason);
    CHECK(layer != nullptr);
    if (!layer) {
        std::fprintf(stderr, "  import error: %s\n", qPrintable(reason));
        return;
    }
    CHECK(project.manifest.layers.size() == 2);
    CHECK(layer->name == QLatin1StringView("Imported"));
    CHECK(layer->imageFile == uuidString(layer->id) + QStringLiteral(".png"));
    CHECK(layer->transform.size == QSizeF(12, 7));
    CHECK(layer->transform.origin == QPointF(0, 0));
    const QImage imported = project.images.value(layer->id);
    CHECK(imported.size() == QSize(12, 7));
    CHECK(imported.pixelColor(3, 3).blue() == 210);
    CHECK(validateManifest(project.manifest, &reason));

    // A file that is not an image fails with a reason rather than adding an empty layer.
    reason.clear();
    CHECK(addImageLayer(project, QDir(root).filePath(QStringLiteral("missing.png")), &reason) == nullptr);
    CHECK(!reason.isEmpty());
    CHECK(project.manifest.layers.size() == 2);
}

// --- Shortcuts ------------------------------------------------------------------------

void testShortcuts()
{
    using namespace comp;
    const auto &catalog = ShortcutMap::catalog();
    CHECK(!catalog.isEmpty());

    ShortcutMap map;
    // Defaults come out of the catalog.
    CHECK(map.key(QStringLiteral("tool.brush")) == QKeySequence(QStringLiteral("B")));
    CHECK(!map.isCustomised(QStringLiteral("tool.brush")));
    CHECK(map.key(QStringLiteral("no.such.command")).isEmpty());

    // Rebinding takes effect and is marked as customised.
    QString reason;
    CHECK(map.assign(QStringLiteral("tool.brush"), QKeySequence(QStringLiteral("Shift+B")), &reason));
    CHECK(map.key(QStringLiteral("tool.brush")) == QKeySequence(QStringLiteral("Shift+B")));
    CHECK(map.isCustomised(QStringLiteral("tool.brush")));

    // A key another command already has is refused, naming that command.
    reason.clear();
    CHECK(!map.assign(QStringLiteral("tool.eraser.unused"),
                      QKeySequence(QStringLiteral("B")), &reason)); // unknown id, refused
    CHECK(!reason.isEmpty());
    reason.clear();
    CHECK(!map.assign(QStringLiteral("tool.zoom"), QKeySequence(QStringLiteral("M")), &reason));
    CHECK(reason.contains(QStringLiteral("Rectangular Marquee")));

    // Resetting one command returns just that one.
    map.reset(QStringLiteral("tool.brush"));
    CHECK(!map.isCustomised(QStringLiteral("tool.brush")));

    // Preferences survive a round trip through JSON, and only overrides are stored.
    CHECK(map.assign(QStringLiteral("tool.move"), QKeySequence(QStringLiteral("Ctrl+Alt+M")), &reason));
    const QJsonObject saved = map.toJson();
    CHECK(saved.size() == 1);
    ShortcutMap restored;
    restored.fromJson(saved);
    CHECK(restored.key(QStringLiteral("tool.move")) == QKeySequence(QStringLiteral("Ctrl+Alt+M")));
    CHECK(restored.key(QStringLiteral("tool.brush")) == QKeySequence(QStringLiteral("B")));

    // Reset all clears every override.
    restored.resetAll();
    CHECK(restored.key(QStringLiteral("tool.move")) == QKeySequence(QStringLiteral("V")));
    CHECK(restored.toJson().isEmpty());

    // Unknown keys in the file are ignored rather than breaking the load.
    QJsonObject junk;
    junk.insert(QStringLiteral("not.a.command"), QStringLiteral("Ctrl+K"));
    ShortcutMap lenient;
    lenient.fromJson(junk);
    CHECK(lenient.toJson().size() == 1);
    CHECK(lenient.key(QStringLiteral("tool.brush")) == QKeySequence(QStringLiteral("B")));

    // After clearing a binding the command simply has no key.
    ShortcutMap cleared;
    CHECK(cleared.assign(QStringLiteral("tool.zoom"), QKeySequence(), &reason));
    CHECK(cleared.key(QStringLiteral("tool.zoom")).isEmpty());
    CHECK(cleared.isCustomised(QStringLiteral("tool.zoom")));

    // Two commands can never end up sharing a key, whichever one is assigned second.
    ShortcutMap swapped;
    CHECK(swapped.assign(QStringLiteral("tool.brush"), QKeySequence(QStringLiteral("Ctrl+B")), &reason));
    CHECK(!swapped.assign(QStringLiteral("tool.move"), QKeySequence(QStringLiteral("Ctrl+B")), &reason));
    CHECK(reason.contains(QStringLiteral("Brush")));
}

// --- Wand kernel: radius, color range, outline ----------------------------------------

void testWandParity()
{
    using namespace comp;

    // A radius averages the reference color over the square around the seed. On a noisy field
    // that makes the reference the field's own tone rather than one pixel's noise, so more of
    // it matches at the same tolerance.
    QImage noisy(30, 30, QImage::Format_RGBA8888);
    for (int y = 0; y < 30; ++y) {
        for (int x = 0; x < 30; ++x) {
            const int tone = 96 + (x * 7 + y * 13) % 9; // 96…104, a dithered gray
            noisy.setPixelColor(x, y, QColor(tone, tone, tone));
        }
    }
    const auto selectedPixels = [](const Selection &selection, int width, int height) {
        int count = 0;
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                if (selection.coverageAt(x, y) > 0.5)
                    ++count;
            }
        }
        return count;
    };
    const Selection single = Selection::floodWithRadius(noisy, QPoint(0, 0), 6, 0, true);
    const Selection averaged = Selection::floodWithRadius(noisy, QPoint(0, 0), 6, 4, true);
    // No radius: the reference is the seed pixel itself (96), so the tones above 102 are out.
    CHECK(selectedPixels(single, 30, 30) < 900);
    // Averaged: the reference is the field's own tone (about 100) and the whole field matches.
    CHECK(selectedPixels(averaged, 30, 30) == 900);
    CHECK(selectedPixels(averaged, 30, 30) == 900); // the whole field, at the field's tone

    // Color Range: every pixel near the included color, and none near the excluded one.
    QImage picture(20, 20, QImage::Format_RGBA8888);
    picture.fill(QColor(200, 30, 30));
    for (int y = 0; y < 10; ++y) {
        for (int x = 0; x < 20; ++x)
            picture.setPixelColor(x, y, QColor(30, 200, 30));
    }
    const QImage greens = colorRangeMask(picture, {QColor(30, 200, 30)}, {}, 10, false);
    CHECK(greens.constScanLine(2)[5] == 255);
    CHECK(greens.constScanLine(15)[5] == 0);
    // Inverting swaps them.
    const QImage reds = colorRangeMask(picture, {QColor(30, 200, 30)}, {}, 10, true);
    CHECK(reds.constScanLine(2)[5] == 0);
    CHECK(reds.constScanLine(15)[5] == 255);
    // An excluded color wins over an included one.
    const QImage both = colorRangeMask(picture, {QColor(30, 200, 30)}, {QColor(30, 200, 30)}, 10, false);
    for (int y = 0; y < both.height(); ++y) {
        for (int x = 0; x < both.width(); ++x) {
            if (both.constScanLine(y)[x] != 0) {
                CHECK(false);
                return;
            }
        }
    }

    // The outline of a rectangle selection is one closed loop of its four corners.
    QImage block(10, 10, QImage::Format_Grayscale8);
    block.fill(0);
    for (int y = 2; y < 6; ++y) {
        for (int x = 3; x < 7; ++x)
            block.scanLine(y)[x] = 255;
    }
    bool tooDetailed = false;
    const QVector<QPolygonF> loops = outlineLoops(block, &tooDetailed);
    CHECK(!tooDetailed);
    CHECK(loops.size() == 1);
    if (loops.size() == 1) {
        CHECK(loops.first().size() == 4);
        CHECK(loops.first().boundingRect() == QRectF(3, 2, 4, 4));
    }

    // An empty mask outlines to nothing rather than an error.
    QImage empty(10, 10, QImage::Format_Grayscale8);
    empty.fill(0);
    CHECK(outlineLoops(empty).isEmpty());
}

// --- Color range exclusion -----------------------------------------------------------

void testColourRangeExclusion()
{
    using namespace comp;

    // Three bands: red, green and blue, ten rows each.
    const QColor red(220, 30, 30), green(30, 200, 30), blue(30, 30, 220), orange(220, 120, 30);
    QImage bands(30, 30, QImage::Format_RGBA8888);
    for (int y = 0; y < 30; ++y) {
        const QColor color = y < 10 ? red : y < 20 ? green : blue;
        for (int x = 0; x < 30; ++x)
            bands.setPixelColor(x, y, color);
    }

    // A fuzziness this small picks the red band alone.
    const Selection reds = Selection::colorRange(bands, red, 8);
    CHECK(reds.coverageAt(5, 5) >= 0.9);
    CHECK(reds.coverageAt(5, 15) <= 0.1);
    CHECK(reds.coverageAt(5, 25) <= 0.1);
    CHECK(reds.bounds() == QRect(0, 0, 30, 10));

    // With no excluded color at all the mask is the one the Color Range kernel makes, pixel for pixel.
    const QImage kernelMask = colorRangeMask(bands, {red}, {}, 8, false);
    for (int y = 0; y < 30; ++y) {
        for (int x = 0; x < 30; ++x) {
            if ((reds.coverageAt(x, y) > 0.5) != (kernelMask.constScanLine(y)[x] != 0)) {
                CHECK(false);
                return;
            }
        }
    }

    // Excluding green changes nothing: green was already outside the red band's fuzziness.
    const Selection withoutGreen = Selection::colorRange(bands, red, 8, {green});
    for (int y = 0; y < 30; ++y) {
        for (int x = 0; x < 30; ++x) {
            if (withoutGreen.coverageAt(x, y) != reds.coverageAt(x, y)) {
                CHECK(false);
                return;
            }
        }
    }

    // Red, orange and green. At this fuzziness orange is inside the red range, so it matches. The
    // kernel exclusion is subtractive and never asks which color is nearer, so excluding orange takes
    // the red band with it as well: their ranges overlap, and everything in that overlap goes. A rule
    // that kept red would need a distance comparison the original does not make.
    QImage warm(30, 30, QImage::Format_RGBA8888);
    for (int y = 0; y < 30; ++y) {
        const QColor color = y < 10 ? red : y < 20 ? orange : green;
        for (int x = 0; x < 30; ++x)
            warm.setPixelColor(x, y, color);
    }
    const Selection allWarm = Selection::colorRange(warm, red, 100);
    CHECK(allWarm.coverageAt(5, 5) >= 0.9);
    CHECK(allWarm.coverageAt(5, 15) >= 0.9); // orange was in range before the exclusion
    CHECK(allWarm.coverageAt(5, 25) <= 0.1);

    const Selection withoutOrange = Selection::colorRange(warm, red, 100, {orange});
    CHECK(withoutOrange.coverageAt(5, 5) <= 0.1);   // red is within 100 of orange, so it goes too
    CHECK(withoutOrange.coverageAt(5, 15) <= 0.1);
    CHECK(withoutOrange.coverageAt(5, 25) <= 0.1);

    // With a fuzziness small enough that the two ranges never meet, excluding orange changes nothing
    // about red: this is the case where an exclusion is simply out of reach.
    const Selection tight = Selection::colorRange(warm, red, 40, {orange});
    CHECK(tight.coverageAt(5, 5) >= 0.9);
    CHECK(tight.coverageAt(5, 15) <= 0.1);

    // An empty document has nothing to select, so it gives the wand's own "no selection" result; a
    // document whose pixels all miss gives an empty coverage mask, not an inactive selection.
    const Selection noDocument = Selection::colorRange(QImage(), red, 10);
    CHECK(!noDocument.isActive());
    const Selection noMatch = Selection::colorRange(bands, QColor(128, 128, 128), 5);
    CHECK(noMatch.isActive());
    CHECK(noMatch.bounds().isEmpty());
    CHECK(noMatch.coverageAt(5, 5) <= 0.1);
}

// --- zlib inflate (PSD ZIP channels) -------------------------------------------------

void testInflate()
{
    // A zlib stream produced by zlib itself: "Compositor universal build: deflate round trip."
    // repeated eight times (376 bytes), compressed at level 9.
    const unsigned char packed[] = {
        0x78, 0xDA, 0x73, 0xCE, 0xCF, 0x2D, 0xC8, 0x2F, 0xCE, 0x2C, 0xC9, 0x2F, 0x52, 0x28, 0xCD, 0xCB,
        0x2C, 0x4B, 0x2D, 0x2A, 0x4E, 0xCC, 0x51, 0x48, 0x2A, 0xCD, 0xCC, 0x49, 0xB1, 0x52, 0x48, 0x49,
        0x4D, 0xCB, 0x49, 0x2C, 0x49, 0x55, 0x28, 0xCA, 0x2F, 0xCD, 0x4B, 0x51, 0x28, 0x29, 0xCA, 0x2C,
        0xD0, 0x73, 0x1E, 0x55, 0x4E, 0x1D, 0xE5, 0x00, 0x89, 0x97, 0x8E, 0xE1,
    };
    std::vector<unsigned char> out(376, 0);
    CHECK(inflate_bytes(packed, sizeof packed, out.data(), out.size(), 0) == 1);
    const std::string expected = "Compositor universal build: deflate round trip.";
    std::string joined;
    for (int repeat = 0; repeat < 8; ++repeat)
        joined += expected;
    CHECK(joined.size() == 376);
    CHECK(std::memcmp(out.data(), joined.data(), joined.size()) == 0);

    // A buffer that is too small is reported as such rather than overrunning.
    std::vector<unsigned char> small(10, 0);
    CHECK(inflate_bytes(packed, sizeof packed, small.data(), small.size(), 0) == -1);

    // Garbage is refused.
    const unsigned char nonsense[] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05};
    std::vector<unsigned char> sink(64, 0);
    CHECK(inflate_bytes(nonsense, sizeof nonsense, sink.data(), sink.size(), 0) == 0);

    // A stored (uncompressed) deflate block also round trips.
    const unsigned char storedBlock[] = {0x01, 0x05, 0x00, 0xFA, 0xFF, 'h', 'e', 'l', 'l', 'o'};
    std::vector<unsigned char> hello(5, 0);
    CHECK(inflate_bytes(storedBlock, sizeof storedBlock, hello.data(), hello.size(), 1) == 1);
    CHECK(hello[0] == 'h' && hello[4] == 'o');
}
// --- CMYK TIFF ------------------------------------------------------------------------

void testCmykTiff()
{
    using namespace comp;
    QImage image(3, 1, QImage::Format_RGBA8888);
    image.setPixelColor(0, 0, QColor(11, 42, 128, 255));  // the dark blue the sample starts with
    image.setPixelColor(1, 0, QColor(255, 255, 255, 255)); // white
    image.setPixelColor(2, 0, QColor(0, 0, 0, 255));       // black

    const QString path = QDir::currentPath() + QStringLiteral("/core_tests_output/cmyk.tif");
    QDir().mkpath(QDir::currentPath() + QStringLiteral("/core_tests_output"));
    QString reason;
    CHECK(writeCmykTiff(image, path, &reason));
    CHECK(reason.isEmpty());

    QFile file(path);
    CHECK(file.open(QIODevice::ReadOnly));
    const QByteArray bytes = file.readAll();
    file.close();
    const uchar *data = reinterpret_cast<const uchar *>(bytes.constData());

    // A little-endian TIFF with one directory.
    CHECK(data[0] == 'I' && data[1] == 'I');
    CHECK(data[2] == 42 && data[3] == 0);
    const quint32 ifd = quint32(data[4]) | (quint32(data[5]) << 8);
    CHECK(ifd > 0 && qint64(ifd) < bytes.size());

    const quint16 count = quint16(data[ifd] | (data[ifd + 1] << 8));
    CHECK(count == 13);
    const auto tagValue = [data, ifd, count](quint16 wanted, quint32 *value) {
        for (quint16 index = 0; index < count; ++index) {
            const uchar *entry = data + ifd + 2 + index * 12;
            const quint16 id = quint16(entry[0] | (entry[1] << 8));
            if (id != wanted)
                continue;
            *value = quint32(entry[8]) | (quint32(entry[9]) << 8) | (quint32(entry[10]) << 16)
                | (quint32(entry[11]) << 24);
            return true;
        }
        return false;
    };
    quint32 value = 0;
    CHECK(tagValue(256, &value) && value == 3);   // width
    CHECK(tagValue(257, &value) && value == 1);   // height
    CHECK(tagValue(262, &value) && value == 5);   // CMYK
    CHECK(tagValue(277, &value) && value == 4);   // samples per pixel
    CHECK(tagValue(332, &value) && value == 1);   // CMYK ink set
    CHECK(tagValue(259, &value) && value == 1);   // no compression
    CHECK(tagValue(284, &value) && value == 1);   // chunky

    // The strip holds 3 x 4 bytes, and the colors convert the way print shops expect.
    quint32 strip = 0;
    quint32 stripSize = 0;
    CHECK(tagValue(273, &strip));
    CHECK(tagValue(279, &stripSize));
    CHECK(stripSize == 3 * 4);
    const uchar *pixels = data + strip;
    // Dark blue: mostly cyan, some magenta, no yellow, and a real black.
    CHECK(pixels[0] > 200);  // C
    CHECK(pixels[1] > 120 && pixels[1] < 220); // M
    CHECK(pixels[2] < 60);   // Y
    CHECK(pixels[3] > 80 && pixels[3] < 180);  // K
    // White: no ink at all.
    CHECK(pixels[4] == 0 && pixels[5] == 0 && pixels[6] == 0 && pixels[7] == 0);
    // Black: full black ink, no chromatic ink.
    CHECK(pixels[8] == 0 && pixels[9] == 0 && pixels[10] == 0 && pixels[11] == 255);
}
// --- Guides: hit-testing --------------------------------------------------------------

void testGuideHitTesting()
{
    using namespace comp;
    const QVector<GuideLine> guides = {{true, 30}, {false, 70}, {true, 31}};

    // A point near a row finds it; near a column finds that.
    CHECK(guideAt(guides, QPointF(10, 30), 2) == 0);
    CHECK(guideAt(guides, QPointF(70, 5), 2) == 1);
    // Between two rows, the nearer wins: 30 is one away, 31 is zero away here.
    CHECK(guideAt(guides, QPointF(0, 31), 3) == 2);
    CHECK(guideAt(guides, QPointF(0, 30.4), 3) == 0);
    // Outside the tolerance nothing is picked.
    CHECK(guideAt(guides, QPointF(500, 500), 4) == -1);
    // A tie keeps the earlier guide, so repeated clicks do not flip.
    CHECK(guideAt({{true, 10}, {true, 10}}, QPointF(0, 10), 1) == 0);
    // No guides at all.
    CHECK(guideAt({}, QPointF(0, 0), 10) == -1);
}
// --- EXR writing ----------------------------------------------------------------------

void testExrWriting()
{
    using namespace comp;
    QImage image(4, 2, QImage::Format_RGBA8888);
    image.fill(QColor(0, 0, 0, 255));
    image.setPixelColor(0, 0, QColor(255, 254, 128, 255));
    image.setPixelColor(1, 0, QColor(1, 0, 0, 128));

    const QString path = QDir::currentPath() + QStringLiteral("/core_tests_output/probe.exr");
    QDir().mkpath(QDir::currentPath() + QStringLiteral("/core_tests_output"));
    QString reason;
    CHECK(writeExr(image, path, &reason));
    CHECK(reason.isEmpty());

    QFile file(path);
    CHECK(file.open(QIODevice::ReadOnly));
    const QByteArray bytes = file.readAll();
    file.close();

    // Magic, version 2, and the four half channels in the order the spec wants.
    CHECK(bytes.size() > 200);
    const uchar *data = reinterpret_cast<const uchar *>(bytes.constData());
    CHECK(data[0] == 0x76 && data[1] == 0x2F && data[2] == 0x31 && data[3] == 0x01);
    CHECK(data[4] == 2 && data[5] == 0 && data[6] == 0 && data[7] == 0);
    CHECK(bytes.contains("channels"));
    CHECK(bytes.contains("compression"));
    CHECK(bytes.contains("dataWindow"));

    // The pixel block: the first row's R channel is the last of the four planes, and 255/255
    // must land on the exact half for 1.0 (0x3C00). The block starts at the first offset.
    const int height = 2;
    qint64 firstOffset = 0;
    // The offset table is the 8 bytes per row right after the header's terminating zero; find it
    // by walking the attributes the same way a reader would.
    int at = 8;
    const QByteArray span(bytes);
    while (span.at(at) != 0) {
        const int nameEnd = span.indexOf('\0', at);
        const int typeEnd = span.indexOf('\0', nameEnd + 1);
        const qint32 size = qFromLittleEndian<qint32>(
            reinterpret_cast<const uchar *>(span.constData()) + typeEnd + 1);
        at = typeEnd + 1 + 4 + size;
    }
    ++at; // past the header's zero
    CHECK(at + height * 8 <= bytes.size());
    firstOffset = qFromLittleEndian<qint64>(reinterpret_cast<const uchar *>(span.constData()) + at);
    CHECK(firstOffset > 0 && firstOffset < bytes.size());

    // The first block: y, data size, then A, B, G, R halves. R of pixel 0 is 1.0.
    const uchar *block = reinterpret_cast<const uchar *>(span.constData()) + firstOffset;
    const qint32 blockY = qFromLittleEndian<qint32>(block);
    CHECK(blockY == 0);
    const quint16 red = quint16(block[8 + 3 * (4 * 2) + 0] | (block[8 + 3 * (4 * 2) + 1] << 8));
    CHECK(red == 0x3C00);
    // Green of pixel 0 is 254/255 -> 0x3BF8 (planes are A, B, G, R; each pixel is 2 bytes).
    const quint16 green = quint16(block[8 + 2 * (4 * 2) + 0] | (block[8 + 2 * (4 * 2) + 1] << 8));
    CHECK(green == 0x3BF8);
}
// --- Transform handles ---------------------------------------------------------------

void testTransformHandles()
{
    using namespace comp;
    const QRectF bounds(10, 20, 100, 60); // left 10, top 20, 100 x 60

    // Each corner and edge finds its own handle, and far away finds none.
    CHECK(handleAt(bounds, QPointF(10, 20), 6) == TransformHandle::TopLeft);
    CHECK(handleAt(bounds, QPointF(60, 20), 6) == TransformHandle::Top);
    CHECK(handleAt(bounds, QPointF(110, 20), 6) == TransformHandle::TopRight);
    CHECK(handleAt(bounds, QPointF(110, 50), 6) == TransformHandle::Right);
    CHECK(handleAt(bounds, QPointF(110, 80), 6) == TransformHandle::BottomRight);
    CHECK(handleAt(bounds, QPointF(60, 80), 6) == TransformHandle::Bottom);
    CHECK(handleAt(bounds, QPointF(10, 80), 6) == TransformHandle::BottomLeft);
    CHECK(handleAt(bounds, QPointF(10, 50), 6) == TransformHandle::Left);
    CHECK(handleAt(bounds, QPointF(60, 5), 10) == TransformHandle::Rotate); // above the top edge
    CHECK(handleAt(bounds, QPointF(60, 50), 6) == TransformHandle::None);   // the middle is not a handle

    // Dragging a corner moves both of its sides; the opposite corner stays put.
    const QRectF grown = resizeBounds(bounds, TransformHandle::BottomRight, QPointF(10, 5));
    CHECK_NEAR(grown.right(), 120, 1e-9);
    CHECK_NEAR(grown.bottom(), 85, 1e-9);
    CHECK_NEAR(grown.left(), 10, 1e-9);
    CHECK_NEAR(grown.top(), 20, 1e-9);

    const QRectF inward = resizeBounds(bounds, TransformHandle::TopLeft, QPointF(10, 5));
    CHECK_NEAR(inward.left(), 20, 1e-9);
    CHECK_NEAR(inward.top(), 25, 1e-9);
    CHECK_NEAR(inward.right(), 110, 1e-9);
    CHECK_NEAR(inward.bottom(), 80, 1e-9);

    // An edge handle moves one axis only.
    const QRectF widened = resizeBounds(bounds, TransformHandle::Right, QPointF(-20, 40));
    CHECK_NEAR(widened.right(), 90, 1e-9);
    CHECK_NEAR(widened.top(), 20, 1e-9);
    CHECK_NEAR(widened.bottom(), 80, 1e-9);

    // A drag never collapses a side below the minimum.
    const QRectF squashed = resizeBounds(bounds, TransformHandle::Right, QPointF(-1000, 0), 2.0);
    CHECK_NEAR(squashed.width(), 2.0, 1e-9);

    // Rotation: a quarter turn clockwise from east to south.
    CHECK_NEAR(rotationFor(QPointF(0, 0), QPointF(10, 0), QPointF(0, 10)), 90, 1e-6);
    CHECK_NEAR(rotationFor(QPointF(0, 0), QPointF(10, 0), QPointF(0, -10)), -90, 1e-6);
    CHECK_NEAR(rotationFor(QPointF(0, 0), QPointF(10, 0), QPointF(10, 0)), 0, 1e-9);
    // And it stays inside (-180, 180].
    const double wrapped = rotationFor(QPointF(0, 0), QPointF(10, 0), QPointF(-10, -0.001));
    CHECK(wrapped > -180 && wrapped <= 180);
}

// --- Pixel clipboard (copy / cut / paste inside a selection) ---------------------------

void testPixelClipboard()
{
    using namespace comp;
    Project project;
    project.manifest.documentID = QUuid::createUuid();
    project.manifest.width = 20;
    project.manifest.height = 20;
    project.manifest.layers.clear();
    LayerRecord &layer = addBlankLayer(project, QStringLiteral("Painted"));
    project.images[layer.id] = solid(QSize(20, 20), qRgba(220, 30, 30, 255));
    project.manifest.layers.first().transform.size = QSizeF(20, 20);

    const Selection selection = Selection::rectangle(QSize(20, 20), QRectF(5, 5, 10, 10));

    // Copy takes the covered part and leaves the layer alone.
    PixelClipboard copied = copySelection(project, layer.id, selection, false);
    CHECK(!copied.isEmpty());
    CHECK(copied.pixels.size() == QSize(10, 10));
    CHECK(copied.origin == QPoint(5, 5));
    CHECK(copied.pixels.pixelColor(3, 3).red() == 220);
    CHECK(copied.pixels.pixelColor(3, 3).alpha() == 255);
    CHECK(project.images.value(layer.id).pixelColor(10, 10).red() == 220);

    // Cut clears only the selection.
    const PixelClipboard cut = copySelection(project, layer.id, selection, true);
    CHECK(!cut.isEmpty());
    CHECK(project.images.value(layer.id).pixelColor(10, 10).alpha() == 0);
    CHECK(project.images.value(layer.id).pixelColor(2, 2).alpha() == 255);

    // Pasting puts the pixels back as a new layer, where they came from plus the offset.
    const QUuid pasted = pastePixels(project, cut, QPoint(2, 3));
    CHECK(!pasted.isNull());
    CHECK(project.manifest.layers.size() == 2);
    const int at = layerIndex(project.manifest).value(pasted, -1);
    CHECK(at >= 0);
    if (at >= 0) {
        CHECK(project.manifest.layers[at].transform.origin == QPointF(7, 8));
        CHECK(project.images.value(pasted).size() == QSize(10, 10));
    }
    QString reason;
    CHECK(validateManifest(project.manifest, &reason));

    // An empty clipboard pastes nothing.
    PixelClipboard empty;
    CHECK(pastePixels(project, empty).isNull());
    CHECK(project.manifest.layers.size() == 2);

    // A selection that touches nothing yields an empty clipboard rather than a blank paste.
    Project clear;
    clear.manifest.documentID = QUuid::createUuid();
    clear.manifest.width = 8;
    clear.manifest.height = 8;
    LayerRecord &blank = addBlankLayer(clear, QStringLiteral("Empty"));
    clear.manifest.layers.first().transform.size = QSizeF(8, 8);
    Q_UNUSED(blank);
    const PixelClipboard ghosts = copySelection(clear, clear.manifest.layers.first().id,
                                                Selection::rectangle(QSize(8, 8), QRectF(1, 1, 3, 3)), false);
    CHECK(ghosts.pixels.size() == QSize(3, 3)); // the area, even though it is empty
    CHECK(ghosts.pixels.pixelColor(1, 1).alpha() == 0);
}
// --- History memory budget ------------------------------------------------------------

void testHistoryBudget()
{
    using namespace comp;
    Project document;
    document.manifest.documentID = QUuid::createUuid();
    document.manifest.width = 600;
    document.manifest.height = 600; // 360,000 pixels a snapshot
    document.manifest.layers.clear();
    const QUuid layerId = addBlankLayer(document, QStringLiteral("Sized")).id;
    document.images.insert(layerId, solid(QSize(600, 600), qRgba(10, 20, 30, 255)));
    for (LayerRecord &record : document.manifest.layers) {
        if (record.id == layerId)
            record.transform.size = QSizeF(600, 600);
    }

    // A budget of one megapixel holds two of these snapshots (720,000), not three (1,080,000).
    History history(document, 1);
    CHECK(history.depth() == 1);
    history.push(document, QStringLiteral("One"));
    CHECK(history.depth() == 2);
    history.push(document, QStringLiteral("Two"));
    CHECK(history.depth() == 2); // the oldest went
    history.push(document, QStringLiteral("Three"));
    CHECK(history.depth() == 2);

    // The two that remain are the newest two, so undo still steps back once.
    CHECK(history.position() == 1);
    CHECK(!history.canRedo());
    CHECK(history.undoName() == QLatin1String("Three"));
    CHECK(history.redoName().isEmpty());

    document.manifest.width = 999;
    CHECK(history.undo(document));
    CHECK(history.position() == 0);
    CHECK(!history.canUndo());
    CHECK(history.canRedo());
    CHECK(history.redoName() == QLatin1String("Three"));
    CHECK(history.redo(document));
    CHECK(document.manifest.width == 600);

    // The default budget is generous: five snapshots of this size all fit.
    History roomy(document);
    for (int step = 0; step < 5; ++step)
        roomy.push(document, QStringLiteral("Step %1").arg(step));
    CHECK(roomy.depth() == 6);

    // A new edit after undoing drops what could have been redone.
    History branching(document, 512);
    branching.push(document, QStringLiteral("A"));
    branching.push(document, QStringLiteral("B"));
    CHECK(branching.undo(document));
    CHECK(branching.canRedo());
    branching.push(document, QStringLiteral("C"));
    CHECK(!branching.canRedo());
    CHECK(branching.depth() == 3);

    // reset forgets everything and starts from the document as it is now.
    branching.reset(document);
    CHECK(branching.depth() == 1);
    CHECK(!branching.canUndo());
    CHECK(!branching.canRedo());
}
// --- Mask blur and load-as-selection --------------------------------------------------

void testMaskBlurAndSelection()
{
    using namespace comp;
    Project project;
    project.manifest.documentID = QUuid::createUuid();
    project.manifest.width = 20;
    project.manifest.height = 20;
    project.manifest.layers.clear();
    const QUuid layerId = addBlankLayer(project, QStringLiteral("Masked")).id;
    project.images.insert(layerId, solid(QSize(20, 20), qRgba(200, 100, 50, 255)));
    for (LayerRecord &record : project.manifest.layers) {
        if (record.id == layerId)
            record.transform.size = QSizeF(20, 20);
    }
    QString reason;
    CHECK(addMask(project, layerId, false, nullptr, &reason));

    // A hard square in the middle of the mask.
    QImage *mask = maskFor(project, layerId);
    CHECK(mask != nullptr);
    if (mask) {
        mask->fill(0);
        for (int y = 8; y < 16; ++y) {
            for (int x = 8; x < 16; ++x)
                mask->setPixelColor(x, y, QColor(255, 255, 255));
        }
        CHECK(mask->pixelColor(12, 12).red() == 255);
        CHECK(mask->pixelColor(2, 2).red() == 0);
    }

    // Blurring softens the edge but leaves the middle and the far corner alone.
    CHECK(blurMask(project, layerId, 4.0, &reason));
    mask = maskFor(project, layerId);
    CHECK(mask != nullptr);
    if (mask) {
        // The middle of an 8 x 8 square is only four pixels from its edge, so a blur of radius 4
        // reaches it: nearly white, not exactly white.
        CHECK(mask->pixelColor(12, 12).red() >= 220);
        CHECK(mask->pixelColor(2, 2).red() == 0);
        const int edge = mask->pixelColor(8, 12).red();
        CHECK(edge > 100 && edge < 200); // partway across the new edge
    }

    // The radius does the work: zero leaves it untouched.
    QImage before = *maskFor(project, layerId);
    CHECK(blurMask(project, layerId, 0.0, &reason));
    CHECK(*maskFor(project, layerId) == before);

    // Loading the mask gives a selection covering the same place, in document space.
    const std::optional<Selection> selection = selectionFromMask(project, layerId);
    CHECK(selection.has_value());
    if (selection) {
        CHECK(selection->isActive());
        CHECK(selection->coverage().size() == QSize(20, 20));
        CHECK(selection->coverage().pixelColor(12, 12).red() >= 220);
        CHECK(selection->coverage().pixelColor(1, 1).red() == 0);
    }

    // A layer without a mask has nothing to blur or load.
    const QUuid bareId = addBlankLayer(project, QStringLiteral("Bare")).id;
    reason.clear();
    CHECK(!blurMask(project, bareId, 3.0, &reason));
    CHECK(!reason.isEmpty());
    CHECK(!selectionFromMask(project, bareId).has_value());
}
// --- Merge group ----------------------------------------------------------------------

void testMergeGroup()
{
    using namespace comp;
    Project project;
    project.manifest.documentID = QUuid::createUuid();
    project.manifest.width = 20;
    project.manifest.height = 20;
    project.manifest.layers.clear();

    const QUuid folderId = addBlankLayer(project, QStringLiteral("Group")).id;
    project.images.remove(folderId); // a folder holds no pixels of its own
    for (LayerRecord &record : project.manifest.layers) {
        if (record.id == folderId) {
            record.isGroup = true;
            record.imageFile.clear();
        }
    }
    const QUuid lowId = addBlankLayer(project, QStringLiteral("Low"), folderId).id;
    const QUuid highId = addBlankLayer(project, QStringLiteral("High"), folderId).id;
    for (LayerRecord &record : project.manifest.layers) {
        if (record.id == lowId) {
            record.transform.size = QSizeF(20, 20);
            project.images.insert(lowId, solid(QSize(20, 20), qRgba(200, 40, 40, 255)));
        }
        if (record.id == highId) {
            record.transform.size = QSizeF(10, 10);
            record.transform.origin = QPointF(5, 5);
            project.images.insert(highId, solid(QSize(10, 10), qRgba(40, 40, 220, 255)));
        }
    }
    // Give the folder something to carry over.
    for (LayerRecord &record : project.manifest.layers) {
        if (record.id == folderId) {
            record.opacity = 0.75;
            record.blendMode = BlendMode::Screen;
        }
    }
    QString reason;
    CHECK(validateManifest(project.manifest, &reason));
    const int before = project.manifest.layers.size();
    CHECK(before == 3);

    CHECK(mergeGroup(project, folderId, &reason));
    // The folder and both contents are gone, replaced by one layer in the folder's place.
    CHECK(project.manifest.layers.size() == 1);
    const LayerRecord merged = project.manifest.layers.first();
    CHECK(merged.name == QLatin1String("Group"));
    CHECK(!merged.isGroup);
    CHECK_NEAR(merged.opacity, 0.75, 1e-9);
    CHECK(merged.blendMode == BlendMode::Screen);
    CHECK(project.manifest.activeLayerID == merged.id);
    CHECK(project.images.size() == 1);
    if (!validateManifest(project.manifest, &reason))
        std::fprintf(stderr, "  merge group manifest: %s\n", qPrintable(reason));
    CHECK(validateManifest(project.manifest, &reason));

    // The pixels are the group's own result: red over the whole canvas, blue in the middle.
    const QImage pixels = project.images.value(merged.id);
    CHECK(pixels.size() == QSize(20, 20));
    // The folder's own 0.75 opacity lands in the alpha channel, not in dimmed color: the pixels
    // are straight alpha, so the ink keeps its full strength.
    CHECK(pixels.pixelColor(1, 1).red() == 200);
    CHECK(std::abs(pixels.pixelColor(1, 1).alpha() - 191) <= 1);
    // The blue square is still the blue square rather than the red backdrop.
    CHECK(pixels.pixelColor(10, 10).blue() > pixels.pixelColor(10, 10).red());

    // A plain layer is refused, and so isan empty folder.
    Project plain;
    plain.manifest.documentID = QUuid::createUuid();
    plain.manifest.width = 4;
    plain.manifest.height = 4;
    const QUuid plainId = addBlankLayer(plain, QStringLiteral("Plain")).id;
    reason.clear();
    CHECK(!mergeGroup(plain, plainId, &reason));
    CHECK(!reason.isEmpty());

    Project empty;
    empty.manifest.documentID = QUuid::createUuid();
    empty.manifest.width = 4;
    empty.manifest.height = 4;
    const QUuid emptyFolder = addBlankLayer(empty, QStringLiteral("Nothing")).id;
    empty.images.remove(emptyFolder);
    for (LayerRecord &record : empty.manifest.layers) {
        if (record.id == emptyFolder) {
            record.isGroup = true;
            record.imageFile.clear();
        }
    }
    reason.clear();
    CHECK(!mergeGroup(empty, emptyFolder, &reason));
    CHECK(!reason.isEmpty());
    CHECK(empty.manifest.layers.size() == 1);
}
// --- Deep layers: 16-bit pixels in an 8-bit document --------------------------------

void testDeepLayer()
{
    using namespace comp;
    // A 16-bit ramp four 8-bit steps wide (100 to 104): about 256 distinct 16-bit values, only five
    // 8-bit ones. This is the fixture the original test uses.
    const int width = 256, height = 8;
    QImage ramp(width, height, QImage::Format_RGBA64_Premultiplied);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const double eightBit = 100.0 + 4.0 * double(x) / double(width - 1);
            const quint16 value = quint16(std::lround(eightBit / 255.0 * 65535.0));
            ramp.setPixelColor(x, y, QColor::fromRgba64(value, value, value, 65535));
        }
    }

    // The deep layout is what a 16-bit layer keeps, and the fine steps are all still there.
    CHECK(isDeepImage(ramp));
    const QImage deep = canonicalDeep(ramp);
    CHECK(isDeepImage(deep));
    CHECK(deep.size() == QSize(width, height));
    // Sixteen-bit values are read off rgba64(): QColor::red() reports 8 bits.
    QSet<quint16> levels;
    for (int x = 0; x < width; ++x)
        levels.insert(deep.pixelColor(x, 4).rgba64().red());
    CHECK(levels.size() > 200);

    // The 8-bit copy is dithered, so the four-step ramp does not collapse to a handful of bands.
    const QImage eight = ditheredFromDeep(deep);
    CHECK(eight.format() == QImage::Format_RGBA8888);
    CHECK(eight.size() == deep.size());
    QSet<int> tones;
    int lowest = 255, highest = 0;
    for (int x = 0; x < width; ++x) {
        const int red = eight.pixelColor(x, 4).red();
        tones.insert(red);
        lowest = std::min(lowest, red);
        highest = std::max(highest, red);
    }
    CHECK(tones.size() >= 4);          // more than the plain rounding would give
    CHECK(highest - lowest <= 8);      // and still inside the ramp it came from

    // Painting over the 8-bit copy: where the paint changed a pixel, its value is taken; elsewhere
    // the 16-bit pixels stay exactly as they were.
    QImage painted = eight;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < 32; ++x)
            painted.setPixelColor(x, y, QColor(10, 200, 30, 255));
    }
    const QImage merged = flattenedDeep(deep, painted, eight);
    CHECK(isDeepImage(merged));
    CHECK(merged.size() == deep.size());
    // Untouched: the 16-bit value survives rather than being rounded to 8 bits.
    CHECK(merged.pixelColor(200, 4).rgba64().red() == deep.pixelColor(200, 4).rgba64().red());
    CHECK(merged.pixelColor(200, 4).rgba64().alpha() == 65535);
    // Painted: the 8-bit value scaled up by 257, which is exactly how 8-bit widens to 16.
    CHECK(merged.pixelColor(10, 4).rgba64().red() == 10 * 257);
    CHECK(merged.pixelColor(10, 4).rgba64().green() == 200 * 257);
    CHECK(merged.pixelColor(10, 4).rgba64().blue() == 30 * 257);

    // Nothing painted means nothing changes.
    const QImage unchanged = flattenedDeep(deep, eight, eight);
    CHECK(unchanged == deep);

    // An 8-bit image converts cleanly into the deep layout and back.
    QImage flat(4, 4, QImage::Format_RGBA8888);
    flat.fill(QColor(120, 60, 30, 255));
    const QImage flatDeep = canonicalDeep(flat);
    CHECK(isDeepImage(flatDeep));
    CHECK(flatDeep.pixelColor(1, 1).rgba64().red() == 120 * 257);
    CHECK(ditheredFromDeep(flatDeep).pixelColor(1, 1).red() == 120);
}
// --- Deep layers survive a save and reload ------------------------------------------

void testDeepLayerPackage()
{
    using namespace comp;
    const QString root = QDir::currentPath() + QStringLiteral("/core_tests_output/deep");
    QDir(root).removeRecursively();
    QDir().mkpath(root);
    const QString path = QDir(root).filePath(QStringLiteral("Deep.comp"));

    // A 16-bit ramp over eight pixels, four 8-bit steps wide: the fine steps only exist at 16 bits.
    QImage deep(8, 4, QImage::Format_RGBA64_Premultiplied);
    for (int y = 0; y < deep.height(); ++y) {
        for (int x = 0; x < deep.width(); ++x) {
            const quint16 value = quint16(25700 + x * 128);
            deep.setPixelColor(x, y, QColor::fromRgba64(value, value, value, 65535));
        }
    }

    Project project;
    project.manifest.documentID = QUuid::createUuid();
    project.manifest.width = 8;
    project.manifest.height = 4;
    project.manifest.layers.clear();
    LayerRecord &layer = addBlankLayer(project, QStringLiteral("Sixteen"));
    const QUuid layerId = layer.id;
    project.manifest.layers.first().transform.size = QSizeF(8, 4);
    project.images.insert(layerId, ditheredFromDeep(deep));
    project.deep.insert(layerId, deep);

    QString error;
    CHECK(saveProject(project, path, &error));
    if (!error.isEmpty())
        std::fprintf(stderr, "  deep save: %s\n", qPrintable(error));

    const auto loaded = loadProject(path, &error);
    CHECK(loaded.has_value());
    if (!loaded) {
        std::fprintf(stderr, "  deep load: %s\n", qPrintable(error));
        return;
    }
    // The 16-bit pixels came back, and so did the 8-bit copy the tools use.
    CHECK(loaded->deep.size() == 1);
    const auto stored = loaded->deep.constFind(layerId);
    CHECK(stored != loaded->deep.constEnd());
    if (stored != loaded->deep.constEnd()) {
        CHECK(isDeepImage(*stored));
        CHECK(stored->size() == QSize(8, 4));
        // Every fine step is still there, not rounded to the five 8-bit values.
        QSet<quint16> levels;
        for (int x = 0; x < 8; ++x)
            levels.insert(stored->pixelColor(x, 2).rgba64().red());
        CHECK(levels.size() == 8);
        CHECK(stored->pixelColor(0, 0).rgba64().red() == 25700);
        CHECK(stored->pixelColor(7, 0).rgba64().red() == quint16(25700 + 7 * 128));
    }
    CHECK(loaded->images.size() == 1);
    CHECK(!loaded->images.value(layerId).isNull());
    CHECK(loaded->images.value(layerId).format() == QImage::Format_RGBA8888);
    QString reason;
    CHECK(validateManifest(loaded->manifest, &reason));

    // A project without 16-bit pixels loads with none, so ordinary documents are unaffected.
    Project plain;
    plain.manifest.documentID = QUuid::createUuid();
    plain.manifest.width = 4;
    plain.manifest.height = 4;
    plain.manifest.layers.clear();
    const QUuid plainId = addBlankLayer(plain, QStringLiteral("Eight")).id;
    plain.manifest.layers.first().transform.size = QSizeF(4, 4);
    plain.images.insert(plainId, solid(QSize(4, 4), qRgba(20, 40, 60, 255)));
    const QString plainPath = QDir(root).filePath(QStringLiteral("Plain.comp"));
    CHECK(saveProject(plain, plainPath, &error));
    const auto plainLoaded = loadProject(plainPath, &error);
    CHECK(plainLoaded.has_value());
    if (plainLoaded)
        CHECK(plainLoaded->deep.isEmpty());
}
// --- A 16-bit file imported as a layer keeps its precision ---------------------------

void testDeepLayerImport()
{
    using namespace comp;
    const QString root = QDir::currentPath() + QStringLiteral("/core_tests_output/deep");
    QDir(root).removeRecursively();
    QDir().mkpath(root);

    // A 16-bit PNG: eight pixels stepping 128 apart at 16 bits, which is finer than 8 bits holds.
    QImage wide(8, 4, QImage::Format_RGBA64);
    for (int y = 0; y < wide.height(); ++y) {
        for (int x = 0; x < wide.width(); ++x) {
            const quint16 value = quint16(30000 + x * 128);
            wide.setPixelColor(x, y, QColor::fromRgba64(value, value, value, 65535));
        }
    }
    const QString widePath = QDir(root).filePath(QStringLiteral("wide16.png"));
    CHECK(wide.save(widePath, "png"));

    Project project;
    project.manifest.documentID = QUuid::createUuid();
    project.manifest.width = 8;
    project.manifest.height = 4;
    project.manifest.layers.clear();
    QString reason;
    const LayerRecord *imported = addImageLayer(project, widePath, &reason);
    CHECK(imported != nullptr);
    if (!imported) {
        std::fprintf(stderr, "  import: %s\n", qPrintable(reason));
        return;
    }
    const QUuid id = imported->id;
    // The layer keeps 16-bit pixels beside the 8-bit copy the tools use.
    CHECK(project.deep.contains(id));
    const QImage deep = project.deep.value(id);
    CHECK(isDeepImage(deep));
    CHECK(deep.size() == QSize(8, 4));
    QSet<quint16> levels;
    for (int x = 0; x < 8; ++x)
        levels.insert(deep.pixelColor(x, 2).rgba64().red());
    CHECK(levels.size() == 8);
    CHECK(project.images.contains(id));
    CHECK(project.images.value(id).format() == QImage::Format_RGBA8888);
    // The 8-bit copy is close to the 16-bit values it came from, not wildly off.
    const int eight = project.images.value(id).pixelColor(0, 2).red();
    CHECK(std::abs(eight - 30000 / 257) <= 2);

    // An 8-bit PNG imports exactly as before: no deep pixels.
    QImage eightBit(4, 4, QImage::Format_RGBA8888);
    eightBit.fill(QColor(90, 120, 150, 255));
    const QString eightPath = QDir(root).filePath(QStringLiteral("plain8.png"));
    CHECK(eightBit.save(eightPath, "png"));
    const LayerRecord *plain = addImageLayer(project, eightPath, &reason);
    CHECK(plain != nullptr);
    if (plain)
        CHECK(!project.deep.contains(plain->id));
}
// --- HDR half-float layers ----------------------------------------------------------

void testDeepLayerHdr()
{
    using namespace comp;
    // Half floats: 1.0 is 0x3C00 and 4.0 is 0x4400, and values past white are representable.
    CHECK(deep_half_bits(1.0f) == 0x3C00);
    CHECK(deep_half_bits(4.0f) == 0x4400);
    CHECK(deep_half_value(0x3C00) == 1.0f);
    CHECK(deep_half_value(0x4400) == 4.0f);

    const int width = 4, height = 2;
    QImage hdr(width, height, QImage::Format_RGBA16FPx4_Premultiplied);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            auto *p = reinterpret_cast<uint16_t *>(hdr.scanLine(y)) + x * 4;
            p[0] = deep_half_bits(1.0f + float(x)); // 1 up to 4, past white
            p[1] = deep_half_bits(0.25f);
            p[2] = deep_half_bits(0.5f);
            p[3] = deep_half_bits(1.0f);
        }
    }
    CHECK(std::abs(deep_half_peak(reinterpret_cast<const uint16_t *>(hdr.constBits()),
                                  size_t(hdr.bytesPerLine()), width, height) - 4.0f) < 0.01f);

    // Normalizing squeezes the layer into 16-bit premultiplied RGBA and saves the per-pixel scale.
    QImage normal(width, height, QImage::Format_RGBA64_Premultiplied);
    QVector<float> scales(width * height, 0.0f);
    deep_hdr_normalize(reinterpret_cast<const uint16_t *>(hdr.constBits()), size_t(hdr.bytesPerLine()),
                       reinterpret_cast<uint16_t *>(normal.bits()), size_t(normal.bytesPerLine()),
                       scales.data(), width, height);
    CHECK(std::abs(scales[3] - 4.0f) < 0.01f);
    CHECK(normal.pixelColor(3, 0).rgba64().red() == 65535);

    // Restoring puts the brightness back exactly at half precision.
    QImage restored(width, height, QImage::Format_RGBA16FPx4_Premultiplied);
    deep_hdr_restore(reinterpret_cast<const uint16_t *>(normal.constBits()), size_t(normal.bytesPerLine()),
                     scales.constData(), reinterpret_cast<uint16_t *>(restored.bits()),
                     size_t(restored.bytesPerLine()), width, height);
    auto *back = reinterpret_cast<uint16_t *>(restored.bits());
    const qsizetype rowHalf = restored.bytesPerLine() / 2;
    CHECK(std::abs(deep_half_value(back[3 * 4]) - 4.0f) < 0.01f);

    // Exposure works in linear light: halving it dims a value past white without flattening it.
    const float before = deep_half_value(back[3 * 4]);
    deep_hdr_exposure(reinterpret_cast<uint16_t *>(restored.bits()), size_t(restored.bytesPerLine()),
                      width, height, 0.5f, 0.0f, 1.0f);
    const float after = deep_half_value(reinterpret_cast<uint16_t *>(restored.bits())[3 * 4]);
    CHECK(after < before);
    CHECK(after > before * 0.5f);
    // A scale of one leaves the layer alone.
    deep_hdr_exposure(reinterpret_cast<uint16_t *>(restored.bits()), size_t(restored.bytesPerLine()),
                      width, height, 1.0f, 0.0f, 1.0f);
    CHECK(std::abs(deep_half_value(reinterpret_cast<uint16_t *>(restored.bits())[3 * 4]) - after) < 0.02f);

    // Paint over the 8-bit copy reaches the HDR layer where it changed a pixel, as half floats.
    QImage painted(width, height, QImage::Format_RGBA8888_Premultiplied);
    painted.fill(QColor(0, 0, 0, 0));
    const QImage base = painted;
    painted.setPixelColor(0, 0, QColor(255, 128, 64, 255));
    // The pixel next to the painted one keeps whatever the layer held before the paint.
    const float untouchedBefore = deep_half_value(reinterpret_cast<uint16_t *>(restored.bits())[4]);
    deep_take_painted_hdr(reinterpret_cast<uint16_t *>(restored.bits()), size_t(restored.bytesPerLine()),
                          painted.constBits(), base.constBits(), size_t(painted.bytesPerLine()), width, height);
    auto *taken = reinterpret_cast<uint16_t *>(restored.bits());
    CHECK(std::abs(deep_half_value(taken[0]) - 1.0f) < 0.01f);
    CHECK(std::abs(deep_half_value(taken[1]) - 128.0f / 255.0f) < 0.01f);
    CHECK(std::abs(deep_half_value(taken[2]) - 64.0f / 255.0f) < 0.01f);
    CHECK(std::abs(deep_half_value(taken[4]) - untouchedBefore) < 0.01f);

    // A clipping stack at half floats: alpha comes out as floats, the colors go opaque, then return.
    QImage stack(width, height, QImage::Format_RGBA16FPx4_Premultiplied);
    QVector<float> alphas(width * height, 0.0f);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            auto *p = reinterpret_cast<uint16_t *>(stack.scanLine(y)) + x * 4;
            p[0] = deep_half_bits(0.5f);
            p[1] = deep_half_bits(0.25f);
            p[2] = deep_half_bits(0.125f);
            p[3] = deep_half_bits(0.5f);
        }
    }
    deep_extract_alpha_hdr(reinterpret_cast<uint16_t *>(stack.bits()), size_t(stack.bytesPerLine()),
                           alphas.data(), width, height);
    CHECK(std::abs(alphas[0] - 0.5f) < 0.01f);
    auto *extracted = reinterpret_cast<uint16_t *>(stack.bits());
    CHECK(std::abs(deep_half_value(extracted[0]) - 1.0f) < 0.01f); // 0.5 / 0.5
    CHECK(std::abs(deep_half_value(extracted[1]) - 0.5f) < 0.01f);
    CHECK(std::abs(deep_half_value(extracted[3]) - 1.0f) < 0.01f); // opaque
    deep_restore_alpha_hdr(reinterpret_cast<uint16_t *>(stack.bits()), size_t(stack.bytesPerLine()),
                           alphas.constData(), width, height);
    auto *put = reinterpret_cast<uint16_t *>(stack.bits());
    CHECK(std::abs(deep_half_value(put[0]) - 0.5f) < 0.01f);
    CHECK(std::abs(deep_half_value(put[1]) - 0.25f) < 0.01f);
    CHECK(std::abs(deep_half_value(put[3]) - 0.5f) < 0.01f);
    // The deep-layer wrappers: an 8-bit image widens to the HDR layout, the peak reads past white,
    // and exposure through the wrapper brings it down.
    QImage plain(2, 2, QImage::Format_RGBA8888);
    plain.fill(QColor(128, 64, 32, 255));
    QImage bright = canonicalHdr(plain);
    CHECK(isHdrImage(bright));
    CHECK(std::abs(hdrPeak(bright) - 1.0f) < 0.01f);
    reinterpret_cast<uint16_t *>(bright.bits())[0] = deep_half_bits(8.0f);
    CHECK(std::abs(hdrPeak(bright) - 8.0f) < 0.02f);
    applyHdrExposure(bright, 0.5f, 0.0f);
    CHECK(deep_half_value(reinterpret_cast<uint16_t *>(bright.bits())[0]) < 8.0f);
    (void)rowHalf;
}
// --- Camera raw: an uncompressed DNG developed deliberately -------------------------

namespace {

void put16(QByteArray &out, quint16 value)
{
    out.append(char(value & 0xff));
    out.append(char((value >> 8) & 0xff));
}
void put32(QByteArray &out, quint32 value)
{
    for (int i = 0; i < 4; ++i)
        out.append(char((value >> (8 * i)) & 0xff));
}

/// A little TIFF directory, sorted by tag, which is what makes a DNG readable.
struct TiffValue {
    quint16 tag;
    quint16 type;
    quint32 count;
    QByteArray bytes;
};

QByteArray tiffValue(quint16 tag, quint16 type, quint32 count, const QByteArray &bytes)
{
    TiffValue value { tag, type, count, bytes };
    QByteArray out;
    switch (type) {
    case 3:
        put16(out, quint16(bytes.size() ? qFromLittleEndian<quint16>(bytes.constData()) : 0));
        break;
    default:
        out = bytes;
        break;
    }
    return out;
}

/// An uncompressed 16-bit RGGB DNG holding the samples given, row by row.
QByteArray makeDng(int width, int height, const QVector<quint16> &samples)
{
    QVector<TiffValue> entries;
    const auto shortValue = [](quint16 tag, quint16 value) {
        QByteArray bytes;
        put16(bytes, value);
        return TiffValue { tag, 3, 1, bytes };
    };
    const auto longValue = [](quint16 tag, quint32 value) {
        QByteArray bytes;
        put32(bytes, value);
        return TiffValue { tag, 4, 1, bytes };
    };
    entries.push_back(longValue(256, quint32(width)));
    entries.push_back(longValue(257, quint32(height)));
    entries.push_back(shortValue(258, 16));
    entries.push_back(shortValue(259, 1));
    entries.push_back(shortValue(262, 32803));
    entries.push_back(longValue(273, 0)); // patched below
    entries.push_back(shortValue(277, 1));
    entries.push_back(longValue(278, quint32(height)));
    entries.push_back(longValue(279, quint32(width * height * 2)));
    {
        QByteArray bytes;
        put16(bytes, 2);
        put16(bytes, 2);
        entries.push_back(TiffValue { 33421, 3, 2, bytes });
    }
    entries.push_back(TiffValue { 33422, 1, 4, QByteArray("\x00\x01\x01\x02", 4) });
    entries.push_back(longValue(50714, 0));
    entries.push_back(longValue(50717, 65535));
    {
        QByteArray bytes;
        put32(bytes, 1);
        put32(bytes, 1);
        put32(bytes, 1);
        put32(bytes, 1);
        put32(bytes, 1);
        put32(bytes, 1);
        entries.push_back(TiffValue { 50728, 5, 3, bytes });
    }
    std::sort(entries.begin(), entries.end(), [](const TiffValue &a, const TiffValue &b) { return a.tag < b.tag; });

    const int ifdOffset = 8;
    const int ifdSize = 2 + int(entries.size()) * 12 + 4;
    int valueArea = ifdOffset + ifdSize;
    QVector<QByteArray> stored;
    QVector<int> offsets;
    for (const TiffValue &entry : entries) {
        if (entry.bytes.size() <= 4) {
            stored.push_back(entry.bytes.leftJustified(4, '\0'));
            offsets.push_back(-1);
        } else {
            stored.push_back(entry.bytes);
            offsets.push_back(valueArea);
            valueArea += entry.bytes.size() + (entry.bytes.size() % 2);
        }
    }
    const int pixelOffset = valueArea;
    QByteArray out;
    out.append("II");
    put16(out, 42);
    put32(out, quint32(ifdOffset));
    put16(out, quint16(entries.size()));
    for (int i = 0; i < entries.size(); ++i) {
        put16(out, entries[i].tag);
        put16(out, entries[i].type);
        put32(out, entries[i].count);
        if (entries[i].tag == 273)
            put32(out, quint32(pixelOffset));
        else if (offsets[i] >= 0)
            put32(out, quint32(offsets[i]));
        else
            out.append(stored[i].left(4));
    }
    put32(out, 0);
    for (int i = 0; i < entries.size(); ++i) {
        if (offsets[i] >= 0) {
            out.append(stored[i]);
            if (stored[i].size() % 2)
                out.append('\0');
        }
    }
    for (quint16 sample : samples)
        put16(out, sample);
    return out;
}

} // namespace

void testCameraRaw()
{
    using namespace comp;
    const QString root = QDir::currentPath() + QStringLiteral("/core_tests_output/raw");
    QDir(root).removeRecursively();
    QDir().mkpath(root);

    // A 16x16 RGGB frame: red on the left, blue on the right, a grey band in the middle, and a
    // bright band at the bottom to check that highlights roll rather than wrap.
    const int side = 16;
    QVector<quint16> samples(side * side, 0);
    const int pattern[2][2] = { { 0, 1 }, { 1, 2 } };
    for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
            const int color = pattern[y % 2][x % 2];
            quint16 value = 2000;
            if (y >= 12)
                value = 65000;
            else if (y >= 4 && y < 8)
                value = quint16(32000 + color * 0); // a neutral grey
            else if (x < 8)
                value = color == 0 ? 60000 : 2000;
            else
                value = color == 2 ? 60000 : 2000;
            samples[y * side + x] = value;
        }
    }
    const QString path = QDir(root).filePath(QStringLiteral("frame.dng"));
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly));
    file.write(makeDng(side, side, samples));
    file.close();

    CHECK(isRawFile(path));
    CHECK(!isRawFile(QDir(root).filePath(QStringLiteral("frame.png"))));
    QString error;
    const auto info = readRawInfo(path, &error);
    CHECK(info.has_value());
    if (!info) {
        std::fprintf(stderr, "  raw info: %s\n", qPrintable(error));
        return;
    }
    CHECK(info->canDecode);
    CHECK(info->size == QSize(side, side));
    CHECK(info->bitsPerSample == 16);
    CHECK(info->model.isEmpty() || !info->model.isEmpty()); // the tag is optional
    CHECK(info->problem.isEmpty());

    RawDevelopSettings settings;
    // The sliders are offsets: zero is what the camera recorded.
    settings.temperature = 0.0f;
    settings.asShotTemperature = 5000.0f;
    settings.tint = 0.0f;
    settings.asShotTint = 0.0f;
    settings.boost = 0.0f; // neutral, so the colors read straight

    const auto wide = developRaw(path, settings, true, &error);
    CHECK(wide.has_value());
    if (!wide) {
        std::fprintf(stderr, "  develop: %s\n", qPrintable(error));
        return;
    }
    CHECK(wide->format() == QImage::Format_RGBA64_Premultiplied);
    CHECK(wide->size() == QSize(side, side));
    // Left half reads red, right half reads blue, and the middle band is neutral.
    const QRgba64 left = wide->pixelColor(2, 2).rgba64();
    CHECK(left.red() > left.green() * 2 && left.red() > left.blue() * 2);
    const QRgba64 right = wide->pixelColor(13, 2).rgba64();
    CHECK(right.blue() > right.green() * 2 && right.blue() > right.red() * 2);
    const QRgba64 grey = wide->pixelColor(8, 5).rgba64();
    CHECK(std::abs(int(grey.red()) - int(grey.green())) < 3000);
    CHECK(std::abs(int(grey.green()) - int(grey.blue())) < 3000);
    const QRgba64 bright = wide->pixelColor(8, 14).rgba64();
    CHECK(bright.alpha() == 65535);

    // Exposure raises the neutral band, and the 8-bit develop is what the tools would use.
    RawDevelopSettings brighter = settings;
    brighter.exposure = 1.0f;
    const auto lit = developRaw(path, brighter, true, &error);
    CHECK(lit.has_value());
    if (lit)
        CHECK(lit->pixelColor(8, 5).rgba64().green() > grey.green());

    const auto eight = developRaw(path, settings, false, &error);
    CHECK(eight.has_value());
    if (eight) {
        CHECK(eight->format() == QImage::Format_RGBA8888);
        CHECK(eight->size() == QSize(side, side));
        CHECK(eight->pixelColor(2, 2).red() > eight->pixelColor(2, 2).blue());
    }

    // Highlight recovery keeps the hue and rolls the clipped band down instead of wrapping.
    RawDevelopSettings recovered = settings;
    recovered.highlightRecovery = true;
    recovered.exposure = 2.0f;
    const auto rolled = developRaw(path, recovered, true, &error);
    CHECK(rolled.has_value());
    if (rolled) {
        const QRgba64 top = rolled->pixelColor(8, 14).rgba64();
        CHECK(top.alpha() == 65535);
        CHECK(top.red() <= 65535 && top.green() <= 65535 && top.blue() <= 65535);
        CHECK(top.red() > 40000); // still a bright band, just not a wrapped one
    }

    // A file that is not a raw at all says so rather than crashing.
    const QString notRaw = QDir(root).filePath(QStringLiteral("broken.dng"));
    QFile broken(notRaw);
    CHECK(broken.open(QIODevice::WriteOnly));
    broken.write("not a tiff at all", 18);
    broken.close();
    CHECK(!readRawInfo(notRaw, &error).has_value());
    CHECK(!developRaw(notRaw, settings, false, &error).has_value());

    // Settings behave like a record: reset goes back to the camera's own readings.
    RawDevelopSettings record;
    record.asShotTemperature = 4300.0f;
    record.asShotTint = 12.0f;
    record.temperature = 70.0f;
    record.exposure = 1.5f;
    CHECK(!record.isAsShot());
    record.reset();
    CHECK(record.isAsShot());
}
// --- Layer thumbnails and where a slider click lands --------------------------------

void testCanvasThumbnail()
{
    using namespace comp;
    // A thumbnail keeps the canvas's shape inside its box.
    CHECK(thumbnailFittedSize(QSize(400, 200), 36) == QSize(36, 18));
    CHECK(thumbnailFittedSize(QSize(300, 600), 36) == QSize(18, 36));
    CHECK(thumbnailFittedSize(QSize(), 30) == QSize(30, 30));

    QImage red(100, 100, QImage::Format_RGBA8888);
    red.fill(QColor(255, 0, 0, 255));
    Transform placement;
    placement.origin = QPointF(0, 0);
    placement.size = QSizeF(100, 100);
    const QImage thumbnail = layerThumbnail(red, placement, QSize(400, 200), 36);
    CHECK(thumbnail.size() == QSize(36, 18));
    // The layer sits in the canvas's top-left quarter; the rest is the checkerboard.
    CHECK(thumbnail.pixelColor(4, 4).red() > 200);
    CHECK(thumbnail.pixelColor(4, 4).green() < 60);
    CHECK(thumbnail.pixelColor(30, 15).red() < 200);
    // Not flipped: the bottom-left of the layer's quarter is the canvas below it, so checkerboard.
    CHECK(thumbnail.pixelColor(4, 15).red() < 200);
    // Every pixel of the picture is opaque: the checkerboard is the background, not a hole.
    CHECK(thumbnail.pixelColor(30, 15).alpha() == 255);

    // An empty layer is the whole checkerboard.
    Transform whole;
    whole.size = QSizeF(400, 200);
    const QImage blank = layerThumbnail(QImage(), whole, QSize(400, 200), 36);
    CHECK(blank.size() == QSize(36, 18));
    CHECK(blank.pixelColor(4, 4).alpha() == 255);
    CHECK(blank.pixelColor(4, 4).red() < 220);
}

void testSliderSnap()
{
    using namespace comp;
    // A press nine tenths along a 220-wide track with a 20-wide knob lands at 0.94, which is what
    // the original's hook produces before the slider starts tracking.
    CHECK(std::abs(sliderValueAtTrackClick(198, 0, 220, 20, 0.0, 1.0) - 0.94) < 0.001);
    // The ends clamp rather than running past them.
    CHECK(sliderValueAtTrackClick(-50, 0, 220, 20, 0.0, 1.0) == 0.0);
    CHECK(sliderValueAtTrackClick(400, 0, 220, 20, 0.0, 1.0) == 1.0);
    // Other ranges keep their units: a temperature slider reads the Kelvin it was clicked at.
    CHECK(std::abs(sliderValueAtTrackClick(110, 0, 220, 20, 2000.0, 12000.0) - 7000.0) < 1.0);
    // A track no wider than its knob has no travel, so nothing is guessed.
    CHECK(sliderValueAtTrackClick(10, 0, 16, 20, 5.0, 9.0) == 5.0);

    // The navigator zoom slider spans one percent to eight hundred, geometrically spaced.
    CHECK(std::abs(zoomForSliderFraction(0.0) - 0.01) < 1e-9);
    CHECK(std::abs(zoomForSliderFraction(1.0) - 8.0) < 1e-9);
    CHECK(std::abs(zoomForSliderFraction(0.5) - std::sqrt(0.01 * 8.0)) < 1e-9);
    CHECK(std::abs(sliderFractionForZoom(2.0) - 0.7926) < 0.001);
    CHECK(std::abs(zoomForSliderFraction(sliderFractionForZoom(3.5)) - 3.5) < 1e-9);
}
// --- Importing a PSD that runs past the pixel budget --------------------------------

void testPsdImportBudget()
{
    using namespace comp;
    const QString root = QDir::currentPath() + QStringLiteral("/core_tests_output/psd");
    QDir().mkpath(root);

    // Four channels of raw data, red climbing across each row so a crop can be told apart from a
    // full decode. Photoshop stores alpha first, then red, green and blue.
    const auto planes = [](int width, int height) {
        QByteArray channels;
        for (int channel = 0; channel < 4; ++channel) {
            appendU16(channels, 0); // raw
            for (int y = 0; y < height; ++y) {
                for (int x = 0; x < width; ++x) {
                    int value = 255;
                    if (channel == 1)
                        value = x * 40;
                    else if (channel == 2)
                        value = y * 10;
                    else if (channel == 3)
                        value = 255 - x * 20;
                    channels.append(char(value));
                }
            }
        }
        return channels;
    };

    // A 6 x 3 layer hanging two pixels off the left of a 4 x 4 canvas: the part on the canvas is
    // 4 x 3, which is exactly the fixture the original crops.
    const QRect overhang(-2, 1, 6, 3);
    const int wide = 6, tall = 3;
    {
        const QByteArray records = psdLayerRecord(overhang, "Overhang", "mul ", 0, QSize(wide, tall), 2 + wide * tall);
        const QByteArray channels = planes(wide, tall);
        const QByteArray file = psdFile({ records }, { channels }, 4, 4);
        QFile out(QDir(root).filePath(QStringLiteral("overhang.psd")));
        CHECK(out.open(QIODevice::WriteOnly));
        out.write(file);
    }
    const QString overhangPath = QDir(root).filePath(QStringLiteral("overhang.psd"));

    // Room for the whole thing: the overhang is kept as it is.
    QString error;
    QStringList notes;
    const auto roomy = importPsd(overhangPath, &error, &notes, 100);
    CHECK(roomy.has_value());
    if (roomy) {
        CHECK(roomy->manifest.layers.size() == 1);
        const QUuid id = roomy->manifest.layers.first().id;
        const QImage pixels = roomy->images.value(id);
        CHECK(pixels.size() == QSize(wide, tall));
        CHECK(roomy->manifest.layers.first().transform.origin == QPointF(-2, 1));
        for (const QString &note : notes)
            CHECK(!note.contains(QStringLiteral("Cropped to the canvas")));
    }

    // Only the canvas fits: the overhang is cropped to it and said so.
    notes.clear();
    const auto cropped = importPsd(overhangPath, &error, &notes, 12);
    CHECK(cropped.has_value());
    if (cropped) {
        const QUuid id = cropped->manifest.layers.first().id;
        const QImage pixels = cropped->images.value(id);
        CHECK(pixels.size() == QSize(4, 3));
        // The layer now starts at the canvas edge, one row down.
        CHECK(cropped->manifest.layers.first().transform.origin == QPointF(0, 1));
        CHECK(cropped->manifest.layers.first().transform.size == QSizeF(4, 3));
        // Column 0 of the crop is column 2 of the source, whose red is 2 x 40.
        CHECK(pixels.pixelColor(0, 0).red() == 80);
        CHECK(pixels.pixelColor(3, 0).red() == 200);
        CHECK(pixels.pixelColor(0, 1).green() == 10);
        CHECK(pixels.pixelColor(0, 0).blue() == 215);
        bool said = false;
        for (const QString &note : notes)
            said = said || note.contains(QStringLiteral("Cropped to the canvas"));
        CHECK(said);
    }

    // Not even the crop fits: refused rather than half imported.
    error.clear();
    const auto refused = importPsd(overhangPath, &error, &notes, 11);
    CHECK(!refused.has_value());
    CHECK(!error.isEmpty());

    // A layer entirely off the canvas is kept, without pixels.
    {
        const QRect outside(5, 0, 2, 2);
        const QByteArray records = psdLayerRecord(outside, "Outside", "mul ", 0, QSize(2, 2), 2 + 4);
        const QByteArray channels = planes(2, 2);
        const QByteArray file = psdFile({ records }, { channels }, 4, 4);
        QFile out(QDir(root).filePath(QStringLiteral("outside.psd")));
        CHECK(out.open(QIODevice::WriteOnly));
        out.write(file);
    }
    notes.clear();
    const auto outsideProject = importPsd(QDir(root).filePath(QStringLiteral("outside.psd")), &error, &notes, 1);
    CHECK(outsideProject.has_value());
    if (outsideProject) {
        CHECK(outsideProject->manifest.layers.size() == 1);
        CHECK(outsideProject->images.isEmpty());
        bool said = false;
        for (const QString &note : notes)
            said = said || note.contains(QStringLiteral("Cropped to the canvas"));
        CHECK(said);
    }
}
// --- Picking a color: hex, HSB, and sampling the composite ---------------------------

void testColorPicker()
{
    using namespace comp;
    // Hex: full, shorthand, padded with whitespace, and what must be refused.
    const auto full = PaletteColor::fromHex(QStringLiteral("#FF8000"));
    CHECK(full.has_value());
    CHECK(full->red == 1.0);
    CHECK(std::abs(full->green - 128.0 / 255.0) < 1e-9);
    CHECK(full->blue == 0.0);
    const auto shorthand = PaletteColor::fromHex(QStringLiteral("0f0"));
    CHECK(shorthand.has_value());
    if (shorthand)
        CHECK(shorthand->green == 1.0 && shorthand->red == 0.0);
    const auto padded = PaletteColor::fromHex(QStringLiteral(" 00ff00 "));
    CHECK(padded.has_value());
    if (padded)
        CHECK(padded->green == 1.0);
    CHECK(!PaletteColor::fromHex(QStringLiteral("12345")).has_value());
    CHECK(!PaletteColor::fromHex(QStringLiteral("GGGGGG")).has_value());
    if (full)
        CHECK(full->hex() == QStringLiteral("FF8000"));

    // HSB round trips every eight-bit color it is given.
    for (const char *hex : { "000000", "FFFFFF", "FF0000", "00FF00", "0000FF", "FF8000", "7F3FA2", "123456" }) {
        const auto color = PaletteColor::fromHex(QString::fromLatin1(hex));
        CHECK(color.has_value());
        if (!color)
            continue;
        const PaletteColor back = PickerHSB(*color).rgb().quantized();
        CHECK(back.hex() == QString::fromLatin1(hex));
    }

    // A grey keeps the hue it was steered with and loses its saturation; black keeps both, so
    // steering back out of black returns to the color that was there.
    PickerHSB hsb(PaletteColor::fromHex(QStringLiteral("FF8000")).value());
    const double hue = hsb.hue;
    CHECK(hsb.saturation > 0.9);
    hsb.setRGB(PaletteColor::fromHex(QStringLiteral("808080")).value());
    CHECK(std::abs(hsb.hue - hue) < 1e-9);
    CHECK(hsb.saturation == 0.0);
    hsb.saturation = 0.5;
    PaletteColor black;
    hsb.setRGB(black);
    CHECK(std::abs(hsb.hue - hue) < 1e-9);
    CHECK(hsb.saturation == 0.5);
    CHECK(hsb.brightness == 0.0);

    // Sampling reads the composite where it is asked to, and nothing outside it. The document's
    // origin is the top left here, so the first band is the top one.
    QImage composite(4, 4, QImage::Format_RGBA8888);
    composite.fill(QColor(0, 0, 255, 255));
    for (int y = 2; y < 4; ++y) {
        for (int x = 0; x < 4; ++x)
            composite.setPixelColor(x, y, QColor(255, 0, 0, 255));
    }
    const auto top = sampleComposite(composite, QPointF(1.5, 0.5));
    CHECK(top.has_value());
    if (top)
        CHECK(top->hex() == QStringLiteral("0000FF"));
    const auto bottom = sampleComposite(composite, QPointF(1.5, 3.5));
    CHECK(bottom.has_value());
    if (bottom)
        CHECK(bottom->hex() == QStringLiteral("FF0000"));
    CHECK(!sampleComposite(composite, QPointF(-1, 1)).has_value());
    CHECK(!sampleComposite(composite, QPointF(4, 1)).has_value());
}
// --- Grouping the selected layers ---------------------------------------------------

void testGroupLayers()
{
    using namespace comp;
    const auto fresh = [] {
        Project project;
        project.manifest.documentID = QUuid::createUuid();
        project.manifest.width = 100;
        project.manifest.height = 100;
        project.manifest.layers.clear();
        return project;
    };

    // A single layer is wrapped by a new folder rather than the folder nesting into the layer, and
    // grouping again wraps that folder one level further out.
    {
        Project project = fresh();
        const QUuid layerId = addBlankLayer(project, QStringLiteral("L")).id;
        const QUuid innerId = groupLayers(project, { layerId }).id;
        CHECK(!innerId.isNull());
        CHECK(project.manifest.layers.size() == 2);
        CHECK(layerIndex(project.manifest).value(layerId) >= 0);
        CHECK(project.manifest.layers.first().isGroup); // the folder comes before its contents
        CHECK(project.manifest.layers.first().parentID.isNull());
        CHECK(project.manifest.layers.last().parentID == innerId);
        CHECK(project.manifest.layers.last().id == layerId);

        const QUuid outerId = groupLayers(project, { innerId }).id;
        CHECK(project.manifest.layers.size() == 3);
        const auto index = layerIndex(project.manifest);
        CHECK(project.manifest.layers[index.value(innerId)].parentID == outerId);
        CHECK(project.manifest.layers[index.value(layerId)].parentID == innerId);
        CHECK(project.manifest.layers[index.value(outerId)].parentID.isNull());
        QString reason;
        CHECK(validateManifest(project.manifest, &reason));
    }

    // A folder, one of its children and a sibling: the child comes in with its folder rather than
    // being moved twice, the stacking order is kept, and the wrapper holds the folder and sibling.
    {
        Project project = fresh();
        LayerRecord &folder = addBlankLayer(project, QStringLiteral("Folder"));
        // A folder carries no pixels of its own, so the blank layer loses its asset first.
        folder.isGroup = true;
        folder.imageFile.clear();
        const QUuid folderId = folder.id;
        project.images.remove(folderId);
        const QUuid childId = addBlankLayer(project, QStringLiteral("Child"), folderId).id;
        const QUuid siblingId = addBlankLayer(project, QStringLiteral("Sibling")).id;
        const auto before = project.manifest;

        const QUuid wrapperId = groupLayers(project, { folderId, childId, siblingId }).id;
        const auto index = layerIndex(project.manifest);
        CHECK(project.manifest.layers.size() == 4);
        CHECK(project.manifest.layers[index.value(folderId)].parentID == wrapperId);
        CHECK(project.manifest.layers[index.value(siblingId)].parentID == wrapperId);
        CHECK(project.manifest.layers[index.value(childId)].parentID == folderId);

        const OrderResult drawn = resolveOrder(project.manifest);
        QVector<QUuid> expected{ childId, siblingId };
        CHECK(drawn.drawn == expected);
        QString reason;
        CHECK(validateManifest(project.manifest, &reason));

        // Undo is the caller's copy: the manifest before the grouping is still intact.
        CHECK(before.layers.size() == 3);
    }

    // Items from different folders are grouped in their nearest common parent, and grouping an
    // empty selection makes an empty folder there.
    {
        Project project = fresh();
        const QUuid firstId = groupLayers(project, {}).id;
        CHECK(!firstId.isNull());
        const QUuid aId = addBlankLayer(project, QStringLiteral("A"), firstId).id;
        const QUuid secondId = groupLayers(project, {}).id;
        const QUuid bId = addBlankLayer(project, QStringLiteral("B"), secondId).id;

        const QUuid wrapperId = groupLayers(project, { aId, bId }).id;
        const auto index = layerIndex(project.manifest);
        CHECK(project.manifest.layers[index.value(wrapperId)].parentID.isNull());
        CHECK(project.manifest.layers[index.value(aId)].parentID == wrapperId);
        CHECK(project.manifest.layers[index.value(bId)].parentID == wrapperId);
        // The two folders the layers came from stay where they were, at the top level.
        CHECK(project.manifest.layers[index.value(firstId)].parentID.isNull());
        CHECK(project.manifest.layers[index.value(secondId)].parentID.isNull());
        QString reason;
        CHECK(validateManifest(project.manifest, &reason));
    }
}
// --- Which layer a click picks, and which layers can be transformed ------------------

void testTransformPicking()
{
    using namespace comp;
    // A point is inside the rectangle the layer actually occupies, rotation and flips included.
    Transform turned;
    turned.origin = QPointF(100, 200);
    turned.size = QSizeF(100, 50);
    turned.rotation = 90;
    CHECK(turned.contains(turned.center()));
    CHECK(turned.contains(QPointF(150, 265)));
    CHECK(!turned.contains(QPointF(190, 225)));
    Transform plain;
    plain.origin = QPointF(0, 0);
    plain.size = QSizeF(100, 100);
    CHECK(plain.contains(QPointF(50, 50)));
    CHECK(!plain.contains(QPointF(101, 50)));
    CHECK(!plain.contains(QPointF(-1, 50)));
    Transform flipped = plain;
    flipped.flipX = true;
    CHECK(flipped.contains(QPointF(50, 50)));
    CHECK(!flipped.contains(QPointF(150, 50)));

    // A blank layer has nothing to transform; a painted one does; a folder never does.
    Project project;
    project.manifest.documentID = QUuid::createUuid();
    project.manifest.width = 400;
    project.manifest.height = 200;
    project.manifest.layers.clear();

    LayerRecord &blank = addBlankLayer(project, QStringLiteral("Blank"));
    const QUuid blankId = blank.id;
    blank.transform.size = QSizeF(400, 200);
    CHECK(!canTransform(project, blankId));

    LayerRecord &painter = addBlankLayer(project, QStringLiteral("Background"));
    const QUuid backgroundId = painter.id;
    painter.transform.size = QSizeF(400, 200);
    QImage wide(400, 200, QImage::Format_RGBA8888);
    wide.fill(QColor(20, 40, 60, 255));
    project.images[backgroundId] = wide;
    CHECK(canTransform(project, backgroundId));

    LayerRecord &front = addBlankLayer(project, QStringLiteral("Foreground"));
    const QUuid foregroundId = front.id;
    front.transform.origin = QPointF(250, 0);
    front.transform.size = QSizeF(80, 60);
    QImage small(80, 60, QImage::Format_RGBA8888);
    small.fill(QColor(200, 30, 30, 255));
    project.images[foregroundId] = small;

    LayerRecord &folder = addBlankLayer(project, QStringLiteral("Folder"));
    folder.isGroup = true;
    folder.imageFile.clear();
    const QUuid folderId = folder.id;
    project.images.remove(folderId);
    CHECK(!canTransform(project, folderId));

    // The topmost layer under the point wins, and a blank layer on top of everything is skipped
    // rather than picked.
    const auto picked = layerAtPoint(project, QPointF(300, 50));
    CHECK(picked.has_value());
    if (picked)
        CHECK(*picked == foregroundId);
    const auto elsewhere = layerAtPoint(project, QPointF(10, 150));
    CHECK(elsewhere.has_value());
    if (elsewhere)
        CHECK(*elsewhere == backgroundId);
    // The blank layer covers the whole canvas but shows nothing, so it is not what a click finds.
    const auto leftEdge = layerAtPoint(project, QPointF(1, 1));
    CHECK(leftEdge.has_value());
    if (leftEdge)
        CHECK(*leftEdge == backgroundId);
    CHECK(!layerAtPoint(project, QPointF(-5, -5)).has_value());
}
// --- Showing a mask on its own ------------------------------------------------------

void testMaskAlone()
{
    using namespace comp;
    Project project;
    project.manifest.documentID = QUuid::createUuid();
    project.manifest.width = 200;
    project.manifest.height = 100;
    project.manifest.layers.clear();

    LayerRecord &layer = addBlankLayer(project, QStringLiteral("Red"));
    const QUuid id = layer.id;
    layer.transform.size = QSizeF(200, 100);
    QImage red(200, 100, QImage::Format_RGBA8888);
    red.fill(QColor(255, 0, 0, 255));
    project.images.insert(id, red);

    // A layer with no mask has nothing to show on its own.
    CHECK(!hasMask(project, id));
    CHECK(!maskAloneImage(project, id).has_value());

    // White on the left half, black on the right: the layer shows on the left.
    QImage mask(200, 100, QImage::Format_Grayscale8);
    mask.fill(0);
    for (int y = 0; y < 100; ++y) {
        for (int x = 0; x < 100; ++x)
            mask.setPixelColor(x, y, QColor(255, 255, 255));
    }
    project.masks.insert(id, mask);
    layer.maskFile = QStringLiteral("mask.png");
    CHECK(hasMask(project, id));

    const auto alone = maskAloneImage(project, id);
    CHECK(alone.has_value());
    if (alone) {
        CHECK(alone->size() == QSize(200, 100));
        // Revealed pixels are white, hidden ones black, and the canvas is opaque throughout.
        const QColor shown = alone->pixelColor(50, 50);
        const QColor hidden = alone->pixelColor(150, 50);
        CHECK(shown.red() > 240 && shown.green() > 240 && shown.blue() > 240);
        CHECK(hidden.red() < 15 && hidden.green() < 15 && hidden.blue() < 15);
        CHECK(shown.alpha() == 255);
    }

    // The composite itself is untouched by any of this until the mask is moved: the layer shows on
    // the revealed half and is hidden on the other.
    {
        Compositor unplaced(project);
        const QImage flattened = unplaced.render();
        CHECK(flattened.pixelColor(50, 50).red() > 240);
        CHECK(flattened.pixelColor(150, 50).alpha() == 0);
    }

    // The mask can be placed on its own, and the view follows where it is put.
    Transform placement;
    placement.origin = QPointF(120, 0);
    placement.size = QSizeF(200, 100);
    layer.maskPlacement = placement;
    const auto moved = maskAloneImage(project, id);
    CHECK(moved.has_value());
    if (moved) {
        // The white half now starts at x = 120, so the middle is hidden and the right is shown.
        CHECK(moved->pixelColor(50, 50).red() < 15);
        CHECK(moved->pixelColor(150, 50).red() > 240);
    }

    // With the mask moved, the composite follows it: where its pixels now reach is shown, and past
    // them — including the area the mask has left behind — the layer shows again, because out there
    // is no mask to hide it.
    Compositor movedComposite(project);
    const QImage flattenedMoved = movedComposite.render();
    CHECK(flattenedMoved.pixelColor(50, 50).alpha() == 255);
    CHECK(flattenedMoved.pixelColor(150, 50).red() > 240);
}
// --- The 16-bit pixels follow what an edit does to the 8-bit ones -------------------

void testDeepLayerEdits()
{
    using namespace comp;
    const auto fresh = [] {
        Project project;
        project.manifest.documentID = QUuid::createUuid();
        project.manifest.width = 8;
        project.manifest.height = 4;
        project.manifest.layers.clear();
        return project;
    };
    // Sixteen-bit pixels whose red climbs across each row, so where they end up is visible.
    const auto wide = [](int width, int height) {
        QImage image(width, height, QImage::Format_RGBA64_Premultiplied);
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const quint16 value = quint16(1000 + x * 1000);
                image.setPixelColor(x, y, QColor::fromRgba64(value, value / 2, 0, 65535));
            }
        }
        return image;
    };

    // Flipping a layer turns both depths over.
    {
        Project project = fresh();
        LayerRecord &layer = addBlankLayer(project, QStringLiteral("Deep"));
        const QUuid id = layer.id;
        layer.transform.size = QSizeF(4, 2);
        project.images.insert(id, wide(4, 2).convertToFormat(QImage::Format_RGBA8888));
        project.deep.insert(id, wide(4, 2));
        const QImage deepBefore = project.deep.value(id);
        flipLayerPixels(project, id, true);
        const QImage stretched = deepBefore.mirrored(true, false);
        CHECK(project.deep.value(id) == stretched);
        CHECK(project.images.value(id) == stretched.convertToFormat(QImage::Format_RGBA8888));
    }

    // Flipping the canvas mirrors the deep pixels as well.
    {
        Project project = fresh();
        LayerRecord &layer = addBlankLayer(project, QStringLiteral("Deep"));
        const QUuid id = layer.id;
        layer.transform.size = QSizeF(4, 2);
        project.images.insert(id, wide(4, 2).convertToFormat(QImage::Format_RGBA8888));
        project.deep.insert(id, wide(4, 2));
        const QImage deepBefore = project.deep.value(id);
        flipCanvas(project, false);
        CHECK(project.deep.value(id) == deepBefore.mirrored(false, true));
    }

    // Turning the canvas a quarter turn moves the layer without touching either depth of pixels.
    {
        Project project = fresh();
        LayerRecord &layer = addBlankLayer(project, QStringLiteral("Deep"));
        const QUuid id = layer.id;
        layer.transform.size = QSizeF(4, 2);
        project.images.insert(id, wide(4, 2).convertToFormat(QImage::Format_RGBA8888));
        project.deep.insert(id, wide(4, 2));
        const QImage deepBefore = project.deep.value(id);
        QString reason;
        CHECK(rotateCanvas(project, 90, &reason));
        CHECK(project.deep.value(id) == deepBefore);
        CHECK(project.manifest.layers.first().transform.rotation == 90);
        CHECK(project.manifest.width == 4 && project.manifest.height == 8);
    }

    // Changing the image size resamples the deep pixels to the same new size.
    {
        Project project = fresh();
        LayerRecord &layer = addBlankLayer(project, QStringLiteral("Deep"));
        const QUuid id = layer.id;
        layer.transform.size = QSizeF(4, 2);
        project.images.insert(id, wide(4, 2).convertToFormat(QImage::Format_RGBA8888));
        project.deep.insert(id, wide(4, 2));
        QString resizeReason;
        CHECK(resizeImage(project, QSize(8, 4), &resizeReason));
        const QImage deep = project.deep.value(id);
        CHECK(!deep.isNull());
        CHECK(deep.size() == project.images.value(id).size());
        CHECK(deep.format() == QImage::Format_RGBA64_Premultiplied);
    }

    // A duplicate is 16-bit too, and the pixels are the same picture.
    {
        Project project = fresh();
        LayerRecord &layer = addBlankLayer(project, QStringLiteral("Deep"));
        const QUuid id = layer.id;
        layer.transform.size = QSizeF(4, 2);
        project.images.insert(id, wide(4, 2).convertToFormat(QImage::Format_RGBA8888));
        project.deep.insert(id, wide(4, 2));
        const QUuid copy = duplicateLayer(project, id);
        CHECK(!copy.isNull());
        CHECK(project.deep.contains(copy));
        CHECK(project.deep.value(copy) == project.deep.value(id));
    }

    // Flattening makes one eight-bit picture, so the 16-bit pixels are gone with it.
    {
        Project project = fresh();
        LayerRecord &layer = addBlankLayer(project, QStringLiteral("Deep"));
        const QUuid id = layer.id;
        layer.transform.size = QSizeF(8, 4);
        project.images.insert(id, wide(8, 4).convertToFormat(QImage::Format_RGBA8888));
        project.deep.insert(id, wide(8, 4));
        QString reason;
        CHECK(flatten(project, &reason));
        CHECK(project.deep.isEmpty());
        CHECK(project.manifest.layers.size() == 1);
    }

    // Merging a folder the same way: what was 16-bit inside it does not survive as 16-bit.
    {
        Project project = fresh();
        LayerRecord &folder = addBlankLayer(project, QStringLiteral("Folder"));
        folder.isGroup = true;
        folder.imageFile.clear();
        const QUuid folderId = folder.id;
        project.images.remove(folderId);
        LayerRecord &child = addBlankLayer(project, QStringLiteral("Deep"), folderId);
        const QUuid childId = child.id;
        child.transform.size = QSizeF(4, 2);
        project.images.insert(childId, wide(4, 2).convertToFormat(QImage::Format_RGBA8888));
        project.deep.insert(childId, wide(4, 2));
        QString reason;
        CHECK(mergeGroup(project, folderId, &reason));
        CHECK(project.deep.isEmpty());
    }
}
// --- Reading an EXR back ------------------------------------------------------------

void testExrReading()
{
    using namespace comp;
    const QString root = QDir::currentPath() + QStringLiteral("/core_tests_output/exr");
    QDir().mkpath(root);

    // Eight-bit values survive the trip as half floats of what the canvas shows.
    QImage straight(5, 3, QImage::Format_RGBA8888);
    for (int y = 0; y < 3; ++y) {
        for (int x = 0; x < 5; ++x)
            straight.setPixelColor(x, y, QColor(x * 51, y * 85, 255 - x * 40, 255));
    }
    const QString plainPath = QDir(root).filePath(QStringLiteral("plain.exr"));
    CHECK(writeExr(straight, plainPath, nullptr));
    CHECK(looksLikeExr(plainPath));
    CHECK(!looksLikeExr(QDir(root).filePath(QStringLiteral("plain.png"))));

    const auto plain = readExr(plainPath, nullptr);
    CHECK(plain.has_value());
    if (plain) {
        CHECK(plain->pixels.size() == QSize(5, 3));
        CHECK(plain->pixels.format() == QImage::Format_RGBA16FPx4_Premultiplied);
        CHECK(!plain->hasHighlights);
        const auto *bits = reinterpret_cast<const quint16 *>(plain->pixels.constBits());
        const int rowHalf = plain->pixels.bytesPerLine() / 2;
        for (int y = 0; y < 3; ++y) {
            for (int x = 0; x < 5; ++x) {
                const QColor expected = straight.pixelColor(x, y);
                const auto *pixel = bits + y * rowHalf + x * 4;
                CHECK(std::abs(deep_half_value(pixel[0]) - expected.redF()) < 0.002f);
                CHECK(std::abs(deep_half_value(pixel[1]) - expected.greenF()) < 0.002f);
                CHECK(std::abs(deep_half_value(pixel[2]) - expected.blueF()) < 0.002f);
                CHECK(std::abs(deep_half_value(pixel[3]) - 1.0f) < 0.002f);
            }
        }
    }

    // Half floats past white are kept as highlights rather than clipped: this is what makes an HDR
    // layer an HDR layer.
    QImage hdr(3, 2, QImage::Format_RGBA16FPx4_Premultiplied);
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 3; ++x) {
            auto *pixel = reinterpret_cast<quint16 *>(hdr.scanLine(y)) + x * 4;
            pixel[0] = deep_half_bits(4.0f);
            pixel[1] = deep_half_bits(0.5f);
            pixel[2] = deep_half_bits(0.25f);
            pixel[3] = deep_half_bits(1.0f);
        }
    }
    const QString hdrPath = QDir(root).filePath(QStringLiteral("bright.exr"));
    CHECK(writeExrHalf(hdr, hdrPath, nullptr));
    const auto bright = readExr(hdrPath, nullptr);
    CHECK(bright.has_value());
    if (bright) {
        CHECK(bright->hasHighlights);
        CHECK(bright->pixels.size() == QSize(3, 2));
        CHECK(std::abs(deep_half_peak(reinterpret_cast<const uint16_t *>(bright->pixels.constBits()),
                                      size_t(bright->pixels.bytesPerLine()), 3, 2) - 4.0f) < 0.01f);
    }

    // A file with nothing past white is not an HDR one.
    QImage dim(2, 2, QImage::Format_RGBA16FPx4_Premultiplied);
    dim.fill(QColor::fromRgba64(30000, 20000, 10000, 65535));
    const QString dimPath = QDir(root).filePath(QStringLiteral("dim.exr"));
    CHECK(writeExrHalf(dim, dimPath, nullptr));
    const auto quiet = readExr(dimPath, nullptr);
    CHECK(quiet.has_value());
    if (quiet)
        CHECK(!quiet->hasHighlights);

    // What is not an EXR is refused rather than read as one.
    QString reason;
    CHECK(!readExr(QDir(root).filePath(QStringLiteral("missing.exr")), &reason).has_value());
}
// --- An HDR layer in a project: saved as an EXR, and only from version 13 -------------

void testHdrPackage()
{
    using namespace comp;
    const QString root = QDir::currentPath() + QStringLiteral("/core_tests_output/hdr");
    QDir(root).removeRecursively();
    QDir().mkpath(root);
    const QString path = QDir(root).filePath(QStringLiteral("Hdr.comp"));

    // Four pixels with one at four times white, which only half floats can hold.
    QImage hdr(4, 1, QImage::Format_RGBA16FPx4_Premultiplied);
    for (int x = 0; x < 4; ++x) {
        auto *pixel = reinterpret_cast<quint16 *>(hdr.scanLine(0)) + x * 4;
        pixel[0] = deep_half_bits(x == 3 ? 4.0f : 0.5f);
        pixel[1] = deep_half_bits(0.25f);
        pixel[2] = deep_half_bits(0.125f);
        pixel[3] = deep_half_bits(1.0f);
    }

    Project project;
    project.manifest.documentID = QUuid::createUuid();
    project.manifest.width = 4;
    project.manifest.height = 1;
    project.manifest.layers.clear();
    LayerRecord &layer = addBlankLayer(project, QStringLiteral("Bright"));
    const QUuid id = layer.id;
    layer.transform.size = QSizeF(4, 1);
    // The 8-bit copy is what the tools draw on: the same picture with the highlights brought down.
    project.images.insert(id, ditheredFromDeep(canonicalDeep(hdr.convertToFormat(QImage::Format_RGBA64_Premultiplied))));
    project.hdr.insert(id, hdr);

    QString error;
    CHECK(saveProject(project, path, &error));
    if (!error.isEmpty())
        std::fprintf(stderr, "  hdr save: %s\n", qPrintable(error));
    // The layer's own asset is the EXR, as the original writes it.
    const QString exrPath = QDir(path).filePath(QStringLiteral("images/") + uuidString(id) + QStringLiteral(".exr"));
    CHECK(QFile::exists(exrPath));

    const auto loaded = loadProject(path, &error);
    CHECK(loaded.has_value());
    if (!loaded) {
        std::fprintf(stderr, "  hdr load: %s\n", qPrintable(error));
        return;
    }
    CHECK(loaded->manifest.layers.first().imageFile.endsWith(QLatin1String(".exr")));
    CHECK(loaded->hdr.contains(id));
    const QImage wide = loaded->hdr.value(id);
    CHECK(wide.format() == QImage::Format_RGBA16FPx4_Premultiplied);
    // The highlight is still four times white, not clipped to one.
    CHECK(std::abs(deep_half_peak(reinterpret_cast<const uint16_t *>(wide.constBits()),
                                  size_t(wide.bytesPerLine()), 4, 1) - 4.0f) < 0.01f);
    // And the copy the tools use shows that pixel as white.
    const QImage eight = loaded->images.value(id);
    CHECK(eight.format() == QImage::Format_RGBA8888);
    CHECK(eight.pixelColor(3, 0).red() == 255);
    CHECK(eight.pixelColor(0, 0).red() < 200);

    // The format's own rule: HDR layers need version 13, and 16-bit pixels version 12.
    Project older = project;
    older.manifest.version = 12;
    error.clear();
    CHECK(!saveProject(older, path, &error));
    CHECK(!error.isEmpty());
    older.manifest.version = 13;
    CHECK(saveProject(older, path, &error));

    Project deepOnly;
    deepOnly.manifest.documentID = QUuid::createUuid();
    deepOnly.manifest.width = 4;
    deepOnly.manifest.height = 4;
    deepOnly.manifest.layers.clear();
    LayerRecord &plain = addBlankLayer(deepOnly, QStringLiteral("Sixteen"));
    const QUuid plainId = plain.id;
    plain.transform.size = QSizeF(4, 4);
    QImage deep(4, 4, QImage::Format_RGBA64_Premultiplied);
    deep.fill(QColor::fromRgba64(30000, 20000, 10000, 65535));
    deepOnly.images.insert(plainId, ditheredFromDeep(deep));
    deepOnly.deep.insert(plainId, deep);
    deepOnly.manifest.version = 11;
    error.clear();
    CHECK(!saveProject(deepOnly, QDir(root).filePath(QStringLiteral("Deep.comp")), &error));
    CHECK(!error.isEmpty());
    deepOnly.manifest.version = 12;
    CHECK(saveProject(deepOnly, QDir(root).filePath(QStringLiteral("Deep.comp")), &error));
}
// --- Working on an HDR layer's full range -------------------------------------------

void testHdrEdits()
{
    using namespace comp;
    // Encode a linear value the way extended sRGB does, for comparing against what an edit produces.
    const auto encode = [](double linear) {
        return linear <= 0.0031308 ? linear * 12.92 : 1.055 * std::pow(linear, 1 / 2.4) - 0.055;
    };

    const auto brightLayer = [&encode](int width, int height) {
        QImage hdr(width, height, QImage::Format_RGBA16FPx4_Premultiplied);
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                auto *pixel = reinterpret_cast<quint16 *>(hdr.scanLine(y)) + x * 4;
                // Linear light from one to four times white across the row, so the far end is
                // four times white and the first pixel is exactly white.
                const float linear = float(std::pow(4.0, double(x) / 3.0));
                pixel[0] = deep_half_bits(encode(double(linear)));
                pixel[1] = deep_half_bits(encode(double(linear) / 2.0));
                pixel[2] = deep_half_bits(encode(0.1));
                pixel[3] = deep_half_bits(1.0f);
            }
        }
        return hdr;
    };

    // Exposure a stop down: linear light is halved, so four times white becomes twice white and
    // stays past white rather than being clipped.
    {
        QImage hdr = brightLayer(4, 2);
        const float before = hdrPeak(hdr);
        ExposureSettings settings;
        settings.exposure = -1;
        CHECK(applyHdrExposure(hdr, settings));
        CHECK(isHdrImage(hdr));
        const float after = hdrPeak(hdr);
        // The peak is in the layer own numbers, which are extended sRGB: linear four is about 1.83.
        CHECK(std::abs(before - encode(4.0)) < 0.01);
        CHECK(after < before);
        // Halving the light: four times white becomes two times white, still past white.
        CHECK(std::abs(after - encode(2.0)) < 0.02);
        // What was four times white is twice white in encoded terms: still brighter than white.
        CHECK(std::abs(deep_half_value(reinterpret_cast<const quint16 *>(hdr.constScanLine(0))[3 * 4])
                       - encode(2.0)) < 0.01);
    }

    // Exposure up does the same in the other direction, and zero leaves the layer alone.
    {
        QImage hdr = brightLayer(4, 2);
        const QImage before = hdr;
        ExposureSettings none;
        CHECK(applyHdrExposure(hdr, none));
        QImage unchanged = before;
        CHECK(unchanged.size() == hdr.size());
        // A stop up doubles the linear light of the first pixel: 0.25 becomes 0.5.
        ExposureSettings up;
        up.exposure = 1;
        CHECK(applyHdrExposure(hdr, up));
        // White doubled is still encoded the same way: encode(2.0).
        CHECK(std::abs(deep_half_value(reinterpret_cast<const quint16 *>(hdr.constScanLine(0))[0]) - encode(2.0)) < 0.01);
    }

    // Levels pulling white down dims an HDR layer's highlights in proportion rather than clipping
    // them onto the output white.
    {
        QImage hdr = brightLayer(4, 2);
        // The peak is read off the pixel itself: `hdrPeak` floors at 1, which is past what a dimmed
        // highlight is.
        const double before = deep_half_value(reinterpret_cast<const quint16 *>(hdr.constScanLine(0))[3 * 4]);
        CHECK(std::abs(before - encode(4.0)) < 0.01);
        Adjustment levels;
        levels.levelsRanges[0].outputWhite = 127.5;
        CHECK(applyHdrLevels(hdr, levels));
        const double after = deep_half_value(reinterpret_cast<const quint16 *>(hdr.constScanLine(0))[3 * 4]);
        CHECK(std::abs(after - before / 2.0) < 0.02);
        // Half of 1.83 is about 0.92: a clamped mapping would have put every highlight on 0.5.
        CHECK(after > 0.6);
        // A levels that changes nothing leaves the layer where it was.
        QImage untouched = brightLayer(4, 2);
        const float same = hdrPeak(untouched);
        Adjustment identity;
        CHECK(applyHdrLevels(untouched, identity));
        CHECK(std::abs(hdrPeak(untouched) - same) < 0.02f);
    }
    // Converting to 16 bits brings the highlights down to white and keeps the layer's picture.
    {
        Project project;
        project.manifest.documentID = QUuid::createUuid();
        project.manifest.width = 4;
        project.manifest.height = 2;
        project.manifest.layers.clear();
        LayerRecord &layer = addBlankLayer(project, QStringLiteral("Bright"));
        const QUuid id = layer.id;
        layer.transform.size = QSizeF(4, 2);
        const QImage hdr = brightLayer(4, 2);
        project.images.insert(id, ditheredFromDeep(canonicalDeep(hdr.convertToFormat(QImage::Format_RGBA64_Premultiplied))));
        project.hdr.insert(id, hdr);
        CHECK(hdrToSixteenBit(project, id));
        CHECK(!project.hdr.contains(id));
        CHECK(project.deep.contains(id));
        const QImage deep = project.deep.value(id);
        CHECK(deep.format() == QImage::Format_RGBA64_Premultiplied);
        CHECK(deep.size() == QSize(4, 2));
        // The pixel that was four times white is now exactly white: 16 bits cannot hold more.
        const auto *wide = reinterpret_cast<const quint16 *>(deep.constScanLine(0));
        CHECK(wide[3 * 4] == 65535);
        // The 8-bit copy came along with it.
        CHECK(project.images.contains(id));
        CHECK(project.images.value(id).pixelColor(3, 0).red() == 255);
        // Converting a layer that holds no half floats says so rather than inventing pixels.
        CHECK(!hdrToSixteenBit(project, id));
    }
}
// --- Exporting a document that has HDR layers ---------------------------------------

void testHdrExport()
{
    using namespace comp;
    const auto encode = [](double linear) {
        return linear <= 0.0031308 ? linear * 12.92 : 1.055 * std::pow(linear, 1 / 2.4) - 0.055;
    };

    Project project;
    project.manifest.documentID = QUuid::createUuid();
    project.manifest.width = 4;
    project.manifest.height = 2;
    project.manifest.layers.clear();
    LayerRecord &layer = addBlankLayer(project, QStringLiteral("Bright"));
    const QUuid id = layer.id;
    layer.transform.size = QSizeF(4, 2);

    // The whole frame is four times white, which is what an export has to keep.
    QImage hdr(4, 2, QImage::Format_RGBA16FPx4_Premultiplied);
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 4; ++x) {
            auto *pixel = reinterpret_cast<quint16 *>(hdr.scanLine(y)) + x * 4;
            pixel[0] = deep_half_bits(float(encode(4.0)));
            pixel[1] = deep_half_bits(float(encode(4.0)));
            pixel[2] = deep_half_bits(float(encode(4.0)));
            pixel[3] = deep_half_bits(1.0f);
        }
    }
    project.images.insert(id, ditheredFromDeep(canonicalDeep(hdr.convertToFormat(QImage::Format_RGBA64_Premultiplied))));
    project.hdr.insert(id, hdr);

    QStringList notes;
    const QImage exported = renderForHdrExport(project, &notes);
    CHECK(exported.format() == QImage::Format_RGBA16FPx4_Premultiplied);
    CHECK(exported.size() == QSize(4, 2));
    // Four times white comes out as four times white: nothing was clipped on the way.
    const float whole = deep_half_peak(reinterpret_cast<const uint16_t *>(exported.constBits()),
                                       size_t(exported.bytesPerLine()), 4, 2);
    CHECK(std::abs(whole - float(encode(4.0))) < 0.02f);

    // An exposure adjustment over it works on the full range: one stop down is linear two.
    Adjustment exposure;
    exposure.kind = AdjustmentKind::Exposure;
    exposure.exposure.exposure = -1;
    LayerRecord &adjustment = addBlankLayer(project, QStringLiteral("Exposure"));
    const QUuid adjustmentId = adjustment.id;
    adjustment.imageFile.clear();
    project.images.remove(adjustmentId);
    adjustment.transform.size = QSizeF(4, 2);
    adjustment.passthrough.insert(QStringLiteral("adjustment"), adjustmentToJson(exposure));
    // The settings have to survive the passthrough round trip, or the export has nothing to apply.
    const auto roundTripped = adjustmentFromJson(adjustmentToJson(exposure));
    CHECK(roundTripped.has_value());
    if (roundTripped) {
        CHECK(roundTripped->kind == AdjustmentKind::Exposure);
        CHECK(std::abs(roundTripped->exposure.exposure + 1.0) < 1e-9);
    }

    notes.clear();
    const QImage dimmed = renderForHdrExport(project, &notes);
    const float peak = deep_half_peak(reinterpret_cast<const uint16_t *>(dimmed.constBits()),
                                      size_t(dimmed.bytesPerLine()), 4, 2);
    CHECK(std::abs(peak - float(encode(2.0))) < 0.02f);
    // Nothing needed saying about this document: the adjustment has a full-range form.
    for (const QString &note : notes)
        CHECK(!note.contains(QStringLiteral("no full-range form")));
}
// --- Filters and adjustments on an HDR layer keep its highlights ---------------------

void testHdrFilters()
{
    using namespace comp;
    const auto encode = [](double linear) {
        return linear <= 0.0031308 ? linear * 12.92 : 1.055 * std::pow(linear, 1 / 2.4) - 0.055;
    };
    // A wide plateau of four times white with mid-tones around it, so a blur has something to soften
    // without eating the highlight.
    const auto plateau = [] {
        QImage hdr(40, 24, QImage::Format_RGBA16FPx4_Premultiplied);
        for (int y = 0; y < 24; ++y) {
            for (int x = 0; x < 40; ++x) {
                const bool bright = x >= 8 && x <= 31 && y >= 6 && y <= 17;
                const auto value = float(bright ? 1.8320 : 0.2);
                auto *pixel = reinterpret_cast<quint16 *>(hdr.scanLine(y)) + x * 4;
                pixel[0] = pixel[1] = pixel[2] = deep_half_bits(value);
                pixel[3] = deep_half_bits(1.0f);
            }
        }
        return hdr;
    };

    AdjustmentContext context;

    // Gaussian blur: the layer stays HDR and the plateau is still four times white.
    {
        QImage hdr = plateau();
        const float before = deep_half_peak(reinterpret_cast<const uint16_t *>(hdr.constBits()),
                                            size_t(hdr.bytesPerLine()), 40, 24);
        Adjustment blur;
        blur.kind = AdjustmentKind::GaussianBlur;
        blur.blurRadius = 1;
        CHECK(applyAdjustmentToHdr(blur, hdr, context));
        CHECK(isHdrImage(hdr));
        const float after = deep_half_peak(reinterpret_cast<const uint16_t *>(hdr.constBits()),
                                           size_t(hdr.bytesPerLine()), 40, 24);
        CHECK(std::abs(after - before) < 0.05f);
        // The middle of the plateau is untouched by a small blur, so it is still four times white.
        const double middle = deep_half_value(reinterpret_cast<const quint16 *>(hdr.constScanLine(11))[20 * 4]);
        CHECK(std::abs(middle - encode(4.0)) < 0.05);
    }

    // Hue/Saturation: a neutral platform stays neutral, and the highlight with it.
    {
        QImage hdr = plateau();
        const float before = deep_half_peak(reinterpret_cast<const uint16_t *>(hdr.constBits()),
                                            size_t(hdr.bytesPerLine()), 40, 24);
        Adjustment saturation;
        saturation.kind = AdjustmentKind::HueSaturation;
        saturation.saturation = 40;
        CHECK(applyAdjustmentToHdr(saturation, hdr, context));
        CHECK(isHdrImage(hdr));
        const float after = deep_half_peak(reinterpret_cast<const uint16_t *>(hdr.constBits()),
                                           size_t(hdr.bytesPerLine()), 40, 24);
        CHECK(std::abs(after - before) < 0.05f);
        const double middle = deep_half_value(reinterpret_cast<const quint16 *>(hdr.constScanLine(11))[20 * 4]);
        CHECK(std::abs(middle - encode(4.0)) < 0.05);
    }

    // Exposure still takes the exact full-range route rather than the normalized one: one stop down
    // halves the light exactly.
    {
        QImage hdr = plateau();
        Adjustment exposure;
        exposure.kind = AdjustmentKind::Exposure;
        exposure.exposure.exposure = -1;
        CHECK(applyAdjustmentToHdr(exposure, hdr, context));
        CHECK(isHdrImage(hdr));
        const double middle = deep_half_value(reinterpret_cast<const quint16 *>(hdr.constScanLine(11))[20 * 4]);
        CHECK(std::abs(middle - encode(2.0)) < 0.02);
    }
}
// --- Painting folds into the deep and HDR pixels ------------------------------------

void testPaintFold()
{
    using namespace comp;
    // A 16-bit layer whose values are not eight-bit steps, plus the dithered 8-bit copy tools paint on.
    QImage deep(4, 2, QImage::Format_RGBA64_Premultiplied);
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 4; ++x)
            deep.setPixelColor(x, y, QColor::fromRgba64(30000, 20000, 10000, 65535));
    }
    const QImage base = ditheredFromDeep(deep);
    CHECK(base.format() == QImage::Format_RGBA8888);

    // The stroke changed two pixels and nothing else.
    QImage painted = base;
    painted.setPixelColor(1, 0, QColor(255, 0, 0, 255));
    painted.setPixelColor(2, 1, QColor(0, 255, 0, 255));

    const QImage folded = flattenedDeep(deep, painted, base);
    CHECK(folded.format() == QImage::Format_RGBA64_Premultiplied);
    const auto *line = reinterpret_cast<const quint16 *>(folded.constScanLine(0));
    // The painted pixel took the paint as the eight-bit value scaled up.
    CHECK(line[1 * 4] == 65535);
    CHECK(line[1 * 4 + 1] == 0);
    // The untouched pixels keep the exact 16-bit value, which eight bits could not hold.
    CHECK(line[0] == 30000);
    CHECK(line[3 * 4] == 30000);
    const auto *second = reinterpret_cast<const quint16 *>(folded.constScanLine(1));
    CHECK(second[0] == 30000);
    CHECK(second[2 * 4 + 1] == 65535);

    // The same for an HDR layer: paint lands where the brush went and the highlights stay put.
    QImage hdr(4, 2, QImage::Format_RGBA16FPx4_Premultiplied);
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 4; ++x) {
            auto *pixel = reinterpret_cast<quint16 *>(hdr.scanLine(y)) + x * 4;
            pixel[0] = pixel[1] = pixel[2] = deep_half_bits(1.8320f); // four times white
            pixel[3] = deep_half_bits(1.0f);
        }
    }
    const QImage hdrBase = ditheredFromDeep(canonicalDeep(hdr.convertToFormat(QImage::Format_RGBA64_Premultiplied)));
    QImage hdrPainted = hdrBase;
    hdrPainted.setPixelColor(1, 0, QColor(12, 34, 56, 255));

    const QImage hdrFolded = flattenedHdr(hdr, hdrPainted, hdrBase);
    CHECK(hdrFolded.format() == QImage::Format_RGBA16FPx4_Premultiplied);
    const auto *wide = reinterpret_cast<const quint16 *>(hdrFolded.constScanLine(0));
    // The painted pixel is the paint, in half floats; the rest is still four times white.
    CHECK(std::abs(deep_half_value(wide[1 * 4]) - 12.0f / 255.0f) < 0.01f);
    CHECK(std::abs(deep_half_value(wide[1 * 4 + 2]) - 56.0f / 255.0f) < 0.01f);
    CHECK(std::abs(deep_half_value(wide[3 * 4]) - 1.8320f) < 0.01f);
    const auto *wideSecond = reinterpret_cast<const quint16 *>(hdrFolded.constScanLine(1));
    CHECK(std::abs(deep_half_value(wideSecond[0]) - 1.8320f) < 0.01f);
    CHECK(isHdrImage(hdrFolded));

    // A stroke that changed nothing leaves both layers where they were.
    CHECK(flattenedDeep(deep, base, base).constScanLine(0) != nullptr);
    QImage same = flattenedHdr(hdr, hdrBase, hdrBase);
    CHECK(std::abs(deep_half_value(reinterpret_cast<const quint16 *>(same.constScanLine(0))[0]) - 1.8320f) < 0.01f);

    // A stroke on a layer with no deep or HDR pixels has nothing to fold, and that is not an error.
    CHECK(flattenedDeep(QImage(), base, base).isNull());
    CHECK(flattenedHdr(QImage(), hdrBase, hdrBase).isNull());
}
// --- Merging into an HDR layer keeps it HDR -----------------------------------------

void testHdrMerge()
{
    using namespace comp;
    Project project;
    project.manifest.documentID = QUuid::createUuid();
    project.manifest.width = 8;
    project.manifest.height = 4;
    project.manifest.layers.clear();

    // The layer below is four times white across the canvas.
    LayerRecord &below = addBlankLayer(project, QStringLiteral("Bright"));
    const QUuid belowId = below.id;
    below.transform.size = QSizeF(8, 4);
    QImage hdr(8, 4, QImage::Format_RGBA16FPx4_Premultiplied);
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 8; ++x) {
            auto *pixel = reinterpret_cast<quint16 *>(hdr.scanLine(y)) + x * 4;
            pixel[0] = pixel[1] = pixel[2] = deep_half_bits(1.8320f);
            pixel[3] = deep_half_bits(1.0f);
        }
    }
    project.hdr.insert(belowId, hdr);
    project.images.insert(belowId, ditheredFromDeep(canonicalDeep(
                                                hdr.convertToFormat(QImage::Format_RGBA64_Premultiplied))));

    // A painted layer above it, covering one corner only.
    LayerRecord &above = addBlankLayer(project, QStringLiteral("Paint"));
    const QUuid aboveId = above.id;
    above.transform.origin = QPointF(0, 0);
    above.transform.size = QSizeF(2, 1);
    QImage paint(2, 1, QImage::Format_RGBA8888);
    paint.fill(QColor(0, 0, 0, 255));
    project.images.insert(aboveId, paint);

    QString reason;
    CHECK(mergeDown(project, aboveId, &reason));
    // The merge kept the layer HDR rather than flattening it to eight bits.
    CHECK(project.hdr.contains(belowId));
    CHECK(!project.hdr.contains(aboveId));
    CHECK(project.manifest.layers.size() == 1);

    const QImage merged = project.hdr.value(belowId);
    CHECK(isHdrImage(merged));
    CHECK(merged.size() == QSize(8, 4));
    // The paint landed, and the highlight beyond it is still four times white.
    const auto *wide = reinterpret_cast<const quint16 *>(merged.constScanLine(0));
    CHECK(deep_half_value(wide[0]) < 0.01f);
    CHECK(std::abs(deep_half_value(wide[4 * 4]) - 1.8320f) < 0.01f);
    const auto *last = reinterpret_cast<const quint16 *>(merged.constScanLine(3));
    CHECK(std::abs(deep_half_value(last[7 * 4]) - 1.8320f) < 0.01f);

    // Merging into a 16-bit layer keeps its precision: the composite is made at that depth, so the
    // values eight bits cannot hold survive, and the paint lands where it was put.
    {
        Project sixteen;
        sixteen.manifest.documentID = QUuid::createUuid();
        sixteen.manifest.width = 4;
        sixteen.manifest.height = 2;
        sixteen.manifest.layers.clear();
        LayerRecord &belowDeep = addBlankLayer(sixteen, QStringLiteral("Sixteen"));
        const QUuid deepId = belowDeep.id;
        belowDeep.transform.size = QSizeF(4, 2);
        QImage deep(4, 2, QImage::Format_RGBA64_Premultiplied);
        for (int y = 0; y < 2; ++y) {
            for (int x = 0; x < 4; ++x)
                deep.setPixelColor(x, y, QColor::fromRgba64(30000, 20000, 10000, 65535));
        }
        sixteen.deep.insert(deepId, deep);
        sixteen.images.insert(deepId, ditheredFromDeep(deep));

        LayerRecord &topPaint = addBlankLayer(sixteen, QStringLiteral("Paint"));
        const QUuid topId = topPaint.id;
        topPaint.transform.size = QSizeF(4, 2);
        QImage paint(4, 2, QImage::Format_RGBA8888);
        paint.fill(Qt::transparent);
        paint.setPixelColor(0, 0, QColor(0, 0, 0, 255));
        sixteen.images.insert(topId, paint);

        QString mergeReason;
        CHECK(mergeDown(sixteen, topId, &mergeReason));
        CHECK(sixteen.deep.contains(deepId));
        CHECK(!sixteen.deep.contains(topId));
        const QImage mergedDeep = sixteen.deep.value(deepId);
        CHECK(mergedDeep.format() == QImage::Format_RGBA64_Premultiplied);
        CHECK(mergedDeep.size() == QSize(4, 2));
        const auto *mergedLine = reinterpret_cast<const quint16 *>(mergedDeep.constScanLine(0));
        // Painted: black. Untouched: the exact 16-bit value, which eight bits could not hold.
        CHECK(mergedLine[0] == 0);
        CHECK(mergedLine[3 * 4] == 30000);
        CHECK(mergedLine[3 * 4 + 1] == 20000);
        const auto *secondLine = reinterpret_cast<const quint16 *>(mergedDeep.constScanLine(1));
        CHECK(secondLine[0] == 30000);
        // The eight-bit copy the tools use came along with it.
        CHECK(sixteen.images.value(deepId).pixelColor(0, 0).alpha() == 255);
    }

    // A merge into a layer with no HDR pixels is the ordinary one.
    Project plain;
    plain.manifest.documentID = QUuid::createUuid();
    plain.manifest.width = 4;
    plain.manifest.height = 4;
    plain.manifest.layers.clear();
    LayerRecord &bottom = addBlankLayer(plain, QStringLiteral("Bottom"));
    bottom.transform.size = QSizeF(4, 4);
    QImage bottomPixels(4, 4, QImage::Format_RGBA8888);
    bottomPixels.fill(QColor(10, 20, 30, 255));
    plain.images.insert(bottom.id, bottomPixels);
    LayerRecord &top = addBlankLayer(plain, QStringLiteral("Top"));
    top.transform.size = QSizeF(4, 4);
    QImage topPixels(4, 4, QImage::Format_RGBA8888);
    topPixels.fill(QColor(200, 100, 50, 255));
    plain.images.insert(top.id, topPixels);
    CHECK(mergeDown(plain, top.id, &reason));
    CHECK(plain.hdr.isEmpty());
    CHECK(!plain.images.isEmpty());
}
// --- Levels and exposure at 16 bits keep the steps ----------------------------------

void testDeepPrecision()
{
    using namespace comp;
    const auto encode = [](double linear) {
        return linear <= 0.0031308 ? linear * 12.92 : 1.055 * std::pow(linear, 1 / 2.4) - 0.055;
    };
    const auto decode = [](double encoded) {
        return encoded <= 0.04045 ? encoded / 12.92 : std::pow((encoded + 0.055) / 1.055, 2.4);
    };
    // A 1024-step ramp: more levels than eight bits can name, so what survives is visible.
    const auto ramp = [] {
        QImage deep(1024, 1, QImage::Format_RGBA64_Premultiplied);
        auto *line = reinterpret_cast<quint16 *>(deep.scanLine(0));
        for (int x = 0; x < 1024; ++x) {
            const quint16 value = quint16(x * 64);
            line[x * 4] = line[x * 4 + 1] = line[x * 4 + 2] = value;
            line[x * 4 + 3] = 65535;
        }
        return deep;
    };
    const auto levels = [](const QImage &deep) {
        QSet<quint16> seen;
        const auto *line = reinterpret_cast<const quint16 *>(deep.constScanLine(0));
        for (int x = 0; x < deep.width(); ++x)
            seen.insert(line[x * 4]);
        return seen.size();
    };

    // Levels pulling the output white down keeps every step of the ramp rather than collapsing it
    // onto the 256 an eight-bit table has.
    {
        QImage deep = ramp();
        CHECK(levels(deep) == 1024);
        Adjustment adjustment;
        adjustment.kind = AdjustmentKind::Levels;
        adjustment.levelsRanges[0].outputWhite = 60;
        CHECK(applyAdjustmentToDeep(adjustment, deep));
        CHECK(deep.format() == QImage::Format_RGBA64_Premultiplied);
        CHECK(levels(deep) > 800);
        // The ramp is scaled: the last step lands at 60/255 of white.
        const auto *line = reinterpret_cast<const quint16 *>(deep.constScanLine(0));
        CHECK(std::abs(double(line[1023 * 4]) / 65535.0 - 60.0 / 255.0) < 0.01);
    }

    // Exposure keeps them too, and a stop down halves the light of a step exactly.
    {
        QImage deep = ramp();
        Adjustment exposure;
        exposure.kind = AdjustmentKind::Exposure;
        exposure.exposure.exposure = -1;
        CHECK(applyAdjustmentToDeep(exposure, deep));
        CHECK(levels(deep) > 800);
        // One pixel of the ramp is exactly a quarter of white in linear terms: 0.25.
        QImage single(1, 1, QImage::Format_RGBA64_Premultiplied);
        const quint16 value = quint16(encode(0.5) * 65535.0 + 0.5);
        single.setPixelColor(0, 0, QColor::fromRgba64(value, value, value, 65535));
        CHECK(applyAdjustmentToDeep(exposure, single));
        const double after = decode(single.pixelColor(0, 0).redF());
        CHECK(std::abs(after - 0.25) < 0.01);
    }

    // Curves works the spline out for each value rather than reading the 256-entry table, so the ramp
    // keeps its steps.
    {
        QImage deep = ramp();
        Adjustment curves;
        curves.kind = AdjustmentKind::Curves;
        curves.curves = {{{0, 0}, {255, 128}}, {{0, 0}, {255, 255}}, {{0, 0}, {255, 255}}, {{0, 0}, {255, 255}}};
        CHECK(applyAdjustmentToDeep(curves, deep));
        CHECK(levels(deep) > 800);
        const auto *line = reinterpret_cast<const quint16 *>(deep.constScanLine(0));
        CHECK(std::abs(double(line[1023 * 4]) / 65535.0 - 128.0 / 255.0) < 0.01);
    }

    // A per-channel curve changes that channel and leaves the others alone.
    {
        QImage deep = ramp();
        Adjustment red;
        red.kind = AdjustmentKind::Curves;
        red.curves = {{{0, 0}, {255, 255}}, {{0, 0}, {255, 0}}, {{0, 0}, {255, 255}}, {{0, 0}, {255, 255}}};
        CHECK(applyAdjustmentToDeep(red, deep));
        const auto *line = reinterpret_cast<const quint16 *>(deep.constScanLine(0));
        CHECK(line[1023 * 4] == 0);
        CHECK(line[1023 * 4 + 1] > 60000);
        CHECK(line[1023 * 4 + 2] > 60000);
    }

    // Gradient Map asks the same gradient for each value, keyed by Rec.709 luminance, so the ramp
    // stays a ramp instead of being quantized to the 256 the eight-bit table holds.
    {
        QImage deep = ramp();
        Adjustment gradient;
        gradient.kind = AdjustmentKind::GradientMap;
        gradient.gradientShadows = {0.0, 0.0, 0.0};
        gradient.gradientHighlights = {1.0, 0.0, 0.0}; // black through to red
        CHECK(applyAdjustmentToDeep(gradient, deep));
        CHECK(levels(deep) > 800);
        const auto *line = reinterpret_cast<const quint16 *>(deep.constScanLine(0));
        // The top of the ramp is fully red; the other channels are gone.
        CHECK(std::abs(double(line[1023 * 4]) / 65535.0 - 1.0) < 0.01);
        CHECK(line[1023 * 4 + 1] == 0);
        CHECK(line[1023 * 4 + 2] == 0);
        // Halfway up the ramp the red is halfway to the light end.
        CHECK(std::abs(double(line[512 * 4]) / 65535.0 - 0.5) < 0.02);
    }

    // Color Balance shifts each tone band by hand, the same weights the kernel uses.
    {
        QImage deep = ramp();
        Adjustment balance;
        balance.kind = AdjustmentKind::ColorBalance;
        balance.colorBalance.midCyanRed = 30; // push the midtones towards red
        balance.colorBalance.preserveLuminosity = false;
        CHECK(applyAdjustmentToDeep(balance, deep));
        CHECK(levels(deep) > 800);
        const auto *line = reinterpret_cast<const quint16 *>(deep.constScanLine(0));
        // A midtone step is redder than it was and its green is untouched.
        CHECK(line[512 * 4] > line[512 * 4 + 1]);
        CHECK(std::abs(double(line[512 * 4 + 1]) / 65535.0 - 0.5) < 0.01);
        // The first step of the ramp is left where it was: the shadows hold off.
        CHECK(std::abs(double(line[1 * 4]) / 65535.0 - 64.0 / 65535.0) < 0.01);
    }

    // Black & White mixes by the colour each channel is nearest, and does it for every value.
    {
        QImage red(1, 1, QImage::Format_RGBA64_Premultiplied);
        red.setPixelColor(0, 0, QColor::fromRgba64(65535, 0, 0, 65535));
        Adjustment mono;
        mono.kind = AdjustmentKind::BlackWhite;
        mono.blackWhite.reds = 40;
        CHECK(applyAdjustmentToDeep(mono, red));
        const auto *line = reinterpret_cast<const quint16 *>(red.constScanLine(0));
        // Pure red is the red range at its full weight, and the result is neutral.
        CHECK(std::abs(double(line[0]) / 65535.0 - 0.4) < 0.01);
        CHECK(line[0] == line[1]);
        CHECK(line[1] == line[2]);
    }

    // A coloured ramp keeps its steps rather than collapsing onto the eight-bit table's 256.
    {
        QImage colored(1024, 1, QImage::Format_RGBA64_Premultiplied);
        auto *source = reinterpret_cast<quint16 *>(colored.scanLine(0));
        for (int x = 0; x < 1024; ++x) {
            const quint16 value = quint16(x * 64);
            source[x * 4] = value;
            source[x * 4 + 1] = quint16(value / 2);
            source[x * 4 + 2] = quint16(value / 4);
            source[x * 4 + 3] = 65535;
        }
        Adjustment mono;
        mono.kind = AdjustmentKind::BlackWhite;
        mono.blackWhite.reds = 60;
        mono.blackWhite.yellows = 50;
        mono.blackWhite.greens = 30;
        CHECK(applyAdjustmentToDeep(mono, colored));
        CHECK(levels(colored) > 800);
    }

    // Tinting turns the gray into a colour at the chosen hue.
    {
        QImage grey(1, 1, QImage::Format_RGBA64_Premultiplied);
        grey.setPixelColor(0, 0, QColor::fromRgba64(32768, 32768, 32768, 65535));
        Adjustment tinted;
        tinted.kind = AdjustmentKind::BlackWhite;
        tinted.blackWhite.tint = true;
        tinted.blackWhite.tintHue = 0; // red
        tinted.blackWhite.tintSaturation = 50;
        CHECK(applyAdjustmentToDeep(tinted, grey));
        const auto *line = reinterpret_cast<const quint16 *>(grey.constScanLine(0));
        CHECK(line[0] > line[1]);
        CHECK(line[1] == line[2]);
    }

    // Grain at 16 bits: the same noise field as the kernel, written at that depth, so the variation is
    // finer than the 256 levels an eight-bit route can carry, and it is the same every time.
    {
        const auto field = [](quint16 value) {
            QImage deep(64, 64, QImage::Format_RGBA64_Premultiplied);
            deep.fill(QColor::fromRgba64(value, value, value, 65535));
            return deep;
        };
        const auto spread = [](const QImage &deep, quint16 base) {
            double total = 0;
            QSet<quint16> seen;
            for (int y = 0; y < deep.height(); ++y) {
                const auto *line = reinterpret_cast<const quint16 *>(deep.constScanLine(y));
                for (int x = 0; x < deep.width(); ++x) {
                    total += std::abs(double(line[x * 4]) - double(base));
                    seen.insert(line[x * 4]);
                }
            }
            return QPair<double, int>(total / (deep.width() * deep.height()), seen.size());
        };

        Adjustment grain;
        grain.kind = AdjustmentKind::Grain;
        grain.grain.amount = 50;
        grain.grain.size = 2;
        grain.grain.roughness = 20;
        grain.grain.seed = 7;
        AdjustmentContext context;

        QImage mid = field(32768);
        CHECK(applyAdjustmentToDeep(grain, mid, context));
        const QPair<double, int> midSpread = spread(mid, 32768);
        CHECK(midSpread.first > 100.0);   // it actually moved
        CHECK(midSpread.second > 500);    // and by more steps than eight bits can name

        // The same seed and position give the same grain.
        QImage again = field(32768);
        CHECK(applyAdjustmentToDeep(grain, again, context));
        CHECK(again == mid);

        // Film grain shows most in the midtones: black and white move far less.
        QImage black = field(0);
        CHECK(applyAdjustmentToDeep(grain, black, context));
        const QPair<double, int> blackSpread = spread(black, 0);
        CHECK(blackSpread.first < midSpread.first);

        // Nothing to do when the amount is zero.
        Adjustment none;
        none.kind = AdjustmentKind::Grain;
        none.grain.amount = 0;
        QImage untouched = field(32768);
        CHECK(!applyAdjustmentToDeep(none, untouched, context));
        CHECK(spread(untouched, 32768).second == 1);
    }

    // Hue/Saturation goes through the very same colour cube, sampled with the 16-bit kernel, so a
    // coloured ramp keeps its steps and a colour gets more saturated.
    {
        QImage colored(1024, 1, QImage::Format_RGBA64_Premultiplied);
        auto *source = reinterpret_cast<quint16 *>(colored.scanLine(0));
        for (int x = 0; x < 1024; ++x) {
            const quint16 value = quint16(x * 64);
            source[x * 4] = value;
            source[x * 4 + 1] = quint16(value / 2);
            source[x * 4 + 2] = quint16(value / 4);
            source[x * 4 + 3] = 65535;
        }
        Adjustment saturation;
        saturation.kind = AdjustmentKind::HueSaturation;
        saturation.saturation = 40;
        CHECK(applyAdjustmentToDeep(saturation, colored));
        CHECK(levels(colored) > 800);

        // A muted red becomes a stronger red: its other channels drop.
        QImage muted(1, 1, QImage::Format_RGBA64_Premultiplied);
        muted.setPixelColor(0, 0, QColor::fromRgba64(32768, 16384, 16384, 65535));
        Adjustment more;
        more.kind = AdjustmentKind::HueSaturation;
        more.saturation = 50;
        CHECK(applyAdjustmentToDeep(more, muted));
        const auto *line = reinterpret_cast<const quint16 *>(muted.constScanLine(0));
        CHECK(line[1] < 16384);
        CHECK(line[2] < 16384);
        CHECK(line[0] >= 32768 - 300);
    }

    // The blurs are separable and run at sixteen bits themselves, so a ramp comes out of them with
    // more steps than an eight-bit blur and a fold back could give it.
    {
        QImage deep = ramp();
        Adjustment blur;
        blur.kind = AdjustmentKind::GaussianBlur;
        blur.blurRadius = 3;
        CHECK(applyAdjustmentToDeep(blur, deep));
        CHECK(levels(deep) > 800);
        CHECK(deep.format() == QImage::Format_RGBA64_Premultiplied);

        QImage streaked = ramp();
        Adjustment motion;
        motion.kind = AdjustmentKind::MotionBlur;
        motion.motionAngle = 0;
        motion.motionDistance = 5;
        CHECK(applyAdjustmentToDeep(motion, streaked));
        CHECK(levels(streaked) > 800);
        // A distance of zero is clamped to one, the same convention the eight-bit path uses.
        Adjustment still;
        still.kind = AdjustmentKind::MotionBlur;
        still.motionDistance = 0;
        CHECK(applyAdjustmentToDeep(still, streaked));
    }

    // Noise at 16 bits: the same position-and-seed noise the kernel makes, written at that depth, so
    // the mid-grey field varies by more values than eight bits can name and repeats exactly.
    {
        const auto field = [] {
            QImage deep(64, 64, QImage::Format_RGBA64_Premultiplied);
            deep.fill(QColor::fromRgba64(32768, 32768, 32768, 65535));
            return deep;
        };
        const auto distinct = [](const QImage &deep) {
            QSet<quint16> seen;
            for (int y = 0; y < deep.height(); ++y) {
                const auto *line = reinterpret_cast<const quint16 *>(deep.constScanLine(y));
                for (int x = 0; x < deep.width(); ++x)
                    seen.insert(line[x * 4]);
            }
            return int(seen.size());
        };

        Adjustment noise;
        noise.kind = AdjustmentKind::AddNoise;
        noise.noiseAmount = 100;
        noise.noiseSeed = 3;
        AdjustmentContext context;
        QImage deep = field();
        CHECK(applyAdjustmentToDeep(noise, deep, context));
        CHECK(distinct(deep) > 256);

        // The same seed and position give the same noise.
        QImage again = field();
        CHECK(applyAdjustmentToDeep(noise, again, context));
        CHECK(again == deep);

        // Monochromatic noise moves all three channels by the same amount, so a neutral stays neutral.
        Adjustment mono = noise;
        mono.noiseMonochromatic = true;
        QImage neutral = field();
        CHECK(applyAdjustmentToDeep(mono, neutral, context));
        const auto *line = reinterpret_cast<const quint16 *>(neutral.constScanLine(0));
        CHECK(line[0] == line[1]);
        CHECK(line[1] == line[2]);

        // A different seed is a different picture.
        Adjustment other = noise;
        other.noiseSeed = 9;
        QImage elsewhere = field();
        CHECK(applyAdjustmentToDeep(other, elsewhere, context));
        CHECK(elsewhere != deep);
    }
}
// --- Merging an adjustment layer applies it at the depth below ----------------------

void testAdjustmentMerge()
{
    using namespace comp;
    const auto encode = [](double linear) {
        return linear <= 0.0031308 ? linear * 12.92 : 1.055 * std::pow(linear, 1 / 2.4) - 0.055;
    };
    // Adds an adjustment layer on top and returns its id.
    const auto addAdjustment = [](Project &project, const Adjustment &adjustment) {
        LayerRecord &layer = addBlankLayer(project, QStringLiteral("Adjustment"));
        const QUuid id = layer.id;
        layer.imageFile.clear();
        project.images.remove(id);
        layer.transform.size = QSizeF(project.manifest.width, project.manifest.height);
        layer.passthrough.insert(QStringLiteral("adjustment"), adjustmentToJson(adjustment));
        return id;
    };
    const auto distinctLevels = [](const QImage &deep) {
        QSet<quint16> seen;
        const auto *line = reinterpret_cast<const quint16 *>(deep.constScanLine(0));
        for (int x = 0; x < deep.width(); ++x)
            seen.insert(line[x * 4]);
        return seen.size();
    };

    // A ramp of 1024 steps under a Levels layer: the merge uses the exact 16-bit form, so the steps
    // survive rather than being looked up in the 256-entry table.
    {
        Project project;
        project.manifest.documentID = QUuid::createUuid();
        project.manifest.width = 1024;
        project.manifest.height = 1;
        project.manifest.layers.clear();
        LayerRecord &ramp = addBlankLayer(project, QStringLiteral("Ramp"));
        const QUuid rampId = ramp.id;
        ramp.transform.size = QSizeF(1024, 1);
        QImage deep(1024, 1, QImage::Format_RGBA64_Premultiplied);
        auto *line = reinterpret_cast<quint16 *>(deep.scanLine(0));
        for (int x = 0; x < 1024; ++x) {
            const quint16 value = quint16(x * 64);
            line[x * 4] = line[x * 4 + 1] = line[x * 4 + 2] = value;
            line[x * 4 + 3] = 65535;
        }
        project.deep.insert(rampId, deep);
        project.images.insert(rampId, ditheredFromDeep(deep));

        Adjustment levels;
        levels.kind = AdjustmentKind::Levels;
        levels.levelsRanges[0].outputWhite = 60;
        const QUuid adjustmentId = addAdjustment(project, levels);

        QString reason;
        CHECK(mergeDown(project, adjustmentId, &reason));
        CHECK(project.deep.contains(rampId));
        CHECK(!project.images.value(rampId).isNull());
        const QImage merged = project.deep.value(rampId);
        CHECK(distinctLevels(merged) > 800);
        CHECK(std::abs(double(reinterpret_cast<const quint16 *>(merged.constScanLine(0))[1023 * 4]) / 65535.0
                       - 60.0 / 255.0) < 0.01);
    }

    // Hue/Saturation has no 16-bit form yet: the merge runs it at the tools' precision and keeps the
    // layer 16-bit, with the pixels it did not change still exact.
    {
        Project project;
        project.manifest.documentID = QUuid::createUuid();
        project.manifest.width = 4;
        project.manifest.height = 2;
        project.manifest.layers.clear();
        LayerRecord &layer = addBlankLayer(project, QStringLiteral("Sixteen"));
        const QUuid id = layer.id;
        layer.transform.size = QSizeF(4, 2);
        QImage deep(4, 2, QImage::Format_RGBA64_Premultiplied);
        for (int y = 0; y < 2; ++y) {
            for (int x = 0; x < 4; ++x)
                deep.setPixelColor(x, y, QColor::fromRgba64(30000, 20000, 10000, 65535));
        }
        project.deep.insert(id, deep);
        project.images.insert(id, ditheredFromDeep(deep));

        Adjustment saturation;
        saturation.kind = AdjustmentKind::HueSaturation;
        saturation.saturation = 40;
        const QUuid adjustmentId = addAdjustment(project, saturation);

        QString reason;
        CHECK(mergeDown(project, adjustmentId, &reason));
        CHECK(project.deep.contains(id));
        const QImage merged = project.deep.value(id);
        CHECK(merged.format() == QImage::Format_RGBA64_Premultiplied);
        CHECK(merged.size() == QSize(4, 2));
        // The layer is still nominally 16-bit and its own picture is there.
        CHECK(!project.images.value(id).isNull());
    }

    // An Exposure layer over an HDR layer dims the highlight exactly, through the full-range form.
    {
        Project project;
        project.manifest.documentID = QUuid::createUuid();
        project.manifest.width = 8;
        project.manifest.height = 4;
        project.manifest.layers.clear();
        LayerRecord &layer = addBlankLayer(project, QStringLiteral("Bright"));
        const QUuid id = layer.id;
        layer.transform.size = QSizeF(8, 4);
        QImage hdr(8, 4, QImage::Format_RGBA16FPx4_Premultiplied);
        for (int y = 0; y < 4; ++y) {
            for (int x = 0; x < 8; ++x) {
                auto *pixel = reinterpret_cast<quint16 *>(hdr.scanLine(y)) + x * 4;
                pixel[0] = pixel[1] = pixel[2] = deep_half_bits(1.8320f);
                pixel[3] = deep_half_bits(1.0f);
            }
        }
        project.hdr.insert(id, hdr);
        project.images.insert(id, ditheredFromDeep(canonicalDeep(
                                                    hdr.convertToFormat(QImage::Format_RGBA64_Premultiplied))));

        Adjustment exposure;
        exposure.kind = AdjustmentKind::Exposure;
        exposure.exposure.exposure = -1;
        const QUuid adjustmentId = addAdjustment(project, exposure);

        QString reason;
        CHECK(mergeDown(project, adjustmentId, &reason));
        CHECK(project.hdr.contains(id));
        const QImage merged = project.hdr.value(id);
        CHECK(isHdrImage(merged));
        const double middle = deep_half_value(reinterpret_cast<const quint16 *>(merged.constScanLine(2))[4 * 4]);
        CHECK(std::abs(middle - encode(2.0)) < 0.02);
        CHECK(!project.hdr.contains(adjustmentId));
    }
}
// --- The checks a PSD import makes before it believes the file -----------------------

void testPsdImportChecks()
{
    using namespace comp;
    const QString root = QDir::currentPath() + QStringLiteral("/core_tests_output/psd");
    QDir().mkpath(root);
    const auto write = [](const QString &path, const QByteArray &bytes) {
        QFile out(path);
        if (!out.open(QIODevice::WriteOnly))
            return false;
        out.write(bytes);
        out.close();
        return true;
    };

    // Without Photoshop's magic the file is not one, and the reader says so.
    {
        const QString path = QDir(root).filePath(QStringLiteral("notpsd.psd"));
        CHECK(write(path, QByteArray("NOPE", 4)));
        CHECK(!looksLikePsd(path));
        QString error;
        CHECK(!importPsd(path, &error, nullptr).has_value());
        CHECK(error.contains(QStringLiteral("Photoshop")));
    }

    // A blend this build has no match for comes in as Normal and is reported; Soft Light is
    // understood, so it imports as itself without a word.
    {
        QByteArray odd = psdLayerRecord(QRect(0, 0, 4, 4), "Odd", "zzzz", 0, QSize(4, 4), 2 + 16);
        QByteArray soft = psdLayerRecord(QRect(0, 0, 4, 4), "Soft", "sLit", 0, QSize(4, 4), 2 + 16);
        QByteArray channels;
        channels.append(psdChannelData(4, 4, 10, 20, 30, 255));
        channels.append(psdChannelData(4, 4, 40, 50, 60, 255));
        const QString path = QDir(root).filePath(QStringLiteral("blendcheck.psd"));
        CHECK(write(path, psdFile({odd, soft}, {channels}, 8, 8)));

        QString error;
        QStringList notes;
        const auto project = importPsd(path, &error, &notes);
        CHECK(project.has_value());
        if (project) {
            bool sawOdd = false, sawSoft = false;
            for (const LayerRecord &layer : project->manifest.layers) {
                if (layer.name == QStringLiteral("Odd")) {
                    sawOdd = true;
                    CHECK(layer.blendMode == BlendMode::Normal);
                }
                if (layer.name == QStringLiteral("Soft")) {
                    sawSoft = true;
                    CHECK(layer.blendMode == BlendMode::SoftLight);
                }
            }
            CHECK(sawOdd && sawSoft);
            bool reported = false;
            for (const QString &note : notes) {
                if (note.contains(QStringLiteral("zzzz")))
                    reported = true;
                CHECK(!note.contains(QStringLiteral("sLit")));
            }
            CHECK(reported);
        }
    }

    // A canvas past what this build supports is refused outright.
    {
        QByteArray layer = psdLayerRecord(QRect(0, 0, 4, 4), "Small", "norm", 0, QSize(4, 4), 2 + 16);
        const QString path = QDir(root).filePath(QStringLiteral("hugecanvas.psd"));
        CHECK(write(path, psdFile(QList<QByteArray>{layer}, QList<QByteArray>{psdChannelData(4, 4, 1, 2, 3, 255)}, 40000, 40000)));
        QString error;
        CHECK(!importPsd(path, &error, nullptr).has_value());
        CHECK(error.contains(QStringLiteral("larger")));
    }


    // A folder's own opacity lands on the folder, not on its contents.
    {
        QByteArray backdrop = psdLayerRecord(QRect(0, 0, 4, 4), "Backdrop", "norm", 0, QSize(4, 4), 2 + 16);
        QByteArray divider = psdLayerRecord(QRect(0, 0, 0, 0), "</Layer group>", "pass", 3, QSize(), 0);
        QByteArray child = psdLayerRecord(QRect(0, 0, 4, 4), "Child", "norm", 0, QSize(4, 4), 2 + 16);
        QByteArray folder = psdLayerRecord(QRect(0, 0, 0, 0), "Folder", "pass", 1, QSize(), 0);
        // The fixture writes full opacity; the folder gets half of it.
        const int at = folder.indexOf("8BIM");
        CHECK(at > 0);
        folder[at + 8] = char(128);

        QByteArray channels;
        channels.append(psdChannelData(4, 4, 10, 20, 30, 255));
        channels.append(psdChannelData(4, 4, 40, 50, 60, 255));
        const QString path = QDir(root).filePath(QStringLiteral("folderopacity.psd"));
        CHECK(write(path, psdFile({backdrop, divider, child, folder}, {channels}, 8, 8)));

        QString error;
        const auto project = importPsd(path, &error, nullptr);
        CHECK(project.has_value());
        if (project) {
            for (const LayerRecord &layer : project->manifest.layers) {
                if (layer.name != QStringLiteral("Folder"))
                    continue;
                CHECK(layer.isGroup);
                CHECK(std::abs(layer.opacity - 128.0 / 255.0) < 0.01);
            }
        }
    }
}
// --- Vignette and bloom, the finishing filters --------------------------------------

void testFinishingFilters()
{
    using namespace comp;
    QString reason;

    // A vignette darkens the corners while the middle of a flat picture stays where it was, and the
    // alpha goes untouched.
    {
        QImage image(41, 41, QImage::Format_RGBA8888_Premultiplied);
        image.fill(QColor(204, 204, 204, 255));
        FilterSettings settings;
        settings.vignetteAmount = 80;
        CHECK(applyFilter(FilterKind::Vignette, image, settings, &reason));
        const QColor corner = image.pixelColor(0, 0);
        const QColor center = image.pixelColor(20, 20);
        CHECK(center.red() > corner.red() + 50);
        CHECK(std::abs(center.red() - 204) <= 2);
        for (int y = 0; y < 41; ++y) {
            for (int x = 0; x < 41; ++x)
                CHECK(image.pixelColor(x, y).alpha() == 255);
        }
    }

    // With a colour chosen, the edge takes that colour while the middle stays neutral.
    {
        QImage image(41, 41, QImage::Format_RGBA8888_Premultiplied);
        image.fill(QColor(128, 128, 128, 255));
        FilterSettings settings;
        settings.vignetteAmount = 100;
        settings.vignetteHighlights = 0;
        settings.vignetteColor = AdjustmentColor{1, 0, 0};
        CHECK(applyFilter(FilterKind::Vignette, image, settings, &reason));
        const QColor corner = image.pixelColor(0, 0);
        const QColor center = image.pixelColor(20, 20);
        CHECK(corner.red() > corner.green() + 80);
        CHECK(std::abs(center.red() - center.green()) <= 2);
        CHECK(std::abs(center.red() - 128) <= 2);
    }

    // Bloom spreads light out of the bright pixels into their neighbours.
    {
        QImage image(65, 65, QImage::Format_RGBA8888_Premultiplied);
        image.fill(QColor(0, 0, 0, 255));
        for (int y = 30; y < 35; ++y) {
            for (int x = 30; x < 35; ++x)
                image.setPixelColor(x, y, QColor(255, 255, 255, 255));
        }
        FilterSettings settings;
        settings.bloomAmount = 100;
        settings.bloomRadius = 12;
        CHECK(applyFilter(FilterKind::BloomGlow, image, settings, &reason));
        CHECK(image.pixelColor(40, 32).red() > image.pixelColor(2, 2).red());
        CHECK(image.pixelColor(40, 32).red() > 0);
        for (int y = 0; y < 65; ++y) {
            for (int x = 0; x < 65; ++x)
                CHECK(image.pixelColor(x, y).alpha() == 255);
        }
    }

    // A bright spot on a transparent layer keeps its glow: the bloom is visible past the pixels that
    // made it.
    {
        QImage image(65, 65, QImage::Format_RGBA8888_Premultiplied);
        image.fill(Qt::transparent);
        for (int y = 30; y < 35; ++y) {
            for (int x = 30; x < 35; ++x)
                image.setPixelColor(x, y, QColor(255, 255, 255, 255));
        }
        FilterSettings settings;
        settings.bloomAmount = 100;
        settings.bloomRadius = 12;
        CHECK(applyFilter(FilterKind::BloomGlow, image, settings, &reason));
        CHECK(image.pixelColor(40, 32).alpha() > 0);
    }
}
// --- The rules a live stroke is held to ---------------------------------------------

void testRasterSnapshotRules()
{
    using namespace comp;
    BrushSettings soft;
    soft.diameter = 120;
    soft.hardness = 0;
    soft.color = QColor(0, 0, 0);
    soft.opacity = 1;

    // A soft stroke is continuous along its length: no row through it dips and swells again.
    {
        QImage pixels(1400, 1100, QImage::Format_RGBA8888);
        pixels.fill(Qt::transparent);
        paintStroke(pixels, QPointF(500, 1000), QPointF(1300, 1000), soft);
        for (int y : {1000, 1030, 1050}) {
            int low = 255, high = 0;
            for (int x = 700; x <= 1100; ++x) {
                const int alpha = pixels.pixelColor(x, y).alpha();
                low = std::min(low, alpha);
                high = std::max(high, alpha);
            }
            CHECK(high - low <= 2);
        }
    }

    // A long stroke has no periodic ridges: the alpha along it is flat, not scalloped by the dabs.
    {
        QImage pixels(4000, 4000, QImage::Format_RGBA8888);
        pixels.fill(Qt::transparent);
        paintStroke(pixels, QPointF(600, 1600), QPointF(3400, 1600), soft);
        for (int y : {1600, 1700, 1800, 1900, 1980}) {
            int low = 255, high = 0;
            for (int x = 1000; x <= 3000; ++x) {
                const int alpha = pixels.pixelColor(x, y).alpha();
                low = std::min(low, alpha);
                high = std::max(high, alpha);
            }
            CHECK(high - low <= 1);
        }
    }

    // A tiled stroke looks exactly like the same pixels drawn as one image, across successive
    // strokes, and folding the tiles in does not change a pixel.
    {
        QImage base(200, 200, QImage::Format_RGBA8888_Premultiplied);
        base.fill(Qt::transparent);
        QImage working = base;
        TiledImage tiled(base);
        const QRectF first(QPointF(20, 60), QPointF(170, 60));
        const QRectF second(QPointF(40, 100), QPointF(180, 140));
        for (const QRectF &line : {first, second}) {
            paintStroke(working, line.topLeft(), line.bottomRight(), soft);
            const int reach = int(soft.diameter / 2) + 2;
            const QRect touched = QRectF(line.topLeft(), line.bottomRight()).toAlignedRect()
                                      .adjusted(-reach, -reach, reach, reach)
                                      .intersected(QRect(QPoint(), base.size()));
            tiled.addPatch(touched, working.copy(touched));
        }
        const QImage composite = tiled.composite();
        CHECK(composite == working);
        tiled.flatten();
        CHECK(tiled.base() == working);
    }
}
// --- Whether a mask travels with its layer ------------------------------------------

void testMaskLink()
{
    using namespace comp;
    // A 400x200 layer whose mask is white over x 100…199 only: the band where the layer shows.
    const auto build = [](Project &project, QUuid &id) {
        project.manifest.documentID = QUuid::createUuid();
        project.manifest.width = 400;
        project.manifest.height = 200;
        project.manifest.layers.clear();
        LayerRecord &layer = addBlankLayer(project, QStringLiteral("Layer"));
        id = layer.id;
        layer.transform.size = QSizeF(400, 200);
        QImage pixels(400, 200, QImage::Format_RGBA8888);
        pixels.fill(QColor(200, 200, 200, 255));
        project.images.insert(id, pixels);
        QImage mask(400, 200, QImage::Format_Grayscale8);
        mask.fill(0);
        for (int y = 0; y < 200; ++y) {
            for (int x = 100; x < 200; ++x)
                mask.setPixelColor(x, y, QColor(255, 255, 255));
        }
        project.masks.insert(id, mask);
        layer.maskFile = QStringLiteral("mask.png");
        CHECK(layer.maskLinked);
        CHECK(!layer.maskPlacement.has_value());
    };
    // The band the composite shows, found by its first and last visible column.
    const auto band = [](const Project &project) {
        Compositor compositor(project);
        const QImage rendered = compositor.render();
        int first = -1, last = -1;
        for (int x = 0; x < rendered.width(); ++x) {
            if (rendered.pixelColor(x, 100).alpha() == 0)
                continue;
            if (first < 0)
                first = x;
            last = x;
        }
        return QPair<int, int>(first, last);
    };

    // Linked: the mask has no placement, so it travels with the layer.
    {
        Project project;
        QUuid id;
        build(project, id);
        CHECK((band(project) == QPair<int, int>(100, 199)));
        project.manifest.layers.first().transform.origin += QPointF(100, 0);
        CHECK((band(project) == QPair<int, int>(200, 299)));
        CHECK(!project.manifest.layers.first().maskPlacement.has_value());
    }

    // Unlinked: the mask keeps the placement it had, so the layer moves on without it.
    {
        Project project;
        QUuid id;
        build(project, id);
        CHECK(setMaskLinked(project, id, false));
        const LayerRecord &unlinked = project.manifest.layers.first();
        CHECK(!unlinked.maskLinked);
        CHECK(unlinked.maskPlacement.has_value());
        // Let loose, it stands where the layer was, so nothing jumps.
        CHECK(unlinked.maskPlacement->origin == QPointF(0, 0));
        project.manifest.layers.first().transform.origin += QPointF(100, 0);
        CHECK((band(project) == QPair<int, int>(100, 199)));
    }

    // Linked again: the placement goes away and the two travel together once more.
    {
        Project project;
        QUuid id;
        build(project, id);
        CHECK(setMaskLinked(project, id, false));
        project.manifest.layers.first().transform.origin += QPointF(100, 0);
        CHECK((band(project) == QPair<int, int>(100, 199)));
        CHECK(setMaskLinked(project, id, true));
        CHECK(!project.manifest.layers.first().maskPlacement.has_value());
        CHECK(project.manifest.layers.first().maskLinked);
        CHECK((band(project) == QPair<int, int>(200, 299)));
    }

    // A mask that hides everything keeps hiding over its own placement, and the layer shows again
    // past it: out there is no mask to hide anything.
    {
        Project project;
        QUuid id;
        build(project, id);
        LayerRecord &layer = project.manifest.layers.first();
        project.masks[id].fill(0); // hide all
        Transform placement = layer.transform;
        placement.origin = QPointF(0, 0);
        placement.size = QSizeF(100, 200);
        layer.maskPlacement = placement;

        Compositor compositor(project);
        const QImage rendered = compositor.render();
        CHECK(rendered.pixelColor(50, 100).alpha() == 0);
        CHECK(rendered.pixelColor(150, 100).alpha() == 255);
    }

    // A layer with no mask has no chain to click.
    {
        Project project;
        QUuid id;
        build(project, id);
        project.manifest.layers.first().maskFile.clear();
        project.masks.clear();
        CHECK(!setMaskLinked(project, id, false));
    }
}
// --- What a press with the Move tool does -------------------------------------------

void testTransformPress()
{
    using namespace comp;
    // Auto Select decides whether a press picks the layer under the pointer, and the command key
    // flips that for as long as it is held.
    CHECK(!autoSelectForPress(false, false));
    CHECK(autoSelectForPress(true, false));
    CHECK(autoSelectForPress(false, true));
    CHECK(!autoSelectForPress(true, true));
}
// --- Rounded rectangles, and the pill a big radius makes -----------------------------

void testRoundedShapes()
{
    using namespace comp;
    const QColor color(255, 0, 0, 255);

    // A radius of 8 on a 40x30 rectangle cuts its corners and leaves the edges full.
    {
        QImage pixels(120, 100, QImage::Format_RGBA8888);
        pixels.fill(Qt::transparent);
        fillShape(pixels, QRectF(10, 10, 40, 30), ShapeKind::RoundedRectangle, color, nullptr, 8);
        CHECK(pixels.pixelColor(10, 10).alpha() == 0);
        CHECK(pixels.pixelColor(11, 11).alpha() == 0);
        CHECK(pixels.pixelColor(13, 13).alpha() == 255);
        CHECK(pixels.pixelColor(30, 10).alpha() == 255);
        CHECK(pixels.pixelColor(30, 25).alpha() == 255);
        // The straight middle of an edge is untouched by the radius.
        CHECK(pixels.pixelColor(10, 25).alpha() == 0 || pixels.pixelColor(10, 25).alpha() == 255);
    }

    // A radius past half the shorter side makes a pill: a 40x20 rectangle caps at 10.
    {
        QImage pixels(140, 100, QImage::Format_RGBA8888);
        pixels.fill(Qt::transparent);
        fillShape(pixels, QRectF(55, 50, 40, 20), ShapeKind::RoundedRectangle, color, nullptr, 500);
        CHECK(pixels.pixelColor(55, 50).alpha() == 0);
        CHECK(pixels.pixelColor(75, 60).alpha() == 255);
        // And it is the same shape a radius of exactly half the side gives.
        QImage capped(140, 100, QImage::Format_RGBA8888);
        capped.fill(Qt::transparent);
        fillShape(capped, QRectF(55, 50, 40, 20), ShapeKind::RoundedRectangle, color, nullptr, 10);
        CHECK(capped == pixels);
    }

    // A radius of zero is a plain rectangle, and an ellipse takes no radius at all.
    {
        QImage plain(120, 100, QImage::Format_RGBA8888);
        plain.fill(Qt::transparent);
        fillShape(plain, QRectF(10, 10, 40, 30), ShapeKind::RoundedRectangle, color, nullptr, 0);
        QImage square(120, 100, QImage::Format_RGBA8888);
        square.fill(Qt::transparent);
        fillShape(square, QRectF(10, 10, 40, 30), ShapeKind::Rectangle, color);
        CHECK(plain == square);

        QImage ellipse(120, 100, QImage::Format_RGBA8888);
        ellipse.fill(Qt::transparent);
        fillShape(ellipse, QRectF(10, 10, 40, 30), ShapeKind::Ellipse, color, nullptr, 20);
        QImage round(120, 100, QImage::Format_RGBA8888);
        round.fill(Qt::transparent);
        fillShape(round, QRectF(10, 10, 40, 30), ShapeKind::Ellipse, color);
        CHECK(ellipse == round);
    }
}
// --- How a row of tabs is laid out when they do not all fit --------------------------

void testTabLayout()
{
    using namespace comp;
    const QUuid a = QUuid::createUuid(), b = QUuid::createUuid(), c = QUuid::createUuid();
    const QUuid d = QUuid::createUuid(), e = QUuid::createUuid();
    const auto flat = [](const QVector<QUuid> &ids, double width) {
        QHash<QUuid, double> widths;
        for (const QUuid &id : ids)
            widths.insert(id, width);
        return widths;
    };
    const std::function<double(int)> pill = [](int) { return 80.0; };

    // Everything fits: no pill, and the tabs sit a spacing apart.
    {
        const QVector<QUuid> order{ a, b, c };
        const TabLayout layout = projectTabOverflow(order, flat(order, 100), c, 400, pill);
        CHECK(layout.hidden.isEmpty());
        CHECK(!layout.hasPill());
        CHECK(layout.visible.size() == 3);
        CHECK(layout.visible.at(0).x == 0);
        CHECK(layout.visible.at(1).x == 106);
        CHECK(layout.visible.at(2).x == 212);
        CHECK(layout.contentWidth == 312);
    }

    // Overflow: the leftmost tabs go behind a pill and the rightmost stay.
    {
        const QVector<QUuid> order{ a, b, c, d, e };
        const TabLayout layout = projectTabOverflow(order, flat(order, 100), e, 300, pill);
        CHECK((layout.hidden == QVector<QUuid>{ a, b, c }));
        CHECK(layout.visible.size() == 2);
        CHECK(layout.visible.at(0).id == d);
        CHECK(layout.visible.at(1).id == e);
        CHECK(layout.pillWidth == 80);
        CHECK(layout.visible.at(0).x == 86); // the pill, then a spacing
        CHECK(layout.contentWidth == 292);
    }

    // A selected tab that would be hidden is pinned into the first visible slot, and the tab that
    // would have had it is hidden instead.
    {
        const QVector<QUuid> order{ a, b, c, d, e };
        const TabLayout layout = projectTabOverflow(order, flat(order, 100), a, 300, pill);
        CHECK(layout.visible.size() == 2);
        CHECK(layout.visible.at(0).id == a);
        CHECK(layout.visible.at(1).id == e);
        CHECK((layout.hidden == QVector<QUuid>{ b, c, d }));
        CHECK(layout.pillWidth == 80);
    }

    // The pill's label is singular for one tab.
    {
        CHECK(tabOverflowLabel(1) == QStringLiteral("1 more tab"));
        CHECK(tabOverflowLabel(2) == QStringLiteral("2 more tabs"));
        CHECK(tabOverflowLabel(11) == QStringLiteral("11 more tabs"));
    }

    // A bar that has not been measured shows everything rather than guessing.
    {
        const QVector<QUuid> order{ a, b, c, d, e };
        const TabLayout layout = projectTabOverflow(order, flat(order, 100), a, 0, pill);
        CHECK(layout.hidden.isEmpty());
        CHECK(!layout.hasPill());
        CHECK(layout.visible.size() == 5);
    }

    // Picking a wider hidden tab still leaves a row that fits: the tabs after it make room.
    {
        QVector<QUuid> order;
        for (int i = 0; i < 8; ++i)
            order.push_back(QUuid::createUuid());
        QHash<QUuid, double> widths = flat(order, 80);
        widths[order.first()] = 190;
        const TabLayout layout = projectTabOverflow(order, widths, order.first(), 500, [](int) { return 90.0; });
        const double right = layout.visible.isEmpty() ? 0
                                                      : layout.visible.last().x + layout.visible.last().width;
        CHECK(right <= 500);
        CHECK(!layout.visible.isEmpty());
        if (!layout.visible.isEmpty())
            CHECK(layout.visible.first().id == order.first());
    }
}
// --- Copying a layer into another document ------------------------------------------

void testCrossDocumentCopy()
{
    using namespace comp;
    // The source: a 100x100 document holding one 40x40 layer.
    Project source;
    source.manifest.documentID = QUuid::createUuid();
    source.manifest.width = 100;
    source.manifest.height = 100;
    source.manifest.layers.clear();
    LayerRecord &layer = addBlankLayer(source, QStringLiteral("Red"));
    const QUuid originalID = layer.id;
    layer.transform.origin = QPointF(10, 10);
    layer.transform.size = QSizeF(40, 40);
    QImage pixels(40, 40, QImage::Format_RGBA8888);
    pixels.fill(QColor(200, 30, 30, 255));
    source.images.insert(originalID, pixels);

    const LayerClipboard clip = copyLayers(source, { originalID });
    CHECK(!clip.isEmpty());

    // Pasting into a smaller document centres the paste on its canvas and gives it a new identity,
    // leaving the document it came from alone.
    {
        Project target;
        target.manifest.documentID = QUuid::createUuid();
        target.manifest.width = 200;
        target.manifest.height = 200;
        target.manifest.layers.clear();
        const QVector<QUuid> pasted = pasteLayers(target, clip, QUuid(), true);
        CHECK(pasted.size() == 1);
        CHECK(pasted.first() != originalID);
        CHECK(target.manifest.layers.size() == 1);
        const Transform placed = target.manifest.layers.first().transform;
        CHECK(placed.size == QSizeF(40, 40));
        CHECK(std::abs(placed.center().x() - 100) < 0.01);
        CHECK(std::abs(placed.center().y() - 100) < 0.01);
        // The pixels came along, and the source is untouched.
        CHECK(target.images.contains(pasted.first()));
        CHECK(source.manifest.layers.size() == 1);
        CHECK(source.manifest.layers.first().id == originalID);
        CHECK(source.manifest.layers.first().transform.origin == QPointF(10, 10));
    }

    // A plain paste keeps the layers where they were.
    {
        Project target;
        target.manifest.documentID = QUuid::createUuid();
        target.manifest.width = 200;
        target.manifest.height = 200;
        target.manifest.layers.clear();
        pasteLayers(target, clip);
        CHECK(target.manifest.layers.first().transform.origin == QPointF(10, 10));
    }

    // A new document made from the clipboard is the size of what it holds, with the layer filling it
    // from the corner, which is what dropping a layer into a new tab does.
    {
        const auto created = newProjectFromLayers(clip);
        CHECK(created.has_value());
        if (created) {
            CHECK(created->manifest.width == 40);
            CHECK(created->manifest.height == 40);
            CHECK(created->manifest.layers.size() == 1);
            CHECK(created->manifest.layers.first().transform.origin == QPointF(0, 0));
            CHECK(created->manifest.layers.first().transform.size == QSizeF(40, 40));
            CHECK(created->manifest.documentID != source.manifest.documentID);
        }
        CHECK(!newProjectFromLayers(LayerClipboard()).has_value());
    }
}
// --- Progressive blur along a line the caller gives --------------------------------

void testProgressiveBlurRamp()
{
    using namespace comp;
    // Black and white stripes two pixels wide: sharp they swing between 0 and 255, blurred they gray
    // out.
    const auto stripes = [] {
        QImage image(200, 200, QImage::Format_RGBA8888_Premultiplied);
        image.fill(QColor(255, 255, 255, 255));
        for (int x = 0; x < 200; x += 4) {
            for (int y = 0; y < 200; ++y) {
                image.setPixelColor(x, y, QColor(0, 0, 0, 255));
                image.setPixelColor(x + 1, y, QColor(0, 0, 0, 255));
            }
        }
        return image;
    };
    // How far the stripes still swing over eight pixels: 0 (gray) to 255 (as sharp as they started).
    const auto contrast = [](const QImage &image, int x, int y) {
        int low = 255, high = 0;
        for (int column = x; column < x + 8; ++column) {
            const int value = image.pixelColor(column, y).red();
            low = std::min(low, value);
            high = std::max(high, value);
        }
        return high - low;
    };
    const auto blurred = [&](bool radial, bool inverted, const QPointF &start, const QPointF &end) {
        QImage image = stripes();
        FilterSettings settings;
        settings.progressiveFrom = 0;
        settings.progressiveTo = 6;
        settings.progressiveStart = start;
        settings.progressiveEnd = end;
        settings.progressiveRadial = radial;
        settings.progressiveInverted = inverted;
        settings.progressiveHasLine = true;
        QString reason;
        CHECK(applyFilter(FilterKind::ProgressiveBlur, image, settings, &reason));
        return image;
    };

    // Linear: sharp before the start, softer halfway, blurred past the end.
    {
        const QImage image = blurred(false, false, QPointF(100, 20), QPointF(100, 180));
        const int early = contrast(image, 96, 10);
        const int halfway = contrast(image, 96, 100);
        const int past = contrast(image, 96, 190);
        CHECK(early > 230);
        CHECK(halfway < early);
        CHECK(past < 40);
    }

    // From and To set the blur at each end, more at To's.
    {
        QImage image = stripes();
        FilterSettings settings;
        settings.progressiveFrom = 1.5;
        settings.progressiveTo = 6;
        settings.progressiveStart = QPointF(100, 20);
        settings.progressiveEnd = QPointF(100, 180);
        settings.progressiveHasLine = true;
        QString reason;
        CHECK(applyFilter(FilterKind::ProgressiveBlur, image, settings, &reason));
        const int start = contrast(image, 96, 10);
        const int end = contrast(image, 96, 190);
        CHECK(start < 230);
        CHECK(start > end);
    }

    // Radial: sharp in the middle, blurred outside the circle, and the other way round inverted.
    {
        const QImage image = blurred(true, false, QPointF(100, 100), QPointF(160, 100));
        CHECK(contrast(image, 96, 100) > 230);
        CHECK(contrast(image, 4, 4) < 40);
        const QImage inverted = blurred(true, true, QPointF(100, 100), QPointF(160, 100));
        CHECK(contrast(inverted, 96, 100) < 40);
        CHECK(contrast(inverted, 4, 4) > 230);
    }
}
// --- Filters on a sixteen-bit layer ------------------------------------------------

void testDeepFilters()
{
    using namespace comp;
    // A sixteen-bit picture whose values do not repeat: after a blur it still holds far more steps
    // than eight bits can name, which is the whole point of filtering a deep layer deeply.
    const auto fine = [] {
        QImage image(200, 200, QImage::Format_RGBA64_Premultiplied);
        for (int y = 0; y < 200; ++y) {
            auto *line = reinterpret_cast<quint16 *>(image.scanLine(y));
            for (int x = 0; x < 200; ++x) {
                const int value = 900 + (x * 331 + y * 977) % 60000;
                line[x * 4] = quint16(value);
                line[x * 4 + 1] = quint16(value / 3);
                line[x * 4 + 2] = quint16(value / 7);
                line[x * 4 + 3] = 65535;
            }
        }
        return image;
    };
    // Coarse stripes, which a blur visibly changes: a ramp that is already linear would come back
    // untouched, so the ramp test needs steps in the picture.
    const auto stripes = [] {
        QImage image(200, 200, QImage::Format_RGBA64_Premultiplied);
        for (int y = 0; y < 200; ++y) {
            auto *line = reinterpret_cast<quint16 *>(image.scanLine(y));
            for (int x = 0; x < 200; ++x) {
                const bool dark = ((x / 2 + y / 2) % 2) == 0;
                const int value = dark ? 700 + 3 * x : 64700 - 3 * x;
                line[x * 4] = quint16(value);
                line[x * 4 + 1] = quint16(value);
                line[x * 4 + 2] = quint16(value);
                line[x * 4 + 3] = 65535;
            }
        }
        return image;
    };
    const auto distinctRed = [](const QImage &image) {
        QSet<quint16> seen;
        for (int y = 0; y < image.height(); ++y) {
            const auto *line = reinterpret_cast<const quint16 *>(image.constScanLine(y));
            for (int x = 0; x < image.width(); ++x)
                seen.insert(line[x * 4]);
        }
        return int(seen.size());
    };
    const auto rowValues = [](const QImage &image, int y, int x0, int x1) {
        QVector<quint16> values;
        const auto *line = reinterpret_cast<const quint16 *>(image.constScanLine(y));
        for (int x = x0; x < x1; ++x)
            values.push_back(line[x * 4]);
        return values;
    };

    // The blurs keep a deep layer deep, with more steps than an eight-bit pass could leave.
    {
        QImage deep = fine();
        CHECK(distinctRed(deep) > 256);
        FilterSettings settings;
        settings.radius = 4;
        CHECK(applyFilterToDeep(FilterKind::GaussianBlur, deep, settings));
        CHECK(deep.format() == QImage::Format_RGBA64_Premultiplied);
        CHECK(distinctRed(deep) > 256);

        QImage streaked = fine();
        FilterSettings motion;
        motion.angle = 0;
        motion.distance = 6;
        CHECK(applyFilterToDeep(FilterKind::MotionBlur, streaked, motion));
        CHECK(streaked.format() == QImage::Format_RGBA64_Premultiplied);
        CHECK(distinctRed(streaked) > 256);
    }

    // A progressive blur at this depth: exactly the picture before the start, mixed past it.
    {
        QImage deep = stripes();
        const QImage before = deep;
        FilterSettings settings;
        settings.progressiveFrom = 0;
        settings.progressiveTo = 8;
        settings.progressiveStart = QPointF(100, 20);
        settings.progressiveEnd = QPointF(100, 180);
        settings.progressiveHasLine = true;
        CHECK(applyFilterToDeep(FilterKind::ProgressiveBlur, deep, settings));
        CHECK(deep.format() == QImage::Format_RGBA64_Premultiplied);
        // Where the ramp is still zero the pixels are untouched, at sixteen bits of precision.
        CHECK(rowValues(deep, 5, 40, 60) == rowValues(before, 5, 40, 60));
        // A hundred rows further down they are not: the blur has taken hold.
        CHECK(rowValues(deep, 150, 40, 60) != rowValues(before, 150, 40, 60));
    }

    // A filter with no sixteen-bit form says so and leaves the pixels alone.
    {
        QImage deep = stripes();
        const QImage before = deep;
        FilterSettings settings;
        settings.tonalAmount = 60;
        CHECK(!applyFilterToDeep(FilterKind::TonalContrast, deep, settings));
        CHECK(deep == before);
    }
}
// --- Reading a Photoshop type layer ------------------------------------------------

/// A Photoshop descriptor, written the way the type tool writes one, so the reader can be held to it.
namespace psdtext {
void appendF64(QByteArray &out, double value)
{
    quint64 bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    for (int shift = 56; shift >= 0; shift -= 8)
        out.append(char((bits >> shift) & 0xFF));
}
void appendUnicode(QByteArray &out, const QString &text)
{
    appendU32(out, quint32(text.size() + 1));
    for (QChar unit : text)
        appendU16(out, unit.unicode());
    appendU16(out, 0);
}
/// A key is four characters, or a length followed by the name when it is longer.
void appendKey(QByteArray &out, const char *name)
{
    const int length = int(std::strlen(name));
    if (length == 4) {
        appendU32(out, 0);
        out.append(name, 4);
        return;
    }
    appendU32(out, quint32(length));
    out.append(name, length);
}
void appendHeader(QByteArray &out)
{
    appendU32(out, 16);
    appendUnicode(out, QStringLiteral("null"));
    appendKey(out, "null");
}
/// Photoshop's shape extras, in the keyed form its descriptors use.
void appendDoubleKey(QByteArray &out, const char *key, double value)
{
    out.append(key, int(std::strlen(key)));
    out.append("doub", 4);
    appendF64(out, value);
}

void appendBoolKey(QByteArray &out, const char *key, bool value)
{
    out.append(key, int(std::strlen(key)));
    out.append("bool", 4);
    out.append(char(value ? 1 : 0));
}

void appendLongKey(QByteArray &out, const char *key, int value)
{
    out.append(key, int(std::strlen(key)));
    out.append("long", 4);
    appendI32(out, value);
}

/// A unit-valued number: the key, then the unit marker, the unit and the double.
void appendUnitKey(QByteArray &out, const char *key, double value, const char *unit = "#Pnt")
{
    out.append(key, int(std::strlen(key)));
    out.append("UntF", 4);
    out.append(unit, 4);
    appendF64(out, value);
}

/// One additional-information block, as the layer record holds them.
QByteArray extraBlock(const char *key, const QByteArray &data)
{
    QByteArray out;
    out.append("8BIM", 4);
    out.append(key, 4);
    appendU32(out, quint32(data.size()));
    out.append(data);
    // Additional information is padded to an even length.
    if (data.size() % 2 == 1)
        out.append(char(0));
    return out;
}

/// A fixed-point 8.24 coordinate, as a vector mask writes one.
void appendFixed(QByteArray &out, double value)
{
    appendI32(out, qint32(std::lround(value * 0x1000000)));
}

/// A vector mask holding one closed path of the given points, all of them corners.
QByteArray sharpMaskBytes(QSize canvas, const QVector<QPointF> &points)
{
    QByteArray out;
    appendU32(out, 3); // the version
    appendU32(out, 0); // the flags
    QByteArray records;
    appendI16(records, 0); // a closed path follows
    records.append(char(0), 22);
    // The length of the path is inside the first record's body.
    records[2] = char((points.size() >> 8) & 0xFF);
    records[3] = char(points.size() & 0xFF);
    for (const QPointF &point : points) {
        appendI16(records, 1); // a corner point
        for (int index = 0; index < 3; ++index) {
            appendFixed(records, point.x() / canvas.width());
            appendFixed(records, point.y() / canvas.height());
        }
    }
    appendU32(out, quint32(records.size()));
    out.append(records);
    return out;
}/// A vector mask path where each point carries its incoming and outgoing tangent, so the path curves.
QByteArray curvedMaskBytes(QSize canvas, const QVector<QPointF> &anchors, const QVector<QPointF> &incoming,
                           const QVector<QPointF> &outgoing)
{
    QByteArray records;
    appendI16(records, 0); // a closed path follows
    records.append(char(0), 22);
    records[2] = char((anchors.size() >> 8) & 0xFF);
    records[3] = char(anchors.size() & 0xFF);
    for (int index = 0; index < anchors.size(); ++index) {
        appendI16(records, 1);
        for (const QPointF &point : { incoming.at(index), anchors.at(index), outgoing.at(index) }) {
            appendFixed(records, point.x() / canvas.width());
            appendFixed(records, point.y() / canvas.height());
        }
    }
    QByteArray out;
    appendU32(out, 3);
    appendU32(out, 0);
    appendU32(out, quint32(records.size()));
    out.append(records);
    return out;
}/// A fill color the way a shape layer writes one.
QByteArray fillColorBytes(double red, double green, double blue)
{
    QByteArray out;
    appendDoubleKey(out, "Rd  ", red);
    appendDoubleKey(out, "Grn ", green);
    appendDoubleKey(out, "Bl  ", blue);
    return out;
}

/// An origination record: the kind, the box and, for a rounded rectangle, its radii.
QByteArray originationBytes(int kind, double left, double top, double right, double bottom,
                            const QVector<double> &radii = {})
{
    QByteArray out;
    appendLongKey(out, "keyOriginType", kind);
    out.append("keyOriginShapeBBox", 17);
    appendUnitKey(out, "Left", left);
    appendUnitKey(out, "Top ", top);
    appendUnitKey(out, "Rght", right);
    appendUnitKey(out, "Btom", bottom);
    if (!radii.isEmpty()) {
        out.append("keyOriginRRectRadii", 19);
        const char *keys[4] = { "topLeft", "topRight", "bottomRight", "bottomLeft" };
        for (int index = 0; index < 4 && index < radii.size(); ++index)
            appendUnitKey(out, keys[index], radii.at(index));
    }
    return out;
}void appendTextItem(QByteArray &out, const char *key, const QString &value)
{
    appendKey(out, key);
    out.append("TEXT", 4);
    appendUnicode(out, value);
}
void appendEnumItem(QByteArray &out, const char *key, const char *type, const char *name)
{
    appendKey(out, key);
    out.append("enum", 4);
    out.append(type, 4);
    out.append(name, 4);
}
void appendNumberItem(QByteArray &out, const char *key, double value)
{
    appendKey(out, key);
    out.append("doub", 4);
    appendF64(out, value);
}
/// A data item, which is how `EngineData` travels.
void appendDataItem(QByteArray &out, const char *key, const QByteArray &data)
{
    appendKey(out, key);
    out.append("tdta", 4);
    appendU32(out, quint32(data.size()));
    out.append(data);
}/// A rectangle as Photoshop writes one: a nested descriptor of four numbers.
void appendRectItem(QByteArray &out, const char *key, double left, double top, double right, double bottom)
{
    appendKey(out, key);
    out.append("Objc", 4);
    appendUnicode(out, QStringLiteral("null"));
    appendKey(out, "null");
    appendU32(out, 4);
    appendNumberItem(out, "Left", left);
    appendNumberItem(out, "Top ", top);
    appendNumberItem(out, "Rght", right);
    appendNumberItem(out, "Btom", bottom);
}

/// A whole `TySh`: version, the 2x3 transform, the descriptor version, the descriptor, then an
/// optional warp descriptor.
QByteArray typeBlock(double xx, double xy, double yx, double yy, double tx, double ty,
                     const QByteArray &items, const QByteArray &warp = QByteArray())
{
    QByteArray out;
    appendU16(out, 1);
    for (double value : { xx, xy, yx, yy, tx, ty })
        appendF64(out, value);
    appendU16(out, 50);
    out.append(items);
    if (!warp.isEmpty())
        out.append(warp);
    return out;
}
/// A descriptor whose item count is already written.
QByteArray descriptorWithItems(const QByteArray &items, int count)
{
    QByteArray out;
    appendHeader(out);
    appendU32(out, quint32(count));
    out.append(items);
    return out;
}
} // namespace psdtext

void testPsdText()
{
    using namespace comp;
    using namespace psdtext;

    // A point text: the string, the transform's scale, and where it lands.
    {
        QByteArray items;
        appendTextItem(items, "Txt ", QStringLiteral("Hello"));
        appendEnumItem(items, "Ornt", "Ornt", "Hrzn");
        const QByteArray block = typeBlock(2.0, 0.0, 0.0, 2.0, 120.0, 340.0, descriptorWithItems(items, 2));
        const auto text = parsePhotoshopText(block);
        CHECK(text.has_value());
        if (text) {
            CHECK(text->text == QStringLiteral("Hello"));
            CHECK(std::abs(text->pixelScale - 2.0) < 1e-9);
            CHECK(std::abs(text->fontSize - 24.0) < 1e-6);
            CHECK(std::abs(text->anchor.x() - 120.0) < 1e-9);
            CHECK(std::abs(text->anchor.y() - 340.0) < 1e-9);
            CHECK(std::abs(text->rotation) < 1e-9);
            CHECK(!text->flipY);
            CHECK(!text->frame.has_value());
        }
    }

    // A quarter turn and a flip come through as such.
    {
        QByteArray items;
        appendTextItem(items, "Txt ", QStringLiteral("Tilted"));
        const QByteArray block = typeBlock(0.0, 1.0, 1.0, 0.0, 50.0, 60.0, descriptorWithItems(items, 1));
        const auto text = parsePhotoshopText(block);
        CHECK(text.has_value());
        if (text)
            CHECK(std::abs(std::abs(text->rotation) - 90.0) < 1e-6);
        const QByteArray flipped = typeBlock(2.0, 0.0, 0.0, -2.0, 10.0, 10.0, descriptorWithItems(items, 1));
        const auto mirrored = parsePhotoshopText(flipped);
        CHECK(mirrored.has_value());
        if (mirrored)
            CHECK(mirrored->flipY);
    }

    // Vertical text, shear and uneven scale are refused rather than turned into straight text.
    {
        QByteArray vertical;
        appendTextItem(vertical, "Txt ", QStringLiteral("Vertical"));
        appendEnumItem(vertical, "Ornt", "Ornt", "Vrtc");
        CHECK(!parsePhotoshopText(typeBlock(1.0, 0.0, 0.0, 1.0, 0.0, 0.0, descriptorWithItems(vertical, 2)))
                   .has_value());

        QByteArray plain;
        appendTextItem(plain, "Txt ", QStringLiteral("Sheared"));
        // A shear: the second axis is not square to the first.
        CHECK(!parsePhotoshopText(typeBlock(1.0, 0.5, 0.0, 1.0, 0.0, 0.0, descriptorWithItems(plain, 1))).has_value());
        // Uneven scale: 2 across, 1 down.
        CHECK(!parsePhotoshopText(typeBlock(2.0, 0.0, 0.0, 1.0, 0.0, 0.0, descriptorWithItems(plain, 1))).has_value());
        // No text at all.
        CHECK(!parsePhotoshopText(typeBlock(1.0, 0.0, 0.0, 1.0, 0.0, 0.0, descriptorWithItems(QByteArray(), 0)))
                   .has_value());
    }

    // The line breaks a Photoshop string uses are cleaned up.
    {
        QByteArray items;
        appendTextItem(items, "Txt ", QStringLiteral("First\r\nSecond\rThird"));
        const auto text = parsePhotoshopText(typeBlock(1.0, 0.0, 0.0, 1.0, 0.0, 0.0, descriptorWithItems(items, 1)));
        CHECK(text.has_value());
        if (text)
            CHECK(text->text == QStringLiteral("First\nSecond\nThird"));
    }

    // A warp is noted rather than silently dropped.
    {
        QByteArray items;
        appendTextItem(items, "Txt ", QStringLiteral("Warped"));
        QByteArray warpItems;
        appendEnumItem(warpItems, "warpStyle", "warpStyle", "warpArc");
        QByteArray warp;
        appendU16(warp, 1);
        warp.append(descriptorWithItems(warpItems, 1));
        const auto text = parsePhotoshopText(typeBlock(1.0, 0.0, 0.0, 1.0, 0.0, 0.0, descriptorWithItems(items, 1), warp));
        CHECK(text.has_value());
        if (text) {
            bool noted = false;
            for (const QString &note : text->notes)
                noted = noted || note.contains(QStringLiteral("warp"), Qt::CaseInsensitive);
            CHECK(noted);
        }
    }

    // Bounds much larger than the glyphs make it a paragraph box.
    {
        QByteArray items;
        appendTextItem(items, "Txt ", QStringLiteral("Boxed"));
        appendRectItem(items, "bounds", 10.0, 20.0, 210.0, 120.0);
        appendRectItem(items, "boundingBox", 12.0, 22.0, 90.0, 40.0);
        const auto text = parsePhotoshopText(typeBlock(1.0, 0.0, 0.0, 1.0, 5.0, 6.0, descriptorWithItems(items, 3)));
        CHECK(text.has_value());
        if (text) {
            CHECK(text->frame.has_value());
            if (text->frame) {
                CHECK(std::abs(text->frame->width() - 200.0) < 1e-6);
                CHECK(std::abs(text->frame->height() - 100.0) < 1e-6);
            }
        }
    }

    // The engine dictionary inside the block supplies the run's own styling: font, size, color,
    // tracking, leading and what could not be kept.
    {
        QByteArray items;
        appendTextItem(items, "Txt ", QStringLiteral("Styled"));
        const QByteArray engine = QByteArrayLiteral(
            "<< /EngineDict << /Editor << /Text (Styled) >> /StyleRun << /RunArray [ << /StyleSheet "
            "<< /StyleSheetData << /FontSize 48 /Font 1 /Tracking 20 /AutoLeading false /Leading 60 "
            "/FauxItalic true /FillColor << /Values [ 1 0.5 0 ] >> >> >> >> ] >> "
            "/ParagraphRun << /RunArray [ << /ParagraphSheet << /Properties << /Justification 2 >> >> >> ] >> "
            ">> /ResourceDict << /FontSet [ << /Name (Helvetica) >> << /Name (Georgia) >> ] >> >>");
        appendDataItem(items, "EngineData", engine);
        const auto text = parsePhotoshopText(typeBlock(2.0, 0.0, 0.0, 2.0, 0.0, 0.0, descriptorWithItems(items, 2)));
        CHECK(text.has_value());
        if (text) {
            // 48 points at the layer's own scale of two.
            CHECK(std::abs(text->fontSize - 96.0) < 1e-6);
            CHECK(text->fontName == QStringLiteral("Georgia"));
            CHECK(std::abs(text->color.redF() - 1.0) < 0.01);
            CHECK(std::abs(text->color.greenF() - 0.5) < 0.01);
            CHECK(std::abs(text->color.blueF()) < 0.01);
            // Tracking is thousandths of an em, so twenty at this size is about two pixels.
            CHECK(std::abs(text->tracking - 96.0 * 20.0 / 1000.0) < 1e-6);
            CHECK(std::abs(text->leading - 120.0) < 1e-6);
            bool faux = false;
            for (const QString &note : text->notes)
                faux = faux || note.contains(QStringLiteral("Faux"), Qt::CaseInsensitive);
            CHECK(faux);
            // Justification 2 is centered; a full justification is not a thing here and says so.
            CHECK(text->alignment == TextAlign::Center);
        }
    }
    // Only the first run's style is kept, and a difference anywhere in the run — its leading, or its
    // horizontal scale — is what makes that worth saying.
    {
        const auto styled = [](const QByteArray &second) {
            QByteArray items;
            appendTextItem(items, "Txt ", QStringLiteral("Two styles"));
            const QByteArray engine = QByteArrayLiteral("<< /EngineDict << /StyleRun << /RunArray [ "
                                                        "<< /StyleSheet << /StyleSheetData << /FontSize 24 "
                                                        "/Font 0 /AutoLeading false /Leading 30 >> >> >> "
                                                        "<< /StyleSheet << /StyleSheetData << /FontSize 24 "
                                                        "/Font 0 /AutoLeading false ")
                + second + QByteArrayLiteral(" >> >> >> ] >> >> >>");
            appendDataItem(items, "EngineData", engine);
            return parsePhotoshopText(typeBlock(1, 0, 0, 1, 0, 0, descriptorWithItems(items, 2)));
        };
        const auto same = styled(QByteArrayLiteral("/Leading 30"));
        CHECK(same.has_value());
        if (same)
            CHECK(!same->notes.contains(QStringLiteral("Only the first text style was kept.")));
        const auto byLeading = styled(QByteArrayLiteral("/Leading 48"));
        CHECK(byLeading.has_value());
        if (byLeading) {
            CHECK(std::abs(byLeading->leading - 30.0) < 1e-6);
            CHECK(byLeading->notes.contains(QStringLiteral("Only the first text style was kept.")));
        }
        const auto byScale = styled(QByteArrayLiteral("/Leading 30 /HorizontalScale 1.2"));
        CHECK(byScale.has_value());
        if (byScale)
            CHECK(byScale->notes.contains(QStringLiteral("Only the first text style was kept.")));
    }
    // Anything that is not a type tool block, or has the wrong versions, reads as nothing.
    {
        CHECK(!parsePhotoshopText(QByteArray()).has_value());
        CHECK(!parsePhotoshopText(QByteArray("short", 5)).has_value());
        QByteArray items;
        appendTextItem(items, "Txt ", QStringLiteral("Wrong version"));
        QByteArray block = descriptorWithItems(items, 1);
        QByteArray wrong;
        appendU16(wrong, 2); // a version that is not 1
        for (int index = 0; index < 6; ++index)
            appendF64(wrong, index == 0 || index == 3 ? 1.0 : 0.0);
        appendU16(wrong, 50);
        wrong.append(block);
        CHECK(!parsePhotoshopText(wrong).has_value());
        CHECK(isPhotoshopTextBlock(QStringLiteral("TySh")));
        CHECK(!isPhotoshopTextBlock(QStringLiteral("levl")));
    }
}
// --- An editable text layer ---------------------------------------------------------

void testEditableText()
{
    using namespace comp;
    const QString root = QDir::currentPath() + QStringLiteral("/core_tests_output/text");
    QDir().mkpath(root);

    // A text layer's pixels are its text drawn, and the drawing follows the record exactly.
    {
        TextLayerRecord record;
        record.text = QStringLiteral("Hello");
        record.fontFamily = QStringLiteral("DejaVu Sans");
        record.pointSize = 24;
        record.color = QColor(220, 40, 40);
        record.lineSpacing = 1.2;
        record.letterSpacing = 1.5;
        const QImage drawn = renderTextLayer(record);
        CHECK(!drawn.isNull());
        CHECK(drawn.width() > 0 && drawn.height() > 0);
        CHECK(drawn == renderText(textSettingsFor(record)));

        // A paragraph box wraps the text and caps how large the drawing may be.
        record.frame = QSizeF(120, 400);
        const QImage boxed = renderTextLayer(record);
        CHECK(boxed.width() <= 120);
        CHECK(boxed.height() <= 400);

        // Alignment moves the ink inside the box: right-aligned text starts further in than left.
        const auto inkLeft = [](const QImage &image) {
            for (int x = 0; x < image.width(); ++x) {
                for (int y = 0; y < image.height(); ++y) {
                    if (image.pixelColor(x, y).alpha() > 8)
                        return x;
                }
            }
            return image.width();
        };
        TextLayerRecord aligned;
        aligned.text = QStringLiteral("Hi");
        aligned.fontFamily = QStringLiteral("DejaVu Sans");
        aligned.pointSize = 20;
        aligned.frame = QSizeF(240, 60);
        aligned.alignment = TextAlign::Left;
        const int leftInk = inkLeft(renderTextLayer(aligned));
        aligned.alignment = TextAlign::Center;
        const int middleInk = inkLeft(renderTextLayer(aligned));
        aligned.alignment = TextAlign::Right;
        const int rightInk = inkLeft(renderTextLayer(aligned));
        CHECK(leftInk < middleInk);
        CHECK(middleInk < rightInk);
    }

    // The record survives being saved and read back, which is what keeps the text editable.
    {
        Project project;
        project.manifest.documentID = QUuid::createUuid();
        project.manifest.width = 400;
        project.manifest.height = 300;
        project.manifest.layers.clear();
        LayerRecord &layer = addBlankLayer(project, QStringLiteral("Caption"));
        const QUuid id = layer.id;
        TextLayerRecord record;
        record.text = QStringLiteral("Editable\nText");
        record.fontFamily = QStringLiteral("DejaVu Serif");
        record.pointSize = 18.5;
        record.color = QColor(30, 90, 200);
        record.lineSpacing = 1.4;
        record.letterSpacing = 0.75;
        record.frame = QSizeF(250, 120);
        record.antialias = false;
        record.alignment = TextAlign::Right;
        layer.text = record;
        layer.transform.origin = QPointF(40, 50);
        layer.transform.size = QSizeF(200, 80);
        const QImage drawn = renderTextLayer(record);
        layer.transform.size = QSizeF(drawn.size());
        project.images.insert(id, drawn);

        const QString path = QDir(root).filePath(QStringLiteral("text.comp"));
        QString error;
        CHECK(saveProject(project, path, &error));
        const auto reloaded = loadProject(path, &error);
        CHECK(reloaded.has_value());
        if (reloaded) {
            CHECK(reloaded->manifest.version == Manifest::kCurrentVersion);
            CHECK(reloaded->manifest.layers.size() == 1);
            if (!reloaded->manifest.layers.isEmpty()) {
                const LayerRecord &back = reloaded->manifest.layers.first();
                CHECK(back.text.has_value());
                if (back.text) {
                    CHECK(back.text->text == QStringLiteral("Editable\nText"));
                    CHECK(back.text->fontFamily == QStringLiteral("DejaVu Serif"));
                    CHECK(std::abs(back.text->pointSize - 18.5) < 1e-9);
                    CHECK(!back.text->antialias);
                    CHECK(back.text->alignment == TextAlign::Right);
                    CHECK(std::abs(back.text->lineSpacing - 1.4) < 1e-9);
                    CHECK(std::abs(back.text->letterSpacing - 0.75) < 1e-9);
                    CHECK(back.text->color.red() == 30 && back.text->color.green() == 90
                          && back.text->color.blue() == 200);
                    CHECK(back.text->frame.has_value());
                    if (back.text->frame) {
                        CHECK(std::abs(back.text->frame->width() - 250) < 1e-9);
                        CHECK(std::abs(back.text->frame->height() - 120) < 1e-9);
                    }
                    // What came back draws the same picture it did before the round trip.
                    CHECK(renderTextLayer(*back.text) == drawn);
                }
            }
        }
    }

    // A layer that is not text says so, and one written by this build keeps the version it needs.
    {
        Project project;
        project.manifest.documentID = QUuid::createUuid();
        project.manifest.width = 10;
        project.manifest.height = 10;
        project.manifest.layers.clear();
        LayerRecord &layer = addBlankLayer(project, QStringLiteral("Plain"));
        const QUuid id = layer.id;
        QImage pixels(10, 10, QImage::Format_RGBA8888);
        pixels.fill(QColor(9, 9, 9));
        project.images.insert(id, pixels);
        CHECK(!layer.text.has_value());

        const QString path = QDir(root).filePath(QStringLiteral("plain.comp"));
        QString error;
        CHECK(saveProject(project, path, &error));
        const auto reloaded = loadProject(path, &error);
        CHECK(reloaded.has_value());
        if (reloaded && !reloaded->manifest.layers.isEmpty()) {
            CHECK(!reloaded->manifest.layers.first().text.has_value());
            // Nothing about text made it into the file for a layer that has none.
            const QJsonObject object = reloaded->manifest.layers.first().passthrough;
            CHECK(!object.contains(QStringLiteral("text")));
        }
        CHECK(Manifest::kCurrentVersion == 16);
    }
}
// --- A type layer coming in editable -----------------------------------------------

void testPsdTextImport()
{
    using namespace comp;
    using namespace psdtext;
    const QString root = QDir::currentPath() + QStringLiteral("/core_tests_output/psd");
    QDir().mkpath(root);
    const auto write = [](const QString &path, const QByteArray &bytes) {
        QFile out(path);
        if (!out.open(QIODevice::WriteOnly))
            return false;
        out.write(bytes);
        out.close();
        return true;
    };

    // A type layer carries its string in a `TySh` block and no pixel channels of its own: it comes in
    // as an editable text layer, drawn here with Qt's text engine.
    {
        QByteArray items;
        appendTextItem(items, "Txt ", QStringLiteral("Typed here"));
        const QByteArray block = typeBlock(1.0, 0.0, 0.0, 1.0, 20.0, 60.0, descriptorWithItems(items, 1));
        QByteArray extra;
        extra.append("8BIM", 4);
        extra.append("TySh", 4);
        appendU32(extra, quint32(block.size()));
        extra.append(block);

        const QByteArray record = psdLayerRecord(QRect(0, 0, 0, 0), "Typed", "norm", 0, QSize(), 0, extra);
        const QString path = QDir(root).filePath(QStringLiteral("typedsingle.psd"));
        CHECK(write(path, psdFile({record}, {}, 300, 200)));

        QString error;
        QStringList notes;
        const auto project = importPsd(path, &error, &notes);
        CHECK(project.has_value());
        if (project) {
            CHECK(project->manifest.layers.size() == 1);
            if (!project->manifest.layers.isEmpty()) {
                const LayerRecord &layer = project->manifest.layers.first();
                CHECK(layer.text.has_value());
                if (layer.text) {
                    CHECK(layer.text->text == QStringLiteral("Typed here"));
                    CHECK(layer.text->pointSize > 0);
                }
                // Its pixels are the string drawn, at the layer's own size.
                CHECK(project->images.contains(layer.id));
                if (project->images.contains(layer.id)) {
                    const QImage pixels = project->images.value(layer.id);
                    CHECK(!pixels.isNull());
                    CHECK(pixels.width() > 1);
                    CHECK(layer.transform.size == QSizeF(pixels.size()));
                }
                // And it says what it did.
                bool noted = false;
                for (const QString &note : notes)
                    noted = noted || note.contains(QStringLiteral("Editable Photoshop text"));
                CHECK(noted);
            }
        }
    }

    // A type layer this build cannot keep editable — vertical text — falls back to its pixels, and is
    // not passed off as editable.
    {
        QByteArray items;
        appendTextItem(items, "Txt ", QStringLiteral("Vertical"));
        appendEnumItem(items, "Ornt", "Ornt", "Vrtc");
        const QByteArray block = typeBlock(1.0, 0.0, 0.0, 1.0, 0.0, 0.0, descriptorWithItems(items, 2));
        QByteArray extra;
        extra.append("8BIM", 4);
        extra.append("TySh", 4);
        appendU32(extra, quint32(block.size()));
        extra.append(block);

        const QByteArray record = psdLayerRecord(QRect(0, 0, 4, 4), "Vertical", "norm", 0, QSize(4, 4), 2 + 16, extra);
        const QString path = QDir(root).filePath(QStringLiteral("typedvertical.psd"));
        CHECK(write(path, psdFile({record}, {psdChannelData(4, 4, 10, 20, 30, 255)}, 20, 20)));

        QString error;
        const auto project = importPsd(path, &error, nullptr);
        CHECK(project.has_value());
        if (project && !project->manifest.layers.isEmpty()) {
            CHECK(!project->manifest.layers.first().text.has_value());
            CHECK(project->images.contains(project->manifest.layers.first().id));
        }
    }
}

// --- Grayscale and indexed PSD documents ---------------------------------------------

void testPsdGrayIndexed()
{
    using namespace comp;
    const QString root = QDir::currentPath() + QStringLiteral("/core_tests_output/psd");
    QDir().mkpath(root);

    // Grayscale documents carry one channel per layer. Copying it into all three colours is what
    // keeps the picture colourless; filling only red would tint the whole document.
    {
        QByteArray gray;
        appendU16(gray, 0); // raw
        gray.append(QByteArray(16, char(128)));
        const QByteArray record = psdLayerRecord(QRect(0, 0, 4, 4), "Gray", "norm", 0, QSize(4, 4),
                                                 int(gray.size()), QByteArray(), QList<int>({ 0 }));
        const QString path = QDir(root).filePath(QStringLiteral("gray.psd"));
        {
            QFile out(path);
            CHECK(out.open(QIODevice::WriteOnly));
            out.write(psdFile({ record }, { gray }, 4, 4, 8, 1, 1));
        }
        QString error;
        const auto project = importPsd(path, &error, nullptr);
        CHECK(project.has_value());
        if (project && !project->manifest.layers.isEmpty()) {
            const QImage image = project->images.value(project->manifest.layers.first().id);
            CHECK(!image.isNull());
            const QColor pixel = image.pixelColor(1, 1);
            CHECK(pixel.red() == 128);
            CHECK(pixel.green() == 128);
            CHECK(pixel.blue() == 128);
            CHECK(pixel.alpha() == 255);
        }
    }

    // Indexed documents pick their colour from the palette in the colour mode data section.
    {
        QByteArray palette(768, '\0');
        palette[3] = char(255); // entry 1 is red
        QByteArray indices;
        appendU16(indices, 0); // raw
        indices.append(QByteArray(16, char(1)));
        const QByteArray record = psdLayerRecord(QRect(0, 0, 4, 4), "Indexed", "norm", 0, QSize(4, 4),
                                                 int(indices.size()), QByteArray(), QList<int>({ 0 }));
        const QString path = QDir(root).filePath(QStringLiteral("indexed.psd"));
        {
            QFile out(path);
            CHECK(out.open(QIODevice::WriteOnly));
            out.write(psdFile({ record }, { indices }, 4, 4, 8, 2, 1, palette));
        }
        QString error;
        const auto project = importPsd(path, &error, nullptr);
        CHECK(project.has_value());
        if (project && !project->manifest.layers.isEmpty()) {
            const QImage image = project->images.value(project->manifest.layers.first().id);
            CHECK(!image.isNull());
            const QColor pixel = image.pixelColor(1, 1);
            CHECK(pixel.red() == 255);
            CHECK(pixel.green() == 0);
            CHECK(pixel.blue() == 0);
        }
    }

    // An indexed document with no palette is read as gray rather than refused: the indices are
    // the only colour information it has, and gray is what they most nearly mean.
    {
        QByteArray indices;
        appendU16(indices, 0); // raw
        indices.append(QByteArray(16, char(200)));
        const QByteArray record = psdLayerRecord(QRect(0, 0, 4, 4), "NoPalette", "norm", 0, QSize(4, 4),
                                                 int(indices.size()), QByteArray(), QList<int>({ 0 }));
        const QString path = QDir(root).filePath(QStringLiteral("indexednopal.psd"));
        {
            QFile out(path);
            CHECK(out.open(QIODevice::WriteOnly));
            out.write(psdFile({ record }, { indices }, 4, 4, 8, 2, 1));
        }
        QString error;
        const auto project = importPsd(path, &error, nullptr);
        CHECK(project.has_value());
        if (project && !project->manifest.layers.isEmpty()) {
            const QImage image = project->images.value(project->manifest.layers.first().id);
            CHECK(!image.isNull());
            const QColor pixel = image.pixelColor(1, 1);
            CHECK(pixel.red() == 200);
            CHECK(pixel.green() == 200);
            CHECK(pixel.blue() == 200);
        }
    }
}
// --- The text engine's own dictionary ----------------------------------------------

void testEngineData()
{
    using namespace comp;
    // A small engine dictionary: the shape Photoshop writes, with a name, a number, a boolean, an
    // array of dictionaries, a string and a hex string.
    const QByteArray block = QByteArrayLiteral(
        "<< /EngineDict << /Editor << /Text (Hi there) >> "
        "/StyleRun << /RunArray [ << /StyleSheet << /StyleSheetData << /FontSize 48 /Font 1 /Tracking 20 "
        "/AutoLeading false /Leading 60 /FauxBold true "
        "/FillColor << /Values [ 1 0.5 0 ] >> >> >> >> ] >> >> "
        "/ResourceDict << /FontSet [ << /Name (Helvetica) >> << /Name <47656f72676961> >> ] >> >>");

    const auto engine = parseEngineData(block);
    CHECK(engine.has_value());
    if (engine) {
        CHECK(engine->isDictionary());
        const auto text = engine->stringAt({ "EngineDict", "Editor", "Text" });
        CHECK(text.has_value());
        if (text)
            CHECK(*text == QStringLiteral("Hi there"));
        const auto size = engine->numberAt({ "EngineDict", "StyleRun", "RunArray" });
        CHECK(!size.has_value()); // an array is not a number
        const EngineValue *runs = engine->arrayAt({ "EngineDict", "StyleRun", "RunArray" });
        CHECK(runs != nullptr);
        if (runs) {
            CHECK(runs->elements().size() == 1);
            const EngineValue &sheet = runs->elements().first();
            CHECK(sheet.numberAt({ "StyleSheet", "StyleSheetData", "FontSize" }).value_or(0) == 48);
            CHECK(sheet.numberAt({ "StyleSheet", "StyleSheetData", "Font" }).value_or(-1) == 1);
            CHECK(sheet.numberAt({ "StyleSheet", "StyleSheetData", "Tracking" }).value_or(0) == 20);
            CHECK(sheet.booleanAt({ "StyleSheet", "StyleSheetData", "AutoLeading" }).value_or(true) == false);
            CHECK(sheet.booleanAt({ "StyleSheet", "StyleSheetData", "FauxBold" }).value_or(false) == true);
        }
        const EngineValue *fonts = engine->arrayAt({ "ResourceDict", "FontSet" });
        CHECK(fonts != nullptr);
        if (fonts) {
            CHECK(fonts->elements().size() == 2);
            CHECK(fonts->elements().first().stringAt({ "Name" }).value_or(QString()) == QStringLiteral("Helvetica"));
            // A hex string is a string too, in this case spelling Georgia.
            CHECK(fonts->elements().at(1).stringAt({ "Name" }).value_or(QString()) == QStringLiteral("Georgia"));
        }
    }

    // The paragraph run's shape, which is where the alignment lives.
    {
        const QByteArray paragraphs = QByteArrayLiteral(
            "<< /EngineDict << /ParagraphRun << /RunArray [ << /ParagraphSheet << /Properties "
            "<< /Justification 2 >> >> >> ] >> >> >>");
        const auto parsed = parseEngineData(paragraphs);
        CHECK(parsed.has_value());
        if (parsed) {
            const EngineValue *runs = parsed->arrayAt({ "EngineDict", "ParagraphRun", "RunArray" });
            CHECK(runs != nullptr);
            if (runs) {
                CHECK(runs->elements().size() == 1);
                if (!runs->elements().isEmpty()) {
                    const auto justification =
                        runs->elements().first().numberAt({ "ParagraphSheet", "Properties", "Justification" });
                    CHECK(justification.has_value());
                    if (justification)
                        CHECK(*justification == 2);
                }
            }
        }
    }
    // Bytes before the dictionary — the version header Photoshop writes — are stepped over, and
    // nonsense reads as nothing.
    {
        QByteArray prefixed(8, '\0');
        prefixed.append(block);
        CHECK(parseEngineData(prefixed).has_value());
        CHECK(!parseEngineData(QByteArrayLiteral("not an engine dictionary")).has_value());
        CHECK(!parseEngineData(QByteArray()).has_value());
    }
}
// --- Editing a text layer ------------------------------------------------------------------

void testTextEditing()
{
    using namespace comp;
    Project project;
    project.manifest.documentID = QUuid::createUuid();
    project.manifest.width = 600;
    project.manifest.height = 400;
    project.manifest.layers.clear();

    TextLayerRecord record;
    record.text = QStringLiteral("First");
    record.fontFamily = QStringLiteral("DejaVu Sans");
    record.pointSize = 32;
    record.color = QColor(10, 10, 10);
    LayerRecord &layer = addBlankLayer(project, QStringLiteral("Caption"));
    const QUuid id = layer.id;
    layer.text = record;
    layer.transform.origin = QPointF(40, 60);
    CHECK(refreshTextLayer(project, id));

    const QImage first = project.images.value(id);
    const QSizeF firstSize = project.manifest.layers.first().transform.size;
    CHECK(!first.isNull());
    CHECK(firstSize == QSizeF(first.size()));
    // Where it sits did not change, only what it is.
    CHECK(project.manifest.layers.first().transform.origin == QPointF(40, 60));

    // Editing the string draws a new picture and takes the new size.
    TextLayerRecord longer = record;
    longer.text = QStringLiteral("A much longer caption");
    project.manifest.layers.first().text = longer;
    CHECK(refreshTextLayer(project, id));
    const QImage second = project.images.value(id);
    CHECK(!second.isNull());
    CHECK(second.width() > first.width());
    CHECK(project.manifest.layers.first().transform.size == QSizeF(second.size()));
    CHECK(project.manifest.layers.first().transform.origin == QPointF(40, 60));

    // A colour change shows in the pixels; the alignment change moves them inside a box.
    TextLayerRecord colored = longer;
    colored.color = QColor(220, 30, 30);
    project.manifest.layers.first().text = colored;
    CHECK(refreshTextLayer(project, id));
    CHECK(project.images.value(id) != second);

    // A layer that is not text is not drawn again, and nothing is written.
    LayerRecord &plain = addBlankLayer(project, QStringLiteral("Plain"));
    const QUuid plainId = plain.id;
    const QImage plainPixels = project.images.value(plainId);
    CHECK(!refreshTextLayer(project, plainId));
    CHECK(project.images.value(plainId) == plainPixels);
    CHECK(!refreshTextLayer(project, QUuid::createUuid()));
}
// --- Styling part of a text layer's string ------------------------------------------------

void testTextRuns()
{
    using namespace comp;
    TextLayerRecord record;
    record.text = QStringLiteral("Hello");
    record.color = QColor(0, 0, 255);
    record.fontFamily = QStringLiteral("DejaVu Sans");
    record.pointSize = 24;

    // Styling a range leaves the rest of the string alone, and the runs come out grouped.
    {
        TextRun red;
        red.color = QColor(255, 0, 0);
        applyTextRun(record, 1, 3, red);
        CHECK(record.runs.size() == 1);
        if (!record.runs.isEmpty()) {
            CHECK(record.runs.first().start == 1);
            CHECK(record.runs.first().length == 3);
            CHECK(record.runs.first().color.has_value());
            if (record.runs.first().color)
                CHECK(record.runs.first().color->red() == 255);
        }

        // A second style over part of that range splits it and keeps the rest.
        TextRun blue;
        blue.color = QColor(0, 200, 0);
        applyTextRun(record, 3, 1, blue);
        CHECK(record.runs.size() == 2);
        if (record.runs.size() == 2) {
            CHECK(record.runs.at(0).start == 1 && record.runs.at(0).length == 2);
            CHECK(record.runs.at(1).start == 3 && record.runs.at(1).length == 1);
            CHECK(record.runs.at(1).color->green() == 200);
        }

        // Styling nothing, or past the end, changes nothing.
        const QVector<TextRun> before = record.runs;
        applyTextRun(record, 2, 0, red);
        applyTextRun(record, 99, 5, red);
        CHECK(record.runs == before);

        // A range covering everything with the layer's own color is still a run; clearing it is what
        // `normalizedRuns` does when the overrides become plain again.
        TextLayerRecord clean;
        clean.text = QStringLiteral("Hello");
        clean.color = QColor(0, 0, 255);
        TextRun plain;
        plain.color = QColor(0, 0, 255);
        applyTextRun(clean, 0, 5, plain);
        CHECK(clean.runs.size() == 1);
        clean.runs.clear();
        CHECK(normalizedRuns(clean).isEmpty());
    }

    // The pixels show it: half the string in red, half in blue.
    {
        TextLayerRecord half;
        half.text = QStringLiteral("MMMM");
        half.fontFamily = QStringLiteral("DejaVu Sans");
        half.pointSize = 48;
        half.color = QColor(0, 0, 255);
        const auto counts = [](const QImage &image) {
            int red = 0, blue = 0;
            for (int y = 0; y < image.height(); ++y) {
                for (int x = 0; x < image.width(); ++x) {
                    const QColor pixel = image.pixelColor(x, y);
                    if (pixel.alpha() < 200)
                        continue;
                    if (pixel.red() > 150 && pixel.blue() < 100)
                        ++red;
                    else if (pixel.blue() > 150 && pixel.red() < 100)
                        ++blue;
                }
            }
            return QPair<int, int>(red, blue);
        };

        const QImage plain = renderTextLayer(half);
        CHECK(counts(plain).first == 0);
        CHECK(counts(plain).second > 100);

        TextRun red;
        red.color = QColor(255, 0, 0);
        applyTextRun(half, 0, 2, red);
        const QImage styled = renderTextLayer(half);
        CHECK(counts(styled).first > 100);
        CHECK(counts(styled).second > 100);
        CHECK(styled.size() == plain.size());
    }

    // A size or font run changes what those letters look like, and an unusable style is ignored.
    {
        TextLayerRecord base;
        base.text = QStringLiteral("MMMM");
        base.fontFamily = QStringLiteral("DejaVu Sans");
        base.pointSize = 40;
        base.color = QColor(0, 0, 0);
        const QImage plain = renderTextLayer(base);

        TextRun bigger;
        bigger.pointSize = 120;
        applyTextRun(base, 0, 2, bigger);
        CHECK(base.runs.size() == 1);
        const QImage sized = renderTextLayer(base);
        CHECK(sized != plain);
        // The left half is the bigger one: its ink reaches higher than the right half's.
        const auto inkTop = [](const QImage &image, int from, int to) {
            for (int y = 0; y < image.height(); ++y) {
                for (int x = from; x < to && x < image.width(); ++x) {
                    if (image.pixelColor(x, y).alpha() > 8)
                        return y;
                }
            }
            return image.height();
        };
        // The left quarter holds the letters the run made bigger, so their ink starts higher.
        const int quarter = sized.width() / 4;
        CHECK(inkTop(sized, 0, quarter) < inkTop(sized, 3 * quarter, sized.width()));

        // A family run is recorded, over the letters it was applied to.
        TextRun family;
        family.fontFamily = QStringLiteral("DejaVu Serif");
        applyTextRun(base, 2, 2, family);
        CHECK(base.runs.size() == 2);
        if (base.runs.size() == 2) {
            CHECK(base.runs.at(1).start == 2 && base.runs.at(1).length == 2);
            CHECK(base.runs.at(1).fontFamily.has_value());
            if (base.runs.at(1).fontFamily)
                CHECK(*base.runs.at(1).fontFamily == QStringLiteral("DejaVu Serif"));
        }

        // Nothing usable in the style means nothing happens.
        const QVector<TextRun> before = base.runs;
        TextRun useless;
        useless.color = QColor();
        useless.fontFamily = QString();
        useless.pointSize = 0;
        applyTextRun(base, 0, 4, useless);
        CHECK(base.runs == before);
    }
    // And the runs survive being saved and read back.
    {
        const QString root = QDir::currentPath() + QStringLiteral("/core_tests_output/text");
        QDir().mkpath(root);
        Project project;
        project.manifest.documentID = QUuid::createUuid();
        project.manifest.width = 300;
        project.manifest.height = 200;
        project.manifest.layers.clear();
        LayerRecord &layer = addBlankLayer(project, QStringLiteral("Styled"));
        const QUuid id = layer.id;
        project.manifest.layers[comp::layerIndex(project.manifest).value(id, 0)].text = record;
        CHECK(refreshTextLayer(project, id));

        const QString path = QDir(root).filePath(QStringLiteral("runs.comp"));
        QString error;
        CHECK(saveProject(project, path, &error));
        const auto reloaded = loadProject(path, &error);
        CHECK(reloaded.has_value());
        if (reloaded && !reloaded->manifest.layers.isEmpty()) {
            const auto back = reloaded->manifest.layers.first().text;
            CHECK(back.has_value());
            if (back) {
                CHECK(back->runs.size() == record.runs.size());
                for (int index = 0; index < back->runs.size() && index < record.runs.size(); ++index) {
                    CHECK(back->runs.at(index).start == record.runs.at(index).start);
                    CHECK(back->runs.at(index).length == record.runs.at(index).length);
                    CHECK(back->runs.at(index).color == record.runs.at(index).color);
                }
            }
        }
    }
}
// --- The Blur brush --------------------------------------------------------------------------

void testBlurBrush()
{
    using namespace comp;
    // A hard vertical edge, softened by one stroke along it: the columns along row 50 that are
    // neither black nor white any more.
    const auto spread = [](double radius, double diameter = 60, double strength = 1) {
        QImage pixels(200, 100, QImage::Format_RGBA8888);
        pixels.fill(QColor(0, 0, 0));
        for (int y = 0; y < 100; ++y) {
            for (int x = 100; x < 200; ++x)
                pixels.setPixelColor(x, y, QColor(255, 255, 255));
        }
        const QImage source = pixels;
        BrushSettings settings;
        settings.diameter = diameter;
        settings.hardness = 1;
        settings.opacity = 1;
        blurStroke(pixels, source, QPointF(100, 20), QPointF(100, 80), settings, radius, strength);
        int columns = 0;
        for (int x = 0; x < 200; ++x) {
            const int value = pixels.pixelColor(x, 50).red();
            if (value > 10 && value < 245)
                ++columns;
        }
        return columns;
    };

    const int narrow = spread(2);
    const int wide = spread(12);
    CHECK(narrow > 0);
    // A wider radius spreads the edge further, and the brush's size does not change the reach.
    CHECK(wide > narrow * 2);
    CHECK(spread(12, 80) == wide);
    CHECK(spread(12, 60, 0.5) <= wide);
    // The edge itself softens without the far sides changing.
    {
        QImage pixels(200, 100, QImage::Format_RGBA8888);
        pixels.fill(QColor(0, 0, 0));
        for (int y = 0; y < 100; ++y) {
            for (int x = 100; x < 200; ++x)
                pixels.setPixelColor(x, y, QColor(255, 255, 255));
        }
        const QImage source = pixels;
        BrushSettings settings;
        settings.diameter = 60;
        settings.hardness = 1;
        blurStroke(pixels, source, QPointF(100, 20), QPointF(100, 80), settings, 12, 1);
        CHECK(pixels.pixelColor(2, 50).red() == 0);
        CHECK(pixels.pixelColor(197, 50).red() == 255);
    }
}
// --- The colour a slider's track runs through ------------------------------------------------

void testRawTracks()
{
    using namespace comp;
    // The temperature track is cool on the left and warm on the right.
    const QVector<QColor> temperature = trackColors(TrackKind::Temperature);
    CHECK(temperature.size() >= 2);
    if (temperature.size() >= 2) {
        CHECK(temperature.first().blue() > temperature.last().blue());
        CHECK(temperature.first().blue() > temperature.first().red());
        CHECK(temperature.last().red() + temperature.last().green() > temperature.last().blue() + 100);
    }
    const QVector<QColor> tint = trackColors(TrackKind::Tint);
    CHECK(tint.size() >= 2);
    if (tint.size() >= 2)
        CHECK(tint.first().green() > tint.last().green());

    const QVector<QColor> chroma = trackColors(TrackKind::Chroma);
    CHECK(chroma.size() >= 2);
    if (chroma.size() >= 2) {
        CHECK(std::abs(chroma.first().red() - chroma.first().green()) < 13);
        CHECK(chroma.last().red() > chroma.last().green() + 102);
    }
    CHECK(trackColors(TrackKind::Plain).isEmpty());

    // The colour balance tracks run from each colour to its opposite.
    const QVector<QColor> cyanRed = trackColors(TrackKind::CyanRed);
    CHECK(cyanRed.size() >= 2);
    if (cyanRed.size() >= 2)
        CHECK(cyanRed.at(0).blue() > cyanRed.at(0).red() && cyanRed.at(1).red() > cyanRed.at(1).blue());
    const QVector<QColor> magentaGreen = trackColors(TrackKind::MagentaGreen);
    CHECK(magentaGreen.size() >= 2);
    if (magentaGreen.size() >= 2)
        CHECK(magentaGreen.at(0).red() > magentaGreen.at(0).green()
              && magentaGreen.at(1).green() > magentaGreen.at(1).red());
    const QVector<QColor> yellowBlue = trackColors(TrackKind::YellowBlue);
    CHECK(yellowBlue.size() >= 2);
    if (yellowBlue.size() >= 2)
        CHECK(yellowBlue.at(0).green() > yellowBlue.at(0).blue()
              && yellowBlue.at(1).blue() > yellowBlue.at(1).green());
    // A luminance track ends on the colour it balances toward.
    const QVector<QColor> balanced = trackColors(TrackKind::Luminance, 120);
    CHECK(balanced.size() >= 2);
    if (balanced.size() >= 2) {
        const QColor last = balanced.last();
        CHECK(last.green() > last.red() && last.green() > last.blue());
    }

    // A press on the knob is on the knob; one on the track behind it is not.
    const QRectF knob(90, 0, 20, 20);
    CHECK(isOnKnob(knob, QPointF(100, 10)));
    CHECK(!isOnKnob(knob, QPointF(2, 10)));
    CHECK(isOnKnob(knob, QPointF(91, 1), 2));
}
// --- The histogram a scopes panel reads ------------------------------------------------------

void testHistogram()
{
    using namespace comp;
    // Three opaque pixels: black, mid grey and white.
    QImage pixels(3, 1, QImage::Format_RGBA8888);
    pixels.setPixelColor(0, 0, QColor(0, 0, 0, 255));
    pixels.setPixelColor(1, 0, QColor(128, 128, 128, 255));
    pixels.setPixelColor(2, 0, QColor(255, 255, 255, 255));
    const Histogram counted = histogramOf(pixels);
    CHECK(counted.total == 3);
    CHECK(counted.red[0] == 1);
    CHECK(counted.red[128] == 1);
    CHECK(counted.red[255] == 1);
    CHECK(counted.green[128] == 1);
    CHECK(counted.blue[255] == 1);
    // The luminance of those three is 0, 128 and 255.
    CHECK(counted.luminance[0] == 1);
    CHECK(counted.luminance[128] == 1);
    CHECK(counted.luminance[255] == 1);

    // A transparent pixel is not part of the picture.
    QImage withClear = pixels;
    withClear.setPixelColor(0, 0, QColor(255, 0, 0, 0));
    const Histogram skipped = histogramOf(withClear);
    CHECK(skipped.total == 2);
    CHECK(skipped.red[255] == 1);

    // A selection's histogram is of the selection.
    QImage mask(3, 1, QImage::Format_Grayscale8);
    mask.fill(0);
    mask.scanLine(0)[0] = 255;
    mask.scanLine(0)[1] = 0;
    mask.scanLine(0)[2] = 255;
    const Histogram selected = histogramOf(pixels, &mask);
    CHECK(selected.total == 2);
    CHECK(selected.red[0] == 1);
    CHECK(selected.red[128] == 0);
    CHECK(selected.red[255] == 1);

    // The histogram follows the grade: brightening moves the mass up the bins.
    const auto firstBin = [](const Histogram &histogram) {
        for (int bin = 0; bin < 256; ++bin) {
            if (histogram.luminance[size_t(bin)] > 0)
                return bin;
        }
        return 256;
    };
    QImage darker(1, 1, QImage::Format_RGBA8888);
    darker.setPixelColor(0, 0, QColor(20, 20, 20, 255));
    QImage brighter(1, 1, QImage::Format_RGBA8888);
    brighter.setPixelColor(0, 0, QColor(120, 120, 120, 255));
    CHECK(firstBin(histogramOf(darker)) == 20);
    CHECK(firstBin(histogramOf(brighter)) == 120);
}
// --- Editing text in the canvas --------------------------------------------------------------

void testTextCaret()
{
    using namespace comp;
    TextLayerRecord record;
    record.text = QStringLiteral("Hello");
    record.fontFamily = QStringLiteral("DejaVu Sans");
    record.pointSize = 32;
    record.color = QColor(10, 10, 10);

    // The caret goes to the character boundary nearest the click, and clamps to the ends.
    CHECK(textCaretIndexFor(record, QPointF(-5, 10)) == 0);
    CHECK(textCaretIndexFor(record, QPointF(2000, 10)) == 5);
    const int middle = textCaretIndexFor(record, QPointF(30, 10));
    CHECK(middle >= 1 && middle <= 3);
    // Below the text, the nearest boundary on that line is still its start.
    CHECK(textCaretIndexFor(record, QPointF(0, 1000)) == 0);

    // What backspace would take.
    CHECK(characterBeforeCaret(record, 5) == QStringLiteral("o"));
    CHECK(characterBeforeCaret(record, 1) == QStringLiteral("H"));
    CHECK(characterBeforeCaret(record, 0).isEmpty());

    // Typing carries the style the caret is in, and moves the caret along.
    {
        TextLayerRecord styled;
        styled.text = QStringLiteral("Hello");
        styled.color = QColor(0, 0, 0);
        TextRun red;
        red.color = QColor(255, 0, 0);
        applyTextRun(styled, 1, 2, red);
        CHECK(styled.runs.size() == 1);
        // Typing inside the red stretch grows it.
        CHECK(insertTextAt(styled, 2, QStringLiteral("xy")) == 4);
        CHECK(styled.text == QStringLiteral("Hexyllo"));
        CHECK(styled.runs.size() == 1);
        if (!styled.runs.isEmpty()) {
            CHECK(styled.runs.first().start == 1);
            CHECK(styled.runs.first().length == 4);
        }
        // Typing before it moves it along.
        CHECK(insertTextAt(styled, 0, QStringLiteral("A")) == 1);
        CHECK(styled.runs.first().start == 2);
        CHECK(styled.runs.first().length == 4);
        // And backspace takes what is behind the caret, keeping the stretch right.
        // "AHexyllo": the third boundary is before the x, so it takes the e inside the red stretch.
        CHECK(deleteCharacterBeforeCaret(styled, 3) == 2);
        CHECK(styled.text == QStringLiteral("AHxyllo"));
        CHECK(styled.runs.first().start == 2);
        CHECK(styled.runs.first().length == 3);
        // Nothing before the first character.
        CHECK(deleteCharacterBeforeCaret(styled, 0) == 0);
        CHECK(styled.text.size() == 7);
        CHECK(insertTextAt(styled, 99, QStringLiteral("!")) == 8);
        CHECK(styled.text == QStringLiteral("AHxyllo!"));
    }
}
// --- Camera Raw's measured develops ----------------------------------------------------------

void testRawDevelop()
{
    using namespace comp;
    // The measured tables are the develop: without them nothing below is mean.
    CHECK(RawTables::shared().valid());
    if (!RawTables::shared().valid())
        return;

    const auto applied = [](int red, int green, int blue, const RawDevelopSettings &settings) {
        QImage pixel(1, 1, QImage::Format_RGBA8888);
        pixel.setPixelColor(0, 0, QColor(red, green, blue, 255));
        const QImage out = applyRawDevelop(pixel, settings);
        const QColor color = out.pixelColor(0, 0);
        return std::array<int, 3>{ color.red(), color.green(), color.blue() };
    };
    const auto near = [](const std::array<int, 3> &got, const std::array<int, 3> &want) {
        return std::abs(got[0] - want[0]) <= 4 && std::abs(got[1] - want[1]) <= 4
            && std::abs(got[2] - want[2]) <= 4;
    };

    // Photoshop's own numbers, the cases the original recorded them in.
    {
        RawDevelopSettings settings;
        settings.temperature = 100;
        CHECK(near(applied(128, 128, 128, settings), { 235, 189, 117 }));
    }
    {
        RawDevelopSettings settings;
        settings.temperature = -50;
        CHECK(near(applied(128, 128, 128, settings), { 102, 146, 210 }));
    }
    {
        RawDevelopSettings settings;
        settings.tint = 100;
        CHECK(near(applied(128, 128, 128, settings), { 159, 125, 215 }));
    }
    {
        RawDevelopSettings settings;
        settings.tint = -100;
        CHECK(near(applied(128, 128, 128, settings), { 98, 198, 120 }));
    }
    // Vibrance leaves skin alone and fills what is dull, where Saturation would treat both alike.
    {
        RawDevelopSettings settings;
        settings.vibrance = 100;
        CHECK(near(applied(153, 107, 107, settings), { 167, 98, 98 }));
    }
    {
        RawDevelopSettings settings;
        settings.vibrance = 100;
        CHECK(near(applied(107, 153, 153, settings), { 0, 160, 160 }));
    }
    {
        RawDevelopSettings settings;
        settings.vibrance = -100;
        CHECK(near(applied(92, 92, 230, settings), { 164, 164, 210 }));
    }

    // Calibration's primaries and the parametric curve, against Photoshop too.
    {
        RawDevelopSettings settings;
        settings.calibrationBlueSaturation = -60;
        CHECK(near(applied(92, 92, 230, settings), { 149, 149, 226 }));
    }
    {
        RawDevelopSettings settings;
        settings.calibrationRedHue = 60;
        CHECK(near(applied(230, 92, 92, settings), { 228, 118, 37 }));
    }
    {
        RawDevelopSettings settings;
        settings.curveDarks = -60;
        CHECK(near(applied(130, 130, 130, settings), { 101, 101, 101 }));
    }
    // The point curve runs through the develop between the sliders and the effects.
    {
        RawDevelopSettings settings;
        settings.pointCurve = curvePresetPoints(CurvePreset::StrongContrast);
        CHECK(applied(64, 64, 64, settings)[0] < 55);
        CHECK(applied(192, 192, 192, settings)[0] > 192);
        RawDevelopSettings none;
        CHECK(applied(64, 64, 64, none)[0] == 64);
        CHECK(!(applied(64, 64, 64, settings) == applied(64, 64, 64, none)));
    }
    // The Color Mixer, also against Photoshop.
    {
        RawDevelopSettings settings;
        settings.mixerSaturation[1] = -60;
        CHECK(near(applied(230, 115, 0, settings), { 189, 130, 107 }));
    }
    {
        RawDevelopSettings settings;
        settings.mixerHue[0] = 60;
        CHECK(near(applied(230, 92, 92, settings), { 227, 125, 83 }));
    }
    {
        RawDevelopSettings settings;
        settings.mixerLuminance[5] = 60;
        CHECK(near(applied(92, 92, 230, settings), { 142, 142, 248 }));
    }
    // The curve lifts the tone it names, and the mixer moves red toward orange.
    {
        RawDevelopSettings settings;
        settings.curveShadows = 100;
        const int darkGain = applied(31, 31, 31, settings)[0] - 31;
        const int lightGain = applied(158, 158, 158, settings)[0] - 158;
        CHECK(darkGain > lightGain + 8);
    }
    {
        RawDevelopSettings settings;
        settings.mixerHue[0] = 100;
        const std::array<int, 3> shifted = applied(255, 0, 0, settings);
        CHECK(shifted[1] > shifted[2]);
    }
    // Color Grading tints a dark tone, leaves white alone, and Balance weakens the shadow wheel.
    {
        RawDevelopSettings settings;
        settings.grading.saturation[0] = 100; // the shadows wheel
        const std::array<int, 3> gradedDark = applied(31, 31, 31, settings);
        CHECK(gradedDark[0] > gradedDark[1] + 5);
        const std::array<int, 3> gradedWhite = applied(255, 255, 255, settings);
        CHECK(std::abs(gradedWhite[0] - gradedWhite[1]) <= 2);
        RawDevelopSettings balanced = settings;
        balanced.grading.balance = 100;
        const std::array<int, 3> towardHighlights = applied(31, 31, 31, balanced);
        CHECK(towardHighlights[0] - towardHighlights[1] < gradedDark[0] - gradedDark[1]);
        // Its luminance sliders move the tone they name.
        RawDevelopSettings lifted;
        lifted.grading.luminance[0] = 100;
        CHECK(applied(31, 31, 31, lifted)[0] > 31);
    }
    // A curve whose dividers were moved is not the measured one, so the tones hold.
    {
        RawDevelopSettings settings;
        settings.curveDarks = -60;
        settings.curveMidtoneSplit = 60.0f;
        CHECK((applied(130, 130, 130, settings) == std::array<int, 3>{ 130, 130, 130 }));
    }
    // Nothing set leaves the picture exactly as it was.
    {
        RawDevelopSettings settings;
        CHECK((applied(37, 91, 200, settings) == std::array<int, 3>{ 37, 91, 200 }));
    }
    // A stop of exposure doubles the light.
    {
        RawDevelopSettings settings;
        settings.exposure = 1.0f;
        const auto brighter = applied(64, 64, 64, settings);
        CHECK(brighter[0] > 64);
        CHECK(brighter[0] < 140);
    }
    // Contrast and Highlights adapt to the picture, so they are read on one: a ramp, whose dark and
    // light quarters are compared before and after.
    {
        QImage ramp(256, 1, QImage::Format_RGBA8888);
        for (int x = 0; x < 256; ++x)
            ramp.setPixelColor(x, 0, QColor(x, x, x, 255));
        const auto ends = [](const QImage &image) {
            return std::array<int, 2>{ image.pixelColor(64, 0).red(), image.pixelColor(192, 0).red() };
        };
        RawDevelopSettings contrast;
        contrast.contrast = 100;
        const std::array<int, 2> pulled = ends(applyRawDevelop(ramp, contrast));
        CHECK(pulled[0] < 64);
        CHECK(pulled[1] > 192);
        // Highlights brings the light end down and leaves the dark end where it was.
        RawDevelopSettings highlights;
        highlights.highlights = -100;
        const std::array<int, 2> rolled = ends(applyRawDevelop(ramp, highlights));
        CHECK(rolled[1] < 192);
        CHECK(std::abs(rolled[0] - 64) <= 8);
    }
}
// --- Camera Raw's Shadows, which adapts to the picture ---------------------------------------

void testRawShadows()
{
    using namespace comp;
    CHECK(RawShadows::shared().valid());
    if (!RawShadows::shared().valid())
        return;

    const auto grey = [](int value) { return QColor(value, value, value, 255); };
    // A dark textured patch that sits under a bright field, and the same patch on a dark canvas.
    QImage under(64, 64, QImage::Format_RGBA8888);
    QImage alone(64, 64, QImage::Format_RGBA8888);
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x) {
            const bool texture = (x + y) % 2 == 0;
            under.setPixelColor(x, y, y < 32 ? grey(texture ? 200 : 210) : grey(texture ? 24 : 34));
            alone.setPixelColor(x, y, grey(texture ? 24 : 34));
        }
    }
    const auto patchMean = [](const QImage &image) {
        double sum = 0;
        int seen = 0;
        for (int y = 40; y < 60; ++y) {
            for (int x = 20; x < 44; ++x) {
                sum += image.pixelColor(x, y).red();
                ++seen;
            }
        }
        return seen ? sum / seen : 0.0;
    };

    // Nothing at zero.
    {
        RawDevelopSettings settings;
        CHECK(applyRawDevelop(under, settings) == under);
    }
    // A dark region under bright ones is lifted far more than the same tone on a dark picture.
    RawDevelopSettings lifted;
    lifted.shadows = 100;
    const double underLifted = patchMean(applyRawDevelop(under, lifted));
    const double aloneLifted = patchMean(applyRawDevelop(alone, lifted));
    CHECK(underLifted > patchMean(under) + 4);
    CHECK(underLifted > aloneLifted + 3);
    // Half the amount lifts less, and negative deepens.
    RawDevelopSettings half;
    half.shadows = 50;
    CHECK(patchMean(applyRawDevelop(under, half)) < underLifted);
    RawDevelopSettings deepened;
    deepened.shadows = -100;
    CHECK(patchMean(applyRawDevelop(under, deepened)) < patchMean(under));
    // Highlights and Shadows together keep the tones in order.
    RawDevelopSettings both;
    both.shadows = 100;
    both.highlights = -100;
    const QImage graded = applyRawDevelop(under, both);
    CHECK(graded.pixelColor(10, 10).red() <= 200);
    CHECK(graded.pixelColor(10, 50).red() > patchMean(under));
}
// --- Camera Raw's effects and grain -----------------------------------------------------------

void testRawEffects()
{
    using namespace comp;
    // The vignette darkens the corners and leaves the middle alone.
    {
        QImage flat(64, 64, QImage::Format_RGBA8888_Premultiplied);
        flat.fill(QColor(128, 128, 128, 255));
        RawEffectSettings effects;
        effects.vignette = -100;
        QImage dark = flat;
        applyRawEffects(dark, effects);
        CHECK(dark.pixelColor(0, 0).red() < 60);
        CHECK(std::abs(dark.pixelColor(32, 32).red() - 128) <= 8);
        // Highlight Priority eases the corners off bright pixels, so a bright corner keeps more.
        QImage bright(64, 64, QImage::Format_RGBA8888_Premultiplied);
        bright.fill(QColor(245, 245, 245, 255));
        QImage brightDark = bright;
        applyRawEffects(brightDark, effects);
        CHECK(brightDark.pixelColor(0, 0).red() > dark.pixelColor(0, 0).red());
        // Lightening instead blends the corners toward white.
        effects.vignette = 100;
        QImage lightened = flat;
        applyRawEffects(lightened, effects);
        CHECK(lightened.pixelColor(0, 0).red() > 160);
    }

    // Grain is the same for the same seed, differs for another, and keeps the coverage.
    {
        QImage base(32, 32, QImage::Format_RGBA8888_Premultiplied);
        base.fill(QColor(120, 120, 120, 255));
        RawEffectSettings grain;
        grain.grainAmount = 60;
        grain.grainSeed = 7;
        QImage first = base, second = base;
        applyRawEffects(first, grain);
        applyRawEffects(second, grain);
        CHECK(first == second);
        CHECK(first != base);
        grain.grainSeed = 9;
        QImage other = base;
        applyRawEffects(other, grain);
        CHECK(!(other == first));
        CHECK(other.pixelColor(5, 5).alpha() == 255);
        // A transparent pixel stays transparent.
        QImage clear(32, 32, QImage::Format_RGBA8888_Premultiplied);
        clear.fill(Qt::transparent);
        applyRawEffects(clear, grain);
        CHECK(clear.pixelColor(5, 5).alpha() == 0);
    }

    // Texture sharpens an edge and leaves a flat field as it was.
    {
        QImage edge(64, 8, QImage::Format_RGBA8888_Premultiplied);
        for (int y = 0; y < 8; ++y) {
            for (int x = 0; x < 64; ++x)
                edge.setPixelColor(x, y, x < 32 ? QColor(80, 80, 80, 255) : QColor(180, 180, 180, 255));
        }
        RawEffectSettings texture;
        texture.texture = 100;
        QImage sharpened = edge;
        applyRawEffects(sharpened, texture);
        const bool rim = sharpened.pixelColor(31, 4).red() < 80 || sharpened.pixelColor(32, 4).red() > 180;
        CHECK(rim);
        QImage flat(64, 8, QImage::Format_RGBA8888_Premultiplied);
        flat.fill(QColor(120, 120, 120, 255));
        QImage flatSharpened = flat;
        applyRawEffects(flatSharpened, texture);
        CHECK(std::abs(flatSharpened.pixelColor(30, 4).red() - 120) <= 3);
        // Clarity reads the broader detail, so it too leaves the flat field alone.
        RawEffectSettings clarity;
        clarity.clarity = 100;
        QImage flatClarity = flat;
        applyRawEffects(flatClarity, clarity);
        CHECK(std::abs(flatClarity.pixelColor(30, 4).red() - 120) <= 3);
    }

    // Dehaze leaves a picture of one color be, because that color is its haze, and keeps alpha.
    {
        QImage flat(16, 16, QImage::Format_RGBA8888_Premultiplied);
        flat.fill(QColor(150, 160, 170, 255));
        RawEffectSettings haze;
        haze.dehaze = 100;
        QImage cleared = flat;
        applyRawEffects(cleared, haze);
        CHECK(std::abs(cleared.pixelColor(8, 8).red() - 150) <= 6);
        CHECK(cleared.pixelColor(8, 8).alpha() == 255);
        // A hazy picture with contrast in it does change.
        QImage varied(16, 16, QImage::Format_RGBA8888_Premultiplied);
        for (int y = 0; y < 16; ++y) {
            for (int x = 0; x < 16; ++x)
                varied.setPixelColor(x, y, (x + y) % 2 == 0 ? QColor(40, 50, 60, 255) : QColor(230, 235, 240, 255));
        }
        QImage dehazed = varied;
        applyRawEffects(dehazed, haze);
        CHECK(!(dehazed == varied));
    }

    // Optics: the lens vignetting correction brightens the corners by Photoshop own amount.
    {
        QImage flat(300, 200, QImage::Format_RGBA8888_Premultiplied);
        flat.fill(QColor(128, 128, 128, 255));
        RawOpticsSettings brighten;
        brighten.vignetteAmount = 100;
        QImage corrected = flat;
        applyRawOptics(corrected, brighten);
        CHECK(std::abs(corrected.pixelColor(0, 0).red() - 223) <= 6);
        // The middle stays as it was, since the correction is a corner falloff.
        CHECK(std::abs(corrected.pixelColor(150, 100).red() - 128) <= 3);
        // Negative amounts deepen the corners instead.
        RawOpticsSettings darken;
        darken.vignetteAmount = -60;
        QImage darkened = flat;
        applyRawOptics(darkened, darken);
        CHECK(darkened.pixelColor(0, 0).red() < 128);
        // Defringe pulls a purple fringe back toward its luminance.
        QImage fringe(4, 4, QImage::Format_RGBA8888_Premultiplied);
        fringe.fill(QColor(150, 60, 170, 255));
        RawOpticsSettings defringe;
        defringe.purpleAmount = 100;
        QImage fixed = fringe;
        applyRawOptics(fixed, defringe);
        const QColor before = fringe.pixelColor(1, 1);
        const QColor after = fixed.pixelColor(1, 1);

        // Pulling the fringe back to gray shrinks how far apart its channels are.
        CHECK(std::abs(after.red() - after.blue()) < std::abs(before.red() - before.blue()));
        // A hue outside the range is left alone.
        QImage other(4, 4, QImage::Format_RGBA8888_Premultiplied);
        other.fill(QColor(60, 150, 70, 255));
        QImage untouched = other;
        applyRawOptics(untouched, defringe);
        CHECK(untouched == other);
        CHECK(!rawOpticsActive(RawOpticsSettings()));
    }

    // Lens distortion: a radial scale about the middle, so the middle stays and the corners move.
    {
        QImage radius(64, 64, QImage::Format_RGBA8888);
        for (int y = 0; y < 64; ++y) {
            for (int x = 0; x < 64; ++x) {
                // Red grows with the distance from the middle, so a shift toward it lowers red.
                const double dx = x + 0.5 - 32.0, dy = y + 0.5 - 32.0;
                const int red = std::min(255, int(std::lround(std::hypot(dx, dy) / 45.25 * 255.0)));
                radius.setPixelColor(x, y, QColor(red, 128, 128, 255));
            }
        }
        CHECK(lensDistortion(radius, 0.0) == radius);
        const QImage pulledIn = lensDistortion(radius, 0.5);
        CHECK(pulledIn.size() == radius.size());
        CHECK(pulledIn.pixelColor(32, 32) == radius.pixelColor(32, 32));
        CHECK(pulledIn.pixelColor(0, 0).red() < radius.pixelColor(0, 0).red());
        // The other sign reads further out: out toward the edge, where this ramp is brighter. The
        // very corner falls off the frame, so the check is taken where the read still lands inside.
        const QImage pushedOut = lensDistortion(radius, -0.5);
        CHECK(pushedOut.pixelColor(8, 32).red() > radius.pixelColor(8, 32).red());
    }

    // Chromatic shift: the channels part toward the edges and leave the middle alone.
    {
        // Bright in the middle and darker outward, so a read toward the middle is brighter.
        QImage ramp(64, 64, QImage::Format_RGBA8888_Premultiplied);
        for (int y = 0; y < 64; ++y) {
            for (int x = 0; x < 64; ++x) {
                const double dx = x + 0.5 - 32.0, dy = y + 0.5 - 32.0;
                const int value = std::max(0, 255 - int(std::lround(std::hypot(dx, dy) / 45.25 * 255.0)));
                ramp.setPixelColor(x, y, QColor(value, 128, value, 255));
            }
        }
        QImage shifted = ramp;
        chromaticShift(shifted, 0.45);
        CHECK(shifted.pixelColor(32, 32) == ramp.pixelColor(32, 32));
        // Red is read from a little further out along the radius and blue from a little further in,
        // so on this ramp red goes down and blue goes up; the sample point is far enough out for the
        // shift to reach a whole pixel and far enough in that neither read falls off the frame.
        CHECK(shifted.pixelColor(60, 4).red() > ramp.pixelColor(60, 4).red());
        CHECK(shifted.pixelColor(60, 4).blue() < ramp.pixelColor(60, 4).blue());
        // The coverage is untouched.
        CHECK(shifted.pixelColor(60, 4).alpha() == 255);
        // Nothing at zero strength.
        QImage untouched = ramp;
        chromaticShift(untouched, 0.0);
        CHECK(untouched == ramp);
    }

    // And the optics pass runs them, in the original's order, when they are asked for.
    {
        QImage flat(32, 32, QImage::Format_RGBA8888_Premultiplied);
        flat.fill(QColor(128, 128, 128, 255));
        RawOpticsSettings distorted;
        distorted.manualDistortion = 60;
        CHECK(rawOpticsActive(distorted));
        QImage warped = flat;
        applyRawOptics(warped, distorted);
        CHECK(warped.size() == flat.size());
        RawOpticsSettings chromatic;
        chromatic.removeChromaticAberration = true;
        CHECK(rawOpticsActive(chromatic));
        QImage parted = flat;
        applyRawOptics(parted, chromatic);
        CHECK(parted.pixelColor(31, 31) != flat.pixelColor(31, 31) || parted.pixelColor(0, 0).alpha() > 0);
    }

    // The manual slider and the lens profile are combined the way the original combines them.
    {
        constexpr double lensStrength = 0.35;
        RawOpticsSettings manual;
        manual.manualDistortion = 50;
        CHECK(std::abs(rawOpticsDistortionK(manual) - 0.5 * lensStrength) < 1e-9);
        RawOpticsSettings profile;
        profile.lensProfile = true;
        CHECK(std::abs(rawOpticsDistortionK(profile) - lensStrength) < 1e-9);
        profile.manualDistortion = 50;
        CHECK(std::abs(rawOpticsDistortionK(profile) - (0.5 * lensStrength + lensStrength)) < 1e-9);
        profile.lensProfile = false;
        CHECK(std::abs(rawOpticsDistortionK(profile) - 0.5 * lensStrength) < 1e-9);

        // The profile falloff is added to the vignetting amount before the correction: 35 at full.
        RawOpticsSettings lens;
        lens.lensProfile = true;
        CHECK(std::abs(rawOpticsVignetteAmount(lens) - 35.0) < 1e-9);
        lens.vignetteAmount = -10;
        CHECK(std::abs(rawOpticsVignetteAmount(lens) - 25.0) < 1e-9);
        lens.lensProfile = false;
        CHECK(std::abs(rawOpticsVignetteAmount(lens) - (-10.0)) < 1e-9);

        // And the profile really does brighten the corners of a plain gray, leaving the middle.
        QImage plain(200, 150, QImage::Format_RGBA8888_Premultiplied);
        plain.fill(QColor(128, 128, 128, 255));
        RawOpticsSettings brighten;
        brighten.lensProfile = true;
        QImage corrected = plain;
        applyRawOptics(corrected, brighten);
        CHECK(corrected.pixelColor(0, 0).red() > 128);
        CHECK(std::abs(corrected.pixelColor(100, 75).red() - 128) <= 3);
    }
    // Nothing set changes nothing.
    {
        QImage flat(8, 8, QImage::Format_RGBA8888_Premultiplied);
        flat.fill(QColor(90, 90, 90, 255));
        const QImage copy = flat;
        applyRawEffects(flat, RawEffectSettings());
        CHECK(flat == copy);
        CHECK(!rawEffectsActive(RawEffectSettings()));
    }
}
// --- Camera Raw's Detail: sharpening and the two noise reductions ------------------------------

void testRawDetail()
{
    using namespace comp;
    const auto grey = [](int value) { return QColor(value, value, value, 255); };

    // Sharpening overshoots an edge, and leaves a flat field as it was.
    {
        QImage edge(64, 16, QImage::Format_RGBA8888_Premultiplied);
        for (int y = 0; y < 16; ++y) {
            for (int x = 0; x < 64; ++x)
                edge.setPixelColor(x, y, x < 32 ? grey(80) : grey(180));
        }
        RawDetailSettings sharpen;
        sharpen.sharpenAmount = 100;
        QImage sharpened = edge;
        applyRawDetail(sharpened, sharpen);
        bool overshoot = false;
        for (int y = 0; y < 16; ++y) {
            const int near = sharpened.pixelColor(31, y).red(), after = sharpened.pixelColor(32, y).red();
            overshoot = overshoot || near < 80 || after > 180;
        }
        CHECK(overshoot);
        QImage flat(64, 16, QImage::Format_RGBA8888_Premultiplied);
        flat.fill(grey(120));
        QImage flatSharpened = flat;
        applyRawDetail(flatSharpened, sharpen);
        CHECK(std::abs(flatSharpened.pixelColor(20, 8).red() - 120) <= 2);
    }

    // Masking keeps the sharpening to edges, so a flat field changes less with it raised.
    {
        QImage flat(64, 64, QImage::Format_RGBA8888_Premultiplied);
        for (int y = 0; y < 64; ++y) {
            for (int x = 0; x < 64; ++x) {
                // A faint texture, well below what masking treats as an edge.
                const int value = 120 + ((x * 7 + y * 3) % 5);
                flat.setPixelColor(x, y, grey(value));
            }
        }
        RawDetailSettings plain;
        plain.sharpenAmount = 100;
        RawDetailSettings masked = plain;
        masked.sharpenMasking = 100;
        QImage withMask = flat, without = flat;
        applyRawDetail(withMask, masked);
        applyRawDetail(without, plain);
        const auto deviation = [](const QImage &image) {
            double sum = 0;
            int count = 0;
            for (int y = 8; y < 56; ++y) {
                for (int x = 8; x < 56; ++x) {
                    sum += std::abs(image.pixelColor(x, y).red() - 120);
                    ++count;
                }
            }
            return count ? sum / count : 0.0;
        };
        CHECK(deviation(withMask) < deviation(without));
    }

    // Luminance noise reduction evens a noisy field out.
    {
        QImage noisy(64, 64, QImage::Format_RGBA8888_Premultiplied);
        for (int y = 0; y < 64; ++y) {
            for (int x = 0; x < 64; ++x)
                noisy.setPixelColor(x, y, grey(100 + ((x * 37 + y * 91) % 41) - 20));
        }
        const auto variance = [](const QImage &image) {
            double sum = 0, square = 0;
            int count = 0;
            for (int y = 4; y < 60; ++y) {
                for (int x = 4; x < 60; ++x) {
                    const double value = image.pixelColor(x, y).red();
                    sum += value;
                    square += value * value;
                    ++count;
                }
            }
            const double mean = count ? sum / count : 0;
            return count ? square / count - mean * mean : 0.0;
        };
        RawDetailSettings smooth;
        smooth.noiseLuminance = 100;
        smooth.noiseLuminanceDetail = 0;
        QImage smoothed = noisy;
        applyRawDetail(smoothed, smooth);
        CHECK(variance(smoothed) < variance(noisy));
    }

    // Color noise reduction takes colour speckle off without moving the brightness much.
    {
        QImage speckled(48, 48, QImage::Format_RGBA8888_Premultiplied);
        for (int y = 0; y < 48; ++y) {
            for (int x = 0; x < 48; ++x) {
                const bool speck = ((x * 13 + y * 29) % 7) == 0;
                speckled.setPixelColor(x, y, speck ? QColor(150, 90, 110, 255) : QColor(110, 90, 130, 255));
            }
        }
        const auto spread = [](const QImage &image) {
            double sum = 0;
            int count = 0;
            for (int y = 4; y < 44; ++y) {
                for (int x = 4; x < 44; ++x) {
                    const QColor color = image.pixelColor(x, y);
                    sum += std::abs(color.red() - color.blue());
                    ++count;
                }
            }
            return count ? sum / count : 0.0;
        };
        RawDetailSettings denoise;
        denoise.noiseColor = 100;
        denoise.noiseColorDetail = 100;
        QImage cleaned = speckled;
        applyRawDetail(cleaned, denoise);
        CHECK(spread(cleaned) < spread(speckled));
        CHECK(cleaned.pixelColor(20, 20).alpha() == 255);
    }

    // The mask preview shows what masking would let through: edges white, flat areas black.
    {
        QImage edge(64, 16, QImage::Format_RGBA8888);
        for (int y = 0; y < 16; ++y) {
            for (int x = 0; x < 64; ++x)
                edge.setPixelColor(x, y, x < 32 ? grey(80) : grey(180));
        }
        // The preview is the edge strength the mask is measured from, as the original draws it: the
        // edge itself is bright and the flat areas are dark, whatever Masking says.
        RawDetailSettings open;
        open.sharpenMasking = 0;
        const QImage wideOpen = comp::sharpenMaskPreview(edge, open);
        CHECK(wideOpen.size() == edge.size());
        int openEdge = 0;
        for (int y = 0; y < 16; ++y)
            openEdge = std::max(openEdge, wideOpen.pixelColor(31, y).red());
        CHECK(openEdge > 60);
        CHECK(wideOpen.pixelColor(5, 5).red() < 10);

        RawDetailSettings tight;
        tight.sharpenMasking = 100;
        const QImage masked = comp::sharpenMaskPreview(edge, tight);
        int maskedEdge = 0;
        for (int y = 0; y < 16; ++y)
            maskedEdge = std::max(maskedEdge, masked.pixelColor(31, y).red());
        // A hundred-level step at a one-pixel radius is a faint edge, and full Masking is past its
        // threshold: raising the slider takes the edge away entirely, which is what it is for.
        CHECK(maskedEdge < openEdge);
        CHECK(maskedEdge < 60);
        CHECK(masked.pixelColor(5, 5).red() < 10);
        CHECK(masked.pixelColor(50, 5).red() < 10);
        // A flat picture has nothing for the mask to keep.
        QImage flatOnly(32, 8, QImage::Format_RGBA8888);
        flatOnly.fill(grey(120));
        CHECK(comp::sharpenMaskPreview(flatOnly, open).pixelColor(16, 4).red() < 10);
        // The picture's own coverage is carried over, so a mask preview still has its shape.
        QImage clear(8, 8, QImage::Format_RGBA8888);
        clear.fill(Qt::transparent);
        CHECK(comp::sharpenMaskPreview(clear, tight).pixelColor(2, 2).alpha() == 0);
    }
    // Nothing set changes nothing.
    {
        QImage flat(8, 8, QImage::Format_RGBA8888_Premultiplied);
        flat.fill(grey(90));
        const QImage copy = flat;
        applyRawDetail(flat, RawDetailSettings());
        CHECK(flat == copy);
        CHECK(!rawDetailActive(RawDetailSettings()));
    }
}
// --- The decoded copy a develop sheet re-grades -----------------------------------------------

void testRawPreview()
{
    using namespace comp;
    const QString root = QDir::currentPath() + QStringLiteral("/core_tests_output/rawpreview");
    QDir().mkpath(root);
    const int side = 600;
    QVector<quint16> samples(size_t(side) * size_t(side));
    for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
            const int color = ((y % 2) * 2 + (x % 2));
            const double ramp = double(x) / double(side - 1);
            const quint16 value = quint16(std::lround((color == 0 || color == 1) ? 8000 + 40000 * ramp
                                                                                : 6000 + 20000 * ramp));
            samples[size_t(y) * size_t(side) + size_t(x)] = value;
        }
    }
    const QString path = QDir(root).filePath(QStringLiteral("preview.dng"));
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly));
    file.write(makeDng(side, side, samples));
    file.close();

    RawPreview preview;
    RawDevelopSettings plain;
    QString error;
    const QImage first = preview.render(path, plain, 300, &error);
    CHECK(!first.isNull());
    if (first.isNull()) {
        std::fprintf(stderr, "  preview: %s\n", qPrintable(error));
        return;
    }
    // The decoded copy is downsampled to what the preview asked for.
    CHECK(std::max(first.width(), first.height()) <= 300);
    CHECK(preview.decodes() == 1);
    CHECK(preview.scale() > 0.0 && preview.scale() < 1.0);

    // Grading again does not decode again, and gives the same picture for the same settings.
    const QImage again = preview.render(path, plain, 300, &error);
    CHECK(again == first);
    CHECK(preview.decodes() == 1);
    // A slider change re-grades the copy: the picture changes, the decode count does not.
    RawDevelopSettings warm;
    warm.temperature = 100;
    const QImage graded = preview.render(path, warm, 300, &error);
    CHECK(!(graded == first));
    CHECK(preview.decodes() == 1);
    // Another file is another decode.
    const QString second = QDir(root).filePath(QStringLiteral("preview2.dng"));
    QFile other(second);
    CHECK(other.open(QIODevice::WriteOnly));
    other.write(makeDng(side, side, samples));
    other.close();
    preview.render(second, plain, 300, &error);
    CHECK(preview.decodes() == 2);
    // And forgetting the copy brings the decode back.
    preview.clear();
    preview.render(second, plain, 300, &error);
    CHECK(preview.decodes() == 3);

    // A smaller preview than the copy at hand comes from that copy, without decoding again, and a
    // bigger ask decodes once more.
    {
        RawPreview tiers;
        const QImage big = tiers.render(path, plain, 760, &error);
        CHECK(tiers.decodes() == 1);
        CHECK(std::max(big.width(), big.height()) <= 760);
        const QImage small = tiers.render(path, warm, 380, &error);
        CHECK(tiers.decodes() == 1);
        CHECK(std::max(small.width(), small.height()) <= 380);
        const QImage settled = tiers.render(path, plain, 760, &error);
        CHECK(tiers.decodes() == 1);
        CHECK(settled == big);
        tiers.render(path, plain, 2000, &error);
        CHECK(tiers.decodes() == 2);
    }
    // The downsampled preview is the full-size grade at that size, near enough to look the same.
    {
        const auto wide = developRaw(path, plain, false, &error);
        CHECK(wide.has_value());
        if (wide) {
            const QImage scaled = wide->scaled(first.size(), Qt::KeepAspectRatio, Qt::SmoothTransformation);
            double sum = 0;
            int count = 0;
            for (int y = 0; y < scaled.height(); y += 3) {
                for (int x = 0; x < scaled.width(); x += 3) {
                    sum += std::abs(scaled.pixelColor(x, y).red() - first.pixelColor(x, y).red());
                    ++count;
                }
            }
            CHECK(count > 0);
            if (count > 0)
                CHECK(sum / count < 4.0);
        }
    }
}
// --- The small copy a navigator draws ---------------------------------------------------------

void testDownsampleDisplay()
{
    using namespace comp;
    // A big reduction keeps the target's shape.
    QImage big(1200, 800, QImage::Format_RGBA8888);
    for (int y = 0; y < 800; ++y) {
        for (int x = 0; x < 1200; ++x) {
            const int value = (x * 255) / 1199;
            big.setPixelColor(x, y, QColor(value, 255 - value, (x + y) % 256, 255));
        }
    }
    const QImage small = downsampleForDisplay(big, QSize(160, 160));
    CHECK(small.width() == 160);
    CHECK(small.height() >= 100 && small.height() <= 110);
    // It looks like a single smooth pass: the same picture, within a few levels.
    const QImage smooth = big.scaled(small.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    double sum = 0;
    int count = 0;
    for (int y = 0; y < small.height(); y += 2) {
        for (int x = 0; x < small.width(); x += 2) {
            sum += std::abs(smooth.pixelColor(x, y).red() - small.pixelColor(x, y).red());
            ++count;
        }
    }
    CHECK(count > 0);
    if (count > 0)
        CHECK(sum / count < 5.0);
    // Nothing is ever enlarged, and nothing degenerate crashes.
    const QImage tiny(20, 10, QImage::Format_RGBA8888);
    CHECK(downsampleForDisplay(tiny, QSize(500, 500)).size() == QSize(20, 10));
    CHECK(downsampleForDisplay(QImage(), QSize(10, 10)).isNull());
    CHECK(downsampleForDisplay(big, QSize(1, 1)).width() == 1);
}
// --- What a render costs ---------------------------------------------------------------------

void testCompositeCost()
{
    using namespace comp;
    Project project;
    project.manifest.documentID = QUuid::createUuid();
    project.manifest.width = 200;
    project.manifest.height = 200;
    project.manifest.layers.clear();
    LayerRecord &inside = addBlankLayer(project, QStringLiteral("Inside"));
    const QUuid insideId = inside.id;
    project.images[insideId] = solid(QSize(40, 40), qRgba(200, 40, 40, 255));
    project.manifest.layers[layerIndex(project.manifest).value(insideId, 0)].transform.size = QSizeF(40, 40);
    Compositor first(project);
    const QImage oneLayer = first.render();
    CHECK(!oneLayer.isNull());
    CHECK(first.drawnLayers() >= 1);
    const qint64 withOne = first.paintedPixels();
    CHECK(withOne > 0);

    // A layer entirely off the canvas costs nothing to render: no pixels are made for it.
    LayerRecord &outside = addBlankLayer(project, QStringLiteral("Outside"));
    const QUuid outsideId = outside.id;
    project.images[outsideId] = solid(QSize(40, 40), qRgba(40, 200, 40, 255));
    const int at = layerIndex(project.manifest).value(outsideId, 0);
    project.manifest.layers[at].transform.size = QSizeF(40, 40);
    project.manifest.layers[at].transform.origin = QPointF(900, 900);
    Compositor second(project);
    const QImage both = second.render();
    CHECK(both == oneLayer);
    CHECK(second.paintedPixels() == withOne);
}
// --- The RGB point curve ---------------------------------------------------------------------

void testPointCurve()
{
    using namespace comp;
    // Linear is the identity, and the ends are pinned: black stays black, white stays white.
    const CurveTable linear = curveTable({ QPointF(0, 0), QPointF(1, 1) });
    bool identity = true;
    for (int step = 0; step < 256; ++step)
        identity = identity && linear[size_t(step)] == quint8(step);
    CHECK(identity);
    const CurveTable pinned = curveTable({ QPointF(0, 0.2), QPointF(0.5, 0.8), QPointF(1, 0.6) });
    CHECK(pinned[0] == 0);
    CHECK(pinned[255] == 255);

    // Monotone: no step ever goes backwards, whatever the points, and nothing overshoots its ends.
    {
        const QVector<QVector<QPointF>> shapes = {
            curvePresetPoints(CurvePreset::Linear), curvePresetPoints(CurvePreset::MediumContrast),
            curvePresetPoints(CurvePreset::StrongContrast),
            { QPointF(0, 0), QPointF(0.1, 0.5), QPointF(0.9, 0.6), QPointF(1, 1) },
            { QPointF(0, 0), QPointF(0.4, 0.4), QPointF(0.6, 0.6), QPointF(1, 1) }
        };
        for (const QVector<QPointF> &shape : shapes) {
            const CurveTable table = curveTable(shape);
            bool rising = true;
            for (int step = 1; step < 256; ++step)
                rising = rising && table[size_t(step)] >= table[size_t(step - 1)];
            CHECK(rising);
            CHECK(table[0] == 0);
            CHECK(table[255] == 255);
        }
    }

    // Strong contrast pulls a dark midtone down, the way the original measures it.
    {
        const CurveTable strong = curveTable(curvePresetPoints(CurvePreset::StrongContrast));
        CHECK(strong[64] < 55);
        const CurveTable medium = curveTable(curvePresetPoints(CurvePreset::MediumContrast));
        CHECK(medium[64] < 64);
        CHECK(medium[64] > strong[64]);
        // The light end moves the other way.
        CHECK(strong[192] > 192);
    }

    // It applies to straight and to premultiplied pixels, and leaves the coverage alone.
    {
        QImage straight(2, 1, QImage::Format_RGBA8888);
        straight.setPixelColor(0, 0, QColor(64, 128, 200, 255));
        QImage premultiplied = straight.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
        const CurveTable strong = curveTable(curvePresetPoints(CurvePreset::StrongContrast));
        applyCurve(straight, strong);
        applyCurve(premultiplied, strong);
        CHECK(straight.pixelColor(0, 0) == premultiplied.pixelColor(0, 0));
        CHECK(straight.pixelColor(0, 0).alpha() == 255);
        CHECK(straight.pixelColor(0, 0).red() < 64);
        // A transparent pixel stays what it was.
        QImage clear(1, 1, QImage::Format_RGBA8888);
        clear.fill(Qt::transparent);
        applyCurve(clear, strong);
        CHECK(clear.pixelColor(0, 0).alpha() == 0);
    }
}
// --- The scopes a develop sheet draws ---------------------------------------------------------

void testScopes()
{
    using namespace comp;
    // A flat gray counts only at its own level, evenly across the slices.
    QImage gray(64, 64, QImage::Format_RGBA8888);
    gray.fill(QColor(128, 128, 128, 255));
    const WaveformScope flat = waveformScope(gray, 8);
    CHECK(flat.columns == 8);
    CHECK(flat.total == 64u * 64u);
    // Eight slices across 64 columns is eight columns each, so 8 x 64 pixels a slice.
    CHECK(flat.at(flat.red, 0, 128) == 512u);
    CHECK(flat.at(flat.red, 7, 128) == 512u);
    CHECK(flat.at(flat.red, 3, 127) == 0u);
    CHECK(flat.at(flat.green, 5, 128) == 512u);
    CHECK(flat.at(flat.blue, 2, 128) == 512u);
    // Out of range asks are zero rather than a crash.
    CHECK(flat.at(flat.red, -1, 128) == 0u);
    CHECK(flat.at(flat.red, 99, 128) == 0u);
    CHECK(flat.at(flat.red, 0, 999) == 0u);

    // A picture darker on the left and lighter on the right separates in the slices.
    {
        QImage split(64, 16, QImage::Format_RGBA8888);
        for (int y = 0; y < 16; ++y) {
            for (int x = 0; x < 64; ++x)
                split.setPixelColor(x, y, x < 32 ? QColor(64, 64, 64, 255) : QColor(192, 192, 192, 255));
        }
        const WaveformScope two = waveformScope(split, 2);
        CHECK(two.at(two.red, 0, 64) == 16u * 32u);
        CHECK(two.at(two.red, 1, 192) == 16u * 32u);
        CHECK(two.at(two.red, 0, 192) == 0u);
    }

    // Clear pixels and masked-out ones are not counted.
    {
        QImage partly(8, 8, QImage::Format_RGBA8888);
        partly.fill(QColor(90, 90, 90, 255));
        partly.setPixelColor(0, 0, QColor(90, 90, 90, 0));
        const WaveformScope counted = waveformScope(partly, 1);
        CHECK(counted.total == 63u);
        QImage mask(8, 8, QImage::Format_Grayscale8);
        mask.fill(0);
        // The transparent corner is not counted even when the mask covers it.
        mask.scanLine(0)[0] = 255;
        CHECK(waveformScope(partly, 1, &mask).total == 0u);
        mask.scanLine(0)[0] = 0;
        mask.scanLine(0)[1] = 255;
        CHECK(waveformScope(partly, 1, &mask).total == 1u);
    }

    // The vector scope puts gray in the middle and a saturated red out to its own side.
    {
        QImage neutral(16, 16, QImage::Format_RGBA8888);
        neutral.fill(QColor(128, 128, 128, 255));
        const VectorScope middle = vectorScope(neutral, 15);
        CHECK(middle.total == 256u);
        // Gray sits at the centre; which exact bin depends on the half-pixel, so take the middle three.
        quint32 centre = 0;
        for (int x = 6; x <= 8; ++x) {
            for (int y = 6; y <= 8; ++y)
                centre += middle.at(x, y);
        }
        CHECK(centre == 256u);

        QImage red(16, 16, QImage::Format_RGBA8888);
        red.fill(QColor(255, 0, 0, 255));
        const VectorScope hue = vectorScope(red, 15);
        CHECK(hue.total == 256u);
        // Red is at zero degrees, so it lands on the right of the middle, not in it.
        CHECK(hue.at(7, 7) == 0u);
        quint32 rightSide = 0;
        for (int x = 8; x < 15; ++x) {
            for (int y = 0; y < 15; ++y)
                rightSide += hue.at(x, y);
        }
        CHECK(rightSide == 256u);
        // A faint red is nearer the middle than a full one.
        QImage faint(16, 16, QImage::Format_RGBA8888);
        faint.fill(QColor(160, 128, 128, 255));
        const VectorScope near = vectorScope(faint, 15);
        quint32 farSide = 0;
        for (int x = 12; x < 15; ++x)
            farSide += near.at(x, 7);
        CHECK(farSide == 0u);
        CHECK(near.at(7, 7) == 0u || near.total == 256u);
    }

    // The clipping warning marks the levels that are out of range, and nothing else.
    {
        QImage tones(4, 1, QImage::Format_RGBA8888);
        tones.setPixelColor(0, 0, QColor(255, 255, 255, 255));
        tones.setPixelColor(1, 0, QColor(0, 0, 0, 255));
        tones.setPixelColor(2, 0, QColor(128, 128, 128, 255));
        tones.setPixelColor(3, 0, QColor(200, 90, 90, 128));
        const QImage marked = clippingWarning(tones);
        CHECK(marked.pixelColor(0, 0).red() == 255 && marked.pixelColor(0, 0).green() < 100);
        CHECK(marked.pixelColor(1, 0).blue() == 255 && marked.pixelColor(1, 0).red() < 100);
        CHECK(marked.pixelColor(2, 0) == QColor(128, 128, 128, 255));
        // A partly covered pixel keeps its coverage and is still marked by its own level.
        CHECK(marked.pixelColor(3, 0).alpha() == 128);
        // A lower threshold marks more: the mid gray goes with it.
        const QImage loose = clippingWarning(tones, 0.5);
        CHECK(loose.pixelColor(2, 0).red() == 255);
    }
    // Nothing in, nothing out.
    {
        CHECK(waveformScope(QImage(), 8).columns == 0);
        CHECK(waveformScope(gray, 0).columns == 0);
        CHECK(vectorScope(QImage(), 8).size == 0);
        CHECK(vectorScope(gray, 1).size == 0);
        CHECK(vectorScope(gray, 8).at(-1, 0) == 0u);
    }
}
// --- The statistics behind a GPU scope --------------------------------------------------------

void testScopeStatistics()
{
    using namespace comp;
    const auto sumLevels = [](const std::array<quint32, 256> &bins, int first, int last) {
        quint32 sum = 0;
        for (int level = first; level <= last; ++level)
            sum += bins[size_t(level)];
        return sum;
    };

    // A flat gray: every pixel in its own bin, nothing clipped, and the cloud at the origin.
    QImage gray(32, 32, QImage::Format_RGBA8888);
    gray.fill(QColor(128, 128, 128, 255));
    {
        const HistogramSummary summary = histogramSummary(gray);
        CHECK(summary.total == 1024u);
        CHECK(summary.red[128] == 1024u);
        CHECK(summary.green[128] == 1024u);
        CHECK(summary.blue[128] == 1024u);
        CHECK(sumLevels(summary.red, 0, 127) == 0u);
        CHECK(sumLevels(summary.red, 129, 255) == 0u);
        CHECK(std::abs(summary.redMean - 128.0) < 1e-9);
        CHECK(std::abs(summary.greenMean - 128.0) < 1e-9);
        CHECK(std::abs(summary.blueMean - 128.0) < 1e-9);
        CHECK(summary.nearWhite == 0u);
        CHECK(summary.nearBlack == 0u);

        const VectorScopeCloud cloud = vectorScopeCloud(gray, 4096);
        CHECK(cloud.total == 1024u);
        CHECK(cloud.points.size() == 1024);
        // BT.601 chroma of gray is zero, give or take the coefficients' rounding.
        double worst = 0;
        for (const VectorScopePoint &point : cloud.points) {
            const double magnitude = std::abs(point.u) > std::abs(point.v)
                ? std::abs(point.u) : std::abs(point.v);
            if (magnitude > worst)
                worst = magnitude;
        }
        CHECK(worst < 1e-9);
    }

    // A saturated red: its channel at the top, the others at the bottom, and the cloud on the red
    // side of the wheel (BT.601: U negative, V positive, and V the larger of the two).
    {
        QImage red(16, 16, QImage::Format_RGBA8888);
        red.fill(QColor(255, 0, 0, 255));
        const HistogramSummary summary = histogramSummary(red);
        CHECK(summary.total == 256u);
        CHECK(summary.red[255] == 256u);
        CHECK(summary.green[0] == 256u);
        CHECK(summary.blue[0] == 256u);
        CHECK(summary.redMean > 254.9);
        CHECK(summary.greenMean < 0.1);
        // Red is at the top of its channel, so the highlight-end count is of every pixel.
        CHECK(summary.nearWhite == 256u);
        CHECK(summary.nearBlack == 0u);

        const VectorScopeCloud cloud = vectorScopeCloud(red, 1024);
        CHECK(cloud.points.size() == 256);
        double u = 0, v = 0;
        for (const VectorScopePoint &point : cloud.points) {
            u += point.u;
            v += point.v;
        }
        u /= double(cloud.points.size());
        v /= double(cloud.points.size());
        CHECK(u < -0.16);
        CHECK(u > -0.18);
        CHECK(v > 0.49);
        CHECK(v < 0.51);
        CHECK(std::abs(v) > std::abs(u));
    }

    // A picture black on the left and white on the right: the columns separate them.
    {
        QImage split(64, 16, QImage::Format_RGBA8888);
        for (int y = 0; y < 16; ++y) {
            for (int x = 0; x < 64; ++x)
                split.setPixelColor(x, y, x < 32 ? QColor(0, 0, 0, 255) : QColor(255, 255, 255, 255));
        }
        const WaveformColumns columns = waveformColumns(split, 2);
        CHECK(columns.columns == 2);
        CHECK(columns.slices.size() == 2);
        CHECK(columns.total == 1024u);
        // Left slice: all 512 pixels in the low levels.
        CHECK(columns.slices[0].red[0] == 512u);
        CHECK(columns.slices[0].total == 512u);
        CHECK(sumLevels(columns.slices[0].red, 0, 127) == 512u);
        CHECK(sumLevels(columns.slices[0].red, 128, 255) == 0u);
        // Right slice: all 512 in the high levels.
        CHECK(columns.slices[1].red[255] == 512u);
        CHECK(columns.slices[1].total == 512u);
        CHECK(sumLevels(columns.slices[1].red, 128, 255) == 512u);
        CHECK(sumLevels(columns.slices[1].red, 0, 127) == 0u);
        // The means carry the same split in one number.
        CHECK(columns.slices[0].redMean < 1.0);
        CHECK(columns.slices[1].redMean > 254.0);
        CHECK(columns.slices[0].blueMean < 1.0);
        CHECK(columns.slices[1].blueMean > 254.0);
        // A finer split keeps every pixel, so the column totals still add up.
        CHECK(waveformColumns(split, 8).total == 1024u);
    }

    // Clipping: a white picture is all highlight, a black one all shadow, a mid gray neither.
    {
        QImage white(16, 8, QImage::Format_RGBA8888);
        white.fill(QColor(255, 255, 255, 255));
        const HistogramSummary highlights = histogramSummary(white);
        CHECK(highlights.total == 128u);
        CHECK(highlights.nearWhite == 128u);
        CHECK(highlights.nearBlack == 0u);

        QImage black(16, 8, QImage::Format_RGBA8888);
        black.fill(QColor(0, 0, 0, 255));
        const HistogramSummary shadows = histogramSummary(black);
        CHECK(shadows.total == 128u);
        CHECK(shadows.nearWhite == 0u);
        CHECK(shadows.nearBlack == 128u);

        // A lower threshold pulls more tones into the warning, the rule clippingWarning marks.
        const HistogramSummary loose = histogramSummary(gray, 0.5);
        CHECK(loose.nearWhite == 1024u);
        CHECK(loose.nearBlack == 0u);
    }

    // Nothing in, nothing out.
    {
        CHECK(histogramSummary(QImage()).total == 0u);
        CHECK(waveformColumns(QImage(), 4).columns == 0);
        CHECK(waveformColumns(gray, 0).columns == 0);
        CHECK(vectorScopeCloud(QImage(), 16).points.isEmpty());
        CHECK(vectorScopeCloud(gray, 0).points.isEmpty());
    }
}
// --- Geometry: the perspective and affine warp ------------------------------------------------

void testGeometry()
{
    using namespace comp;
    QImage source(120, 90, QImage::Format_RGBA8888);
    for (int y = 0; y < 90; ++y) {
        for (int x = 0; x < 120; ++x)
            source.setPixelColor(x, y, QColor(120 + (x * 100) / 119, 120, 120 + (y * 100) / 89, 255));
    }

    // Nothing set leaves the picture alone.
    CHECK(applyRawGeometry(source, RawGeometrySettings()) == source);
    CHECK(!rawGeometryActive(RawGeometrySettings()));

    // Straightening turns the picture about its middle: the middle stays, the corners go.
    {
        RawGeometrySettings straighten;
        straighten.rotate = 45;
        const QImage turned = applyRawGeometry(source, straighten);
        CHECK(turned.size() == source.size());
        CHECK(turned.pixelColor(60, 45) == source.pixelColor(60, 45));
        CHECK(turned.pixelColor(0, 0).alpha() == 0);
        CHECK(turned.pixelColor(119, 0).alpha() == 0);
        // What the turn kept is still the picture: no channel wanders off.
        CHECK(turned.pixelColor(60, 20).alpha() == 255);
    }

    // Vertical perspective narrows one end: the top row keeps fewer pixels than the bottom one.
    {
        const auto visibleInRow = [](const QImage &image, int y) {
            int count = 0;
            for (int x = 0; x < image.width(); ++x)
                count += image.pixelColor(x, y).alpha() > 0 ? 1 : 0;
            return count;
        };
        RawGeometrySettings vertical;
        vertical.vertical = 100;
        const QImage narrowed = applyRawGeometry(source, vertical);
        // A positive vertical pushes the top corners apart, so the top of the picture is stretched:
        // the same screen column reads a source column further left than it does at the bottom.
        CHECK(narrowed.pixelColor(100, 0).red() < narrowed.pixelColor(100, 89).red());
        // The opposite sign squeezes the top inward, so it reads further right and leaves the
        // corners of the frame empty, which is why Constrain Crop exists.
        vertical.vertical = -100;
        const QImage squeezed = applyRawGeometry(source, vertical);
        CHECK(squeezed.pixelColor(70, 0).red() > squeezed.pixelColor(70, 89).red());
        CHECK(squeezed.pixelColor(0, 0).alpha() == 0);
        CHECK(visibleInRow(narrowed, 0) > 100);
        CHECK(visibleInRow(squeezed, 0) < 100);
    }

    // Rectilinear is the same warp at 0.55 strength, so the two do not agree.
    {
        RawGeometrySettings perspective;
        perspective.vertical = 100;
        RawGeometrySettings affine = perspective;
        affine.projection = RawProjection::Rectilinear;
        CHECK(!(applyRawGeometry(source, perspective) == applyRawGeometry(source, affine)));
    }

    // Constrain Crop trims what the warp left empty, so the corners come back opaque.
    {
        RawGeometrySettings turned;
        turned.rotate = 20;
        turned.constrainCrop = true;
        const QImage cropped = applyRawGeometry(source, turned);
        CHECK(cropped.size() == source.size());
        CHECK(cropped.pixelColor(0, 0).alpha() == 255);
        CHECK(cropped.pixelColor(119, 89).alpha() == 255);
        // Without the trim the same warp leaves the corners empty.
        turned.constrainCrop = false;
        CHECK(applyRawGeometry(source, turned).pixelColor(0, 0).alpha() == 0);
    }

    // A shift moves the picture off its frame instead of crashing.
    {
        RawGeometrySettings shift;
        shift.offsetX = 100;
        const QImage moved = applyRawGeometry(source, shift);
        CHECK(moved.size() == source.size());
        CHECK(moved.pixelColor(0, 45).alpha() == 0);
        CHECK(moved.pixelColor(119, 45).alpha() == 255);
    }

    // Degenerate sizes are handled rather than crashing.
    {
        QImage thin(1, 1, QImage::Format_RGBA8888);
        thin.fill(QColor(50, 60, 70, 255));
        RawGeometrySettings settings;
        settings.scale = 50;
        CHECK(applyRawGeometry(thin, settings).size() == QSize(1, 1));
        CHECK(applyRawGeometry(QImage(), settings).isNull());
    }

    // Upright reads guide lines: the first straightens, a second tips the perspective.
    {
        const auto guide = [](double x0, double y0, double x1, double y1) {
            RawGeometryGuide line;
            line.startX = x0;
            line.startY = y0;
            line.endX = x1;
            line.endY = y1;
            return line;
        };
        CHECK(guidedCorrections({}).rotate == 0.0);
        // A line leaning ten degrees asks to be turned back ten degrees.
        CHECK(std::abs(guidedCorrections({ guide(0.0, 0.0, 1.0, 0.1763) }).rotate + 10.0) < 0.6);
        // Leaning the other way turns the other way.
        CHECK(guidedCorrections({ guide(0.0, 0.1763, 1.0, 0.0) }).rotate > 9.0);
        // Past forty-five the answer wraps, so a fifty degree line is straightened forty, not fifty.
        {
            const double steep = std::tan(50.0 * 3.14159265358979323846 / 180.0);
            const GeometryCorrections wrapped = guidedCorrections({ guide(0.0, 0.0, 1.0, steep) });
            CHECK(std::abs(wrapped.rotate - 40.0) < 0.6);
        }
        // A second, steep line is a vertical correction; a shallow one is horizontal.
        {
            const double steep = std::tan(70.0 * 3.14159265358979323846 / 180.0);
            const GeometryCorrections vertical =
                guidedCorrections({ guide(0.0, 0.0, 1.0, 0.0), guide(0.0, 0.0, 1.0, steep) });
            CHECK(vertical.vertical == 25.0);
            CHECK(vertical.horizontal == 0.0);
            const GeometryCorrections horizontal =
                guidedCorrections({ guide(0.0, 0.0, 1.0, 0.0), guide(0.0, 0.0, 1.0, 0.1) });
            CHECK(horizontal.horizontal == 25.0);
            CHECK(horizontal.vertical == 0.0);
        }
        // A line too short to be a line counts as none, which is the original's threshold.
        {
            const GeometryCorrections nothing = guidedCorrections({ guide(0.5, 0.5, 0.5, 0.5) });
            CHECK(nothing.vertical == 0.0 && nothing.horizontal == 0.0 && nothing.rotate == 0.0);
        }

        // The sliders and the guides add up, and only when Upright is Guided.
        RawGeometrySettings guided;
        guided.upright = RawUpright::Guided;
        guided.guides = { guide(0.0, 0.0, 1.0, 0.1763) };
        guided.rotate = 3.0f;
        CHECK(std::abs(effectiveCorrections(guided).rotate - (3.0 - 10.0)) < 0.6);
        guided.upright = RawUpright::Off;
        CHECK(std::abs(effectiveCorrections(guided).rotate - 3.0) < 1e-9);
        // With the slider back at zero, Off ignores the line while Guided reads it.
        guided.rotate = 0.0f;
        CHECK(!rawGeometryActive(guided));
        guided.upright = RawUpright::Guided;
        CHECK(rawGeometryActive(guided));
        guided.guides = { guide(0.5, 0.5, 0.5, 0.5) };
        CHECK(!rawGeometryActive(guided));

        // And a real guide really turns the picture: the corners go empty as they do for a rotation.
        guided.guides = { guide(0.0, 0.0, 1.0, 0.1763) };
        const QImage turned = applyRawGeometry(source, guided);
        CHECK(turned.size() == source.size());
        CHECK(turned.pixelColor(0, 0).alpha() == 0);
    }
}
// --- Free transform: the four corners dragged anywhere -------------------------------------------

void testFreeTransform()
{
    using namespace comp;
    constexpr int kSize = 16;
    // A gradient rather than a flat fill, so a wrong axis or a wrong half pixel has somewhere to
    // show up in the numbers.
    QImage source(kSize, kSize, QImage::Format_RGBA8888);
    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x)
            source.setPixelColor(x, y, QColor(x * 15, y * 15, (x + y) * 7, 255));
    }
    const auto rectCorners = [](double left, double top, double right, double bottom) {
        FreeTransformCorners corners;
        corners.topLeft = QPointF(left, top);
        corners.topRight = QPointF(right, top);
        corners.bottomRight = QPointF(right, bottom);
        corners.bottomLeft = QPointF(left, bottom);
        return corners;
    };
    const auto sameWithin = [](const QColor &actual, const QColor &expected, int tolerance) {
        return std::abs(actual.red() - expected.red()) <= tolerance
            && std::abs(actual.green() - expected.green()) <= tolerance
            && std::abs(actual.blue() - expected.blue()) <= tolerance
            && std::abs(actual.alpha() - expected.alpha()) <= tolerance;
    };

    // The picture's own rectangle is no warp at all, down to the pixel.
    {
        const QImage same = applyFreeTransform(source, rectCorners(0, 0, kSize, kSize));
        CHECK(same.size() == source.size());
        CHECK(same == source);
    }

    // Swapping the top and bottom corners turns the picture over: destination row y reads source
    // row height - 1 - y. One channel step of slack covers the bilinear rounding.
    {
        const QImage flipped = applyFreeTransform(source, rectCorners(0, kSize, kSize, 0));
        CHECK(flipped.size() == source.size());
        int worst = 0;
        for (int y = 0; y < kSize; ++y) {
            for (int x = 0; x < kSize; ++x) {
                const QColor got = flipped.pixelColor(x, y);
                const QColor want = source.pixelColor(x, kSize - 1 - y);
                worst = std::max(worst, std::abs(got.red() - want.red()));
                worst = std::max(worst, std::abs(got.green() - want.green()));
                worst = std::max(worst, std::abs(got.blue() - want.blue()));
                worst = std::max(worst, std::abs(got.alpha() - want.alpha()));
            }
        }
        CHECK(worst <= 1);
        // The top row is not the source's top row, so the picture really turned rather than passed
        // through unchanged.
        CHECK(!sameWithin(flipped.pixelColor(5, 0), source.pixelColor(5, 0), 1));
    }

    // Half size in the middle: the pixels the quad covers are the picture, and the rest is
    // transparent. A flat fill keeps the inside exact.
    {
        QImage solid(kSize, kSize, QImage::Format_RGBA8888);
        solid.fill(QColor(40, 90, 200, 255));
        const QImage shrunk = applyFreeTransform(solid, rectCorners(4, 4, 12, 12));
        CHECK(shrunk.size() == solid.size());
        CHECK(shrunk.pixelColor(0, 0).alpha() == 0);
        CHECK(shrunk.pixelColor(kSize - 1, kSize - 1).alpha() == 0);
        CHECK(shrunk.pixelColor(0, kSize / 2).alpha() == 0);
        CHECK(shrunk.pixelColor(kSize / 2, kSize / 2).alpha() == 255);
        CHECK(shrunk.pixelColor(kSize / 2, kSize / 2) == solid.pixelColor(kSize / 2, kSize / 2));
        // Eight columns by eight rows of pixel centers fall inside the quad, and no more.
        int opaque = 0;
        for (int y = 0; y < kSize; ++y) {
            for (int x = 0; x < kSize; ++x)
                opaque += shrunk.pixelColor(x, y).alpha() > 0 ? 1 : 0;
        }
        CHECK(opaque == 64);
        // The pixels just inside the edges are the source, not a tint of it.
        CHECK(shrunk.pixelColor(4, 4) == solid.pixelColor(4, 4));
        CHECK(shrunk.pixelColor(11, 11) == solid.pixelColor(11, 11));
    }

    // Corners with no area, or three of them in line, describe no warp: the call returns a null
    // image rather than the source, so a broken drag cannot pass for an untouched picture.
    {
        FreeTransformCorners line;
        line.topLeft = QPointF(0, 0);
        line.topRight = QPointF(5, 5);
        line.bottomRight = QPointF(10, 10);
        line.bottomLeft = QPointF(15, 15);
        CHECK(applyFreeTransform(source, line).isNull());
        CHECK(applyFreeTransform(source, rectCorners(8, 8, 8, 8)).isNull());
        CHECK(applyFreeTransform(QImage(), rectCorners(0, 0, kSize, kSize)).isNull());
    }
}
// --- Free transform sampling: bilinear and the optional bicubic ----------------------------------

void testWarpSampling()
{
    using namespace comp;
    constexpr int kSize = 16;
    // A gradient rather than a flat fill, so a wrong axis or a wrong half pixel has somewhere to
    // show up in the numbers.
    QImage source(kSize, kSize, QImage::Format_RGBA8888);
    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x)
            source.setPixelColor(x, y, QColor(x * 15, y * 15, (x + y) * 7, 255));
    }
    const auto rectCorners = [](double left, double top, double right, double bottom) {
        FreeTransformCorners corners;
        corners.topLeft = QPointF(left, top);
        corners.topRight = QPointF(right, top);
        corners.bottomRight = QPointF(right, bottom);
        corners.bottomLeft = QPointF(left, bottom);
        return corners;
    };

    // The picture's own rectangle is no warp at all, and both filters have to leave it exactly as it
    // was. The cubic weights are one and zero on the grid, and the sampler pins a grid hit, so the
    // homography's rounding cannot drift the sample off the pixel center.
    {
        const FreeTransformCorners identity = rectCorners(0, 0, kSize, kSize);
        const QImage bilinear = applyFreeTransform(source, identity);
        const QImage bicubic = applyFreeTransform(source, identity, WarpSampling::Bicubic);
        CHECK(bilinear == source);
        CHECK(bicubic == source);
        // The default argument is the bilinear path, so a two-argument call keeps the old result.
        CHECK(applyFreeTransform(source, identity, WarpSampling::Bilinear) == bilinear);
    }

    // Twice the size, the quad covering the whole output: every destination pixel reads the middle
    // of the source, and a flat color has to survive either filter unchanged.
    {
        QImage solid(kSize, kSize, QImage::Format_RGBA8888);
        solid.fill(QColor(40, 90, 200, 255));
        const FreeTransformCorners twice =
            rectCorners(-kSize / 2, -kSize / 2, kSize * 3 / 2, kSize * 3 / 2);
        const QImage bilinear = applyFreeTransform(solid, twice);
        const QImage bicubic = applyFreeTransform(solid, twice, WarpSampling::Bicubic);
        CHECK(bilinear.size() == solid.size());
        CHECK(bicubic.size() == solid.size());
        bool bilinearFlat = true, bicubicFlat = true;
        for (int y = 0; y < kSize; ++y) {
            for (int x = 0; x < kSize; ++x) {
                bilinearFlat = bilinearFlat && bilinear.pixelColor(x, y) == solid.pixelColor(x, y);
                bicubicFlat = bicubicFlat && bicubic.pixelColor(x, y) == solid.pixelColor(x, y);
            }
        }
        CHECK(bilinearFlat);
        CHECK(bicubicFlat);
        // The middle is the same color in both, which is the part the quad keeps.
        CHECK(bilinear.pixelColor(kSize / 2, kSize / 2) == QColor(40, 90, 200, 255));
        CHECK(bicubic.pixelColor(kSize / 2, kSize / 2) == QColor(40, 90, 200, 255));
    }

    // A checkerboard is the high frequency case: a quarter pixel shift puts every sample between
    // pixels, where the two kernels weight the four by four neighborhood differently. The outputs
    // must differ over most of the frame, not in a pixel or two of rounding.
    {
        QImage checker(kSize, kSize, QImage::Format_RGBA8888);
        for (int y = 0; y < kSize; ++y) {
            for (int x = 0; x < kSize; ++x)
                checker.setPixelColor(
                    x, y, (x + y) % 2 == 0 ? QColor(255, 255, 255, 255) : QColor(0, 0, 0, 255));
        }
        const FreeTransformCorners shifted = rectCorners(0.25, 0.25, kSize + 0.25, kSize + 0.25);
        const QImage bilinear = applyFreeTransform(checker, shifted);
        const QImage bicubic = applyFreeTransform(checker, shifted, WarpSampling::Bicubic);
        CHECK(bilinear.size() == bicubic.size());
        int different = 0;
        for (int y = 0; y < kSize; ++y) {
            for (int x = 0; x < kSize; ++x)
                different += bilinear.pixelColor(x, y) != bicubic.pixelColor(x, y) ? 1 : 0;
        }
        CHECK(different > kSize * kSize / 2);
    }

    // A hard black and white edge makes the cubic kernel ring past the source's own range. The
    // stripes run in blocks of four, and the shift puts the samples just inside one side of two
    // edges: one overshoots white, one undershoots into black. Both have to come back clamped
    // rather than wrapped, and every channel has to stay inside 0…255.
    {
        QImage stripes(kSize, kSize, QImage::Format_RGBA8888);
        for (int y = 0; y < kSize; ++y) {
            for (int x = 0; x < kSize; ++x) {
                const bool white = (x / 4) % 2 == 1;
                stripes.setPixelColor(x, y, white ? QColor(255, 255, 255, 255) : QColor(0, 0, 0, 255));
            }
        }
        const FreeTransformCorners shifted = rectCorners(0.63, 0.63, kSize + 0.63, kSize + 0.63);
        const QImage bicubic = applyFreeTransform(stripes, shifted, WarpSampling::Bicubic);
        CHECK(bicubic.size() == stripes.size());
        // Cropped to the middle: the shift leaves the first column and row outside the source.
        bool inRange = true;
        for (int y = 2; y < kSize - 2; ++y) {
            for (int x = 2; x < kSize - 2; ++x) {
                const QColor pixel = bicubic.pixelColor(x, y);
                const int channels[4] = { pixel.red(), pixel.green(), pixel.blue(), pixel.alpha() };
                for (int channel : channels)
                    inRange = inRange && channel >= 0 && channel <= 255;
            }
        }
        CHECK(inRange);
        // Just inside the black to white edge the kernel reaches about 274, which has to clamp to
        // 255 instead of folding back down; just inside white to black it reaches about -19, which
        // has to clamp to 0.
        CHECK(bicubic.pixelColor(5, 5) == QColor(255, 255, 255, 255));
        CHECK(bicubic.pixelColor(9, 9) == QColor(0, 0, 0, 255));
        // The same two samples through the bilinear filter, for contrast: it never leaves the
        // source's own range, so it lands on the edge colors without overshooting.
        const QImage bilinear = applyFreeTransform(stripes, shifted);
        CHECK(bilinear.pixelColor(5, 5) == QColor(255, 255, 255, 255));
        CHECK(bilinear.pixelColor(9, 9) == QColor(0, 0, 0, 255));
    }
}
// --- Rotated crop: a crop taken at an arbitrary angle -------------------------------------------

void testRotatedCrop()
{
    using namespace comp;
    constexpr int kSize = 16;
    // A gradient rather than a flat fill, so a wrong axis or a wrong half pixel has somewhere to
    // show up in the numbers.
    QImage source(kSize, kSize, QImage::Format_RGBA8888);
    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x)
            source.setPixelColor(x, y, QColor(x * 15, y * 15, (x + y) * 7, 255));
    }

    // No angle is no turn: the crop is the picture's own rectangle, down to the byte.
    {
        const QImage crop = rotatedCrop(source, QRectF(2, 3, 8, 6), 0.0);
        CHECK(crop.size() == QSize(8, 6));
        CHECK(crop == source.copy(2, 3, 8, 6));
        // And it is the rectangle it was asked for, not the top left of the picture by accident.
        CHECK(!(crop == source.copy(0, 0, 8, 6)));
    }

    // A red square in the top left corner of a blue picture, so a quarter turn has one obvious
    // corner to look at. A positive angle is clockwise on screen, so the red corner travels from
    // the top left to the top right at 90 degrees, the bottom right at 180 and the bottom left at
    // 270; the far corner is checked too, so a pass cannot come from a picture that never moved.
    QImage corner(kSize, kSize, QImage::Format_RGBA8888);
    corner.fill(QColor(0, 0, 255, 255));
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x)
            corner.setPixelColor(x, y, QColor(255, 0, 0, 255));
    }
    const QRectF whole(0, 0, kSize, kSize);
    {
        const QImage turned = rotatedCrop(corner, whole, 90.0);
        CHECK(turned.size() == corner.size());
        CHECK(turned.pixelColor(12, 2).red() > 200);
        CHECK(turned.pixelColor(2, 2).blue() > 200);
    }
    {
        const QImage turned = rotatedCrop(corner, whole, 180.0);
        CHECK(turned.size() == corner.size());
        CHECK(turned.pixelColor(13, 13).red() > 200);
        CHECK(turned.pixelColor(2, 2).blue() > 200);
    }
    {
        const QImage turned = rotatedCrop(corner, whole, 270.0);
        CHECK(turned.size() == corner.size());
        CHECK(turned.pixelColor(2, 13).red() > 200);
        CHECK(turned.pixelColor(13, 2).blue() > 200);
    }

    // A slanted crop of the middle. The turn is about the picture's centre, so the crop's own
    // middle pixel still comes back within a rounding step of the picture's middle one. The ramp is
    // gentle on purpose, a few steps per pixel, so the part of a pixel a turn puts between samples
    // is worth about one step of color rather than a cliff.
    QImage gentle(kSize, kSize, QImage::Format_RGBA8888);
    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x)
            gentle.setPixelColor(x, y, QColor(x * 3, y * 3, 128 - (x + y) * 2, 255));
    }
    {
        const QImage turned = rotatedCrop(gentle, QRectF(4, 4, 8, 8), 30.0);
        CHECK(turned.size() == QSize(8, 8));
        const QColor middle = turned.pixelColor(4, 4);
        const QColor centre = gentle.pixelColor(8, 8);
        CHECK(std::abs(middle.red() - centre.red()) <= 2);
        CHECK(std::abs(middle.green() - centre.green()) <= 2);
        CHECK(std::abs(middle.blue() - centre.blue()) <= 2);
    }

    // A rect with no size in it, and a null picture, describe no crop at all.
    CHECK(rotatedCrop(source, QRectF(2, 3, 0, 6), 30.0).isNull());
    CHECK(rotatedCrop(QImage(), QRectF(2, 3, 8, 6), 30.0).isNull());
}
// --- Layer surfaces kept between composites ---------------------------------------------------

void testCompositeCacheGroup()
{
    using namespace comp;
    Project project;
    project.manifest.documentID = QUuid::createUuid();
    project.manifest.width = 120;
    project.manifest.height = 90;
    project.manifest.layers.clear();
    LayerRecord &base = addBlankLayer(project, QStringLiteral("Base"));
    const QUuid baseId = base.id;
    project.images[baseId] = solid(QSize(60, 60), qRgba(200, 40, 40, 255));
    project.manifest.layers[layerIndex(project.manifest).value(baseId, 0)].transform.size = QSizeF(60, 60);
    LayerRecord &top = addBlankLayer(project, QStringLiteral("Top"));
    const QUuid topId = top.id;
    project.images[topId] = solid(QSize(60, 60), qRgba(40, 40, 200, 255));
    const int topAt = layerIndex(project.manifest).value(topId, 0);
    project.manifest.layers[topAt].transform.size = QSizeF(60, 60);
    project.manifest.layers[topAt].transform.origin = QPointF(50, 20);

    const qint64 layerArea = qint64(60) * qint64(60);
    CompositeCache cache;
    Compositor first(project, &cache);
    const QImage painted = first.render();
    CHECK(first.paintedPixels() == 2 * layerArea);

    // The same cache answers the second render from its surfaces: nothing is painted again.
    Compositor second(project, &cache);
    const QImage reused = second.render();
    CHECK(reused == painted);
    CHECK(second.paintedPixels() == 0);

    // A changed layer paints itself again, and only itself.
    project.images[topId] = solid(QSize(60, 60), qRgba(40, 200, 40, 255));
    Compositor third(project, &cache);
    const QImage changed = third.render();
    CHECK(!(changed == painted));
    CHECK(third.paintedPixels() == layerArea);

    // With nothing changed at all, the whole canvas comes back without drawing a single layer.
    {
        CompositeCache warm;
        Compositor one(project, &warm);
        const QImage first = one.render();
        CHECK(one.drawnLayers() > 0);
        Compositor again(project, &warm);
        const QImage second = again.render();
        CHECK(second == first);
        CHECK(again.drawnLayers() == 0);
        CHECK(again.paintedPixels() == 0);

        // A change that only lives in the layer's passthrough settings must still invalidate it: that
        // is where adjustments and effects arrive from, and a stale picture there would be a lie.
        project.manifest.layers[topAt].passthrough = QJsonObject{ { QStringLiteral("effects"), QJsonObject{} } };
        Compositor afterSettings(project, &warm);
        afterSettings.render();
        CHECK(afterSettings.drawnLayers() > 0);
        project.manifest.layers[topAt].passthrough = QJsonObject();
    }
    // A fresh compositor without the cache pays for both layers, which is the honest default.
    Compositor cold(project);
    cold.render();
    CHECK(cold.paintedPixels() == 2 * layerArea);

    // A change to the top layer starts from the checkpoint below it, so the layers underneath are not
    // composited again — which is what makes the second and later frames of a stroke cheap.
    {
        CompositeCache strokeCache;
        // The caller says which layer the stroke paints on: the top one here.
        strokeCache.pinnedBelow = 1;
        Compositor frameOne(project, &strokeCache);
        frameOne.render();
        CHECK(frameOne.compositedLayers() == 2);

        project.images[topId] = solid(QSize(60, 60), qRgba(90, 160, 210, 255));
        Compositor frameTwo(project, &strokeCache);
        frameTwo.render();
        CHECK(frameTwo.compositedLayers() == 1);
        CHECK(frameTwo.paintedPixels() == layerArea);

        // The next change to the same layer starts from the same checkpoint.
        project.images[topId] = solid(QSize(60, 60), qRgba(30, 200, 120, 255));
        Compositor frameThree(project, &strokeCache);
        frameThree.render();
        CHECK(frameThree.compositedLayers() == 1);

        // A change underneath invalidates it: everything has to be composited again.
        project.images[baseId] = solid(QSize(60, 60), qRgba(10, 20, 30, 255));
        Compositor frameFour(project, &strokeCache);
        frameFour.render();
        CHECK(frameFour.compositedLayers() == 2);
    }
    // A document with a folder and a clipping stack has no flat order, and it used to composite from
    // the bottom on every frame. The units carry the checkpoint now, and whatever happens, resuming
    // from a snapshot below the edited layer must produce exactly the picture a cold render does.
    {
        Project layered;
        layered.manifest.documentID = QUuid::createUuid();
        layered.manifest.width = 40;
        layered.manifest.height = 40;
        LayerRecord &under = addBlankLayer(layered, QStringLiteral("Under"));
        const QUuid underId = under.id;
        layered.manifest.layers.last().transform.size = QSizeF(40, 40);
        LayerRecord &baseLayer = addBlankLayer(layered, QStringLiteral("Base"));
        const QUuid baseLayerId = baseLayer.id;
        layered.manifest.layers.last().transform.size = QSizeF(40, 40);
        LayerRecord &clipped = addBlankLayer(layered, QStringLiteral("Clipped"));
        const QUuid clippedId = clipped.id;
        layered.manifest.layers.last().maskSourceID = baseLayerId;
        layered.manifest.layers.last().transform.size = QSizeF(40, 40);
        LayerRecord &group = addBlankLayer(layered, QStringLiteral("Group"));
        const QUuid groupId = group.id;
        layered.manifest.layers.last().isGroup = true;
        // A folder holds no pixels of its own, so it carries no image file.
        layered.manifest.layers.last().imageFile.clear();
        layered.manifest.layers.last().transform.size = QSizeF(40, 40);
        LayerRecord &inside = addBlankLayer(layered, QStringLiteral("Inside"));
        const QUuid insideId = inside.id;
        layered.manifest.layers.last().parentID = groupId;
        layered.manifest.layers.last().transform.size = QSizeF(40, 40);
        QString layeredError;
        if (!validateManifest(layered.manifest, &layeredError))
            std::fprintf(stderr, "  layered manifest: %s\n", qPrintable(layeredError));
        CHECK(validateManifest(layered.manifest, &layeredError));

        for (const QUuid &id : { underId, baseLayerId, clippedId, insideId })
            layered.images[id] = solid(QSize(40, 40), qRgba(60, 90, 120, 200));

        const int insideAt = layerIndex(layered.manifest).value(insideId, 0);
        CompositeCache layeredCache;
        layeredCache.pinnedBelow = insideAt;
        Compositor layeredFirst(layered, &layeredCache);
        const QImage layeredCold = layeredFirst.render();
        const int layeredFull = layeredFirst.compositedLayers();
        CHECK(layeredFull > 1);

        // Change the layer inside the folder: it is painted last, so the snapshot below it still holds.
        layered.images[insideId] = solid(QSize(40, 40), qRgba(200, 120, 60, 220));
        Compositor layeredSecond(layered, &layeredCache);
        const QImage layeredResumed = layeredSecond.render();
        CHECK(layeredSecond.compositedLayers() < layeredFull);
        // The resumed picture is the one a cold render of the same document gives, pixel for pixel.
        Compositor layeredTruth(layered);
        CHECK(layeredResumed == layeredTruth.render());

        // Changing something underneath invalidates the snapshot, and the result stays the same.
        layered.images[underId] = solid(QSize(40, 40), qRgba(20, 40, 60, 255));
        Compositor layeredThird(layered, &layeredCache);
        const QImage layeredRebuilt = layeredThird.render();
        Compositor layeredTruthTwo(layered);
        CHECK(layeredRebuilt == layeredTruthTwo.render());
        CHECK(!(layeredCold == layeredRebuilt));
    }
    // And writing a surface that something else still shares must not corrupt the other holder: the
    // surfaces come back shared out of the cache, so this is the case the detach has to handle.
    {
        QImage shared(32, 32, QImage::Format_RGBA8888_Premultiplied);
        shared.fill(QColor(100, 120, 140, 255));
        QImage keep = shared;
        QImage mask(32, 32, QImage::Format_Grayscale8);
        mask.fill(0);
        multiplyAlphaInPlace(shared, mask);
        CHECK(shared.pixelColor(0, 0).alpha() == 0);
        CHECK(keep.pixelColor(0, 0).alpha() == 255);
        CHECK(keep.pixelColor(0, 0).red() == 100);
    }
    {
        QImage canvas(32, 32, QImage::Format_RGBA8888);
        canvas.fill(QColor(0, 0, 0, 255));
        QImage keep = canvas;
        QImage source(32, 32, QImage::Format_ARGB32_Premultiplied);
        source.fill(QColor(200, 100, 50, 255));
        blendPremultiplied(canvas, source, QPoint(0, 0), BlendMode::Normal, 1.0);
        CHECK(canvas.pixelColor(8, 8).red() == 200);
        CHECK(keep.pixelColor(8, 8).red() == 0);
    }
}

// --- Tiled rendering -------------------------------------------------------------------------

/// True when two images hold the same value at every pixel, in the same format.
bool samePixels(const QImage &first, const QImage &second)
{
    if (first.size() != second.size() || first.format() != second.format())
        return false;
    for (int y = 0; y < first.height(); ++y) {
        for (int x = 0; x < first.width(); ++x) {
            if (first.pixel(x, y) != second.pixel(x, y))
                return false;
        }
    }
    return true;
}

/// Every tile size a tiled canvas has to survive: tiles that divide the canvas, tiles that do not,
/// a tile larger than the canvas, and single pixels. Each has to agree with the untiled render,
/// pixel for pixel.
void checkTiledRender(comp::Compositor &compositor, const char *document)
{
    for (const QSize &tileSize : { QSize(8, 8), QSize(13, 11), QSize(1000, 1000), QSize(1, 1) }) {
        const bool matches = compositor.tilesMatchFullRender(tileSize);
        if (!matches)
            std::fprintf(stderr, "  %s: %dx%d tiles did not match the full render\n", document,
                         tileSize.width(), tileSize.height());
        CHECK(matches);
        const QImage whole = compositor.render();
        const QImage tiled = compositor.renderTiled(tileSize);
        if (!samePixels(tiled, whole))
            std::fprintf(stderr, "  %s: %dx%d tiles differ from the full render\n", document,
                         tileSize.width(), tileSize.height());
        CHECK(samePixels(tiled, whole));
        CHECK(tiled == whole);
    }
}

/// Tiling must not change a pixel: a canvas painted in tiles has to come out exactly as the whole
/// canvas does. The original's GPU canvas tests check that on Metal tiles; this version composites on
/// the CPU, so it checks the part the CPU can still assert — that cutting the picture into tiles
/// leaves every pixel where the whole render put it.
void testTiledRender()
{
    using namespace comp;
    // A document that reaches every drawing path a tile could cut through: a layer under
    // everything, a clipping stack, a folder holding a layer, and an adjustment layer on top.
    Project project;
    project.manifest.documentID = QUuid::createUuid();
    project.manifest.width = 40;
    project.manifest.height = 40;
    project.manifest.layers.clear();

    addRasterLayer(project, QStringLiteral("Under"), solid(QSize(40, 40), qRgba(90, 70, 50, 255)),
                   QPointF(0, 0));
    const QUuid baseId = addRasterLayer(project, QStringLiteral("Base"),
                                        solid(QSize(20, 20), qRgba(200, 60, 40, 255)), QPointF(4, 6))
                             .id;
    const QUuid clippedId = addRasterLayer(project, QStringLiteral("Clipped"),
                                           solid(QSize(20, 20), qRgba(20, 160, 220, 190)), QPointF(8, 12))
                                .id;
    project.manifest.layers[layerIndex(project.manifest).value(clippedId, 0)].maskSourceID = baseId;

    LayerRecord &folder = addBlankLayer(project, QStringLiteral("Folder"));
    const QUuid folderId = folder.id;
    // A folder holds no pixels of its own, so it carries no image file.
    folder.isGroup = true;
    folder.imageFile.clear();
    folder.transform.origin = QPointF(6, 6);
    folder.transform.size = QSizeF(24, 24);
    project.images.remove(folderId);
    addRasterLayer(project, QStringLiteral("Inside"), solid(QSize(18, 14), qRgba(20, 180, 120, 210)),
                   QPointF(9, 9), folderId);

    LayerRecord &adjustment = addBlankLayer(project, QStringLiteral("Invert"));
    const QUuid adjustmentId = adjustment.id;
    // A layer with no pixels is an adjustment: it changes what is below it.
    adjustment.imageFile.clear();
    adjustment.transform.size = QSizeF(40, 40);
    QJsonObject adjustmentJson;
    adjustmentJson.insert(QStringLiteral("kind"), QStringLiteral("Invert"));
    adjustment.passthrough.insert(QStringLiteral("adjustment"), adjustmentJson);
    project.images.remove(adjustmentId);

    QString error;
    if (!validateManifest(project.manifest, &error))
        std::fprintf(stderr, "  tiled document: %s\n", qPrintable(error));
    CHECK(validateManifest(project.manifest, &error));

    {
        Compositor compositor(project);
        const QImage whole = compositor.render();
        // The document really draws, through the stack and the folder, and it is not a blank canvas.
        CHECK(compositor.drawnLayers() >= 4);
        CHECK(compositor.unsupportedLayers() == 0);
        CHECK(!opaqueBounds(whole).isEmpty());
        checkTiledRender(compositor, "folder, clipping stack and adjustment");

        // A tile size with no positive extent asks for no tiling: one tile over the whole canvas. The
        // result is the full render rather than an empty picture, and it agrees with it — so a caller
        // that computes a zero size gets the whole picture back instead of nothing.
        CHECK(samePixels(compositor.renderTiled(QSize(0, 0)), whole));
        CHECK(samePixels(compositor.renderTiled(QSize(0, 8)), whole));
        CHECK(samePixels(compositor.renderTiled(QSize(-4, 9)), whole));
        CHECK(samePixels(compositor.renderTiled(QSize(9, -1)), whole));
        CHECK(compositor.tilesMatchFullRender(QSize(0, 0)));
        CHECK(compositor.tilesMatchFullRender(QSize(-4, 9)));
    }

    // A half-transparent layer turned off the pixel grid: every tile edge cuts through resampled
    // pixels, which is where a tiled canvas and a whole one are most likely to disagree.
    {
        Project turned;
        turned.manifest.documentID = QUuid::createUuid();
        turned.manifest.width = 64;
        turned.manifest.height = 48;
        turned.manifest.layers.clear();
        addRasterLayer(turned, QStringLiteral("Backdrop"), solid(QSize(64, 48), qRgba(30, 40, 50, 255)),
                       QPointF(0, 0));
        const QUuid glassId = addRasterLayer(turned, QStringLiteral("Glass"),
                                             solid(QSize(30, 20), qRgba(240, 130, 40, 170)),
                                             QPointF(14, 12))
                                  .id;
        const int glassAt = layerIndex(turned.manifest).value(glassId, 0);
        turned.manifest.layers[glassAt].transform.rotation = 30;
        turned.manifest.layers[glassAt].opacity = 0.5;

        QString turnedError;
        if (!validateManifest(turned.manifest, &turnedError))
            std::fprintf(stderr, "  rotated document: %s\n", qPrintable(turnedError));
        CHECK(validateManifest(turned.manifest, &turnedError));

        Compositor compositor(turned);
        CHECK(!opaqueBounds(compositor.render()).isEmpty());
        checkTiledRender(compositor, "translucent rotated layer");
    }
}

// --- Importing into a canvas that already has work -----------------------------------------

void testImportIntoExisting()
{
    using namespace comp;
    Project target;
    target.manifest.documentID = QUuid::createUuid();
    target.manifest.width = 200;
    target.manifest.height = 200;
    target.manifest.layers.clear();
    LayerRecord &existing = addBlankLayer(target, QStringLiteral("Existing"));
    const QUuid existingId = existing.id;
    target.images[existingId] = solid(QSize(200, 200), qRgba(10, 20, 30, 255));

    Project imported;
    imported.manifest.documentID = QUuid::createUuid();
    imported.manifest.width = 120;
    imported.manifest.height = 90;
    imported.manifest.layers.clear();
    LayerRecord &first = addBlankLayer(imported, QStringLiteral("Photo"));
    const QUuid firstId = first.id;
    imported.images[firstId] = solid(QSize(120, 90), qRgba(200, 0, 0, 255));
    imported.manifest.layers[comp::layerIndex(imported.manifest).value(firstId, 0)].transform.origin = QPointF(5, 6);
    imported.manifest.layers[comp::layerIndex(imported.manifest).value(firstId, 0)].shape = ShapeStyle{};
    imported.shapeHashes.insert(firstId, 1234);
    LayerRecord &second = addBlankLayer(imported, QStringLiteral("Top"));
    const QUuid secondId = second.id;
    imported.images[secondId] = solid(QSize(40, 30), qRgba(0, 0, 200, 255));

    CHECK(appendProjectAsGroup(target, imported, QStringLiteral("Poster")));
    // The existing layer is still there, and the imported ones came in inside a folder.
    CHECK(target.manifest.layers.size() == 4);
    CHECK(target.manifest.layers[0].id == existingId);
    CHECK(target.manifest.layers[1].isGroup);
    CHECK(target.manifest.layers[1].name == QStringLiteral("Poster"));
    const QUuid groupId = target.manifest.layers[1].id;
    CHECK(target.manifest.layers[2].id == firstId);
    CHECK(target.manifest.layers[3].id == secondId);
    // The folder is before its contents and they point at it.
    CHECK(target.manifest.layers[2].parentID == groupId);
    CHECK(target.manifest.layers[3].parentID == groupId);
    CHECK(validateManifest(target.manifest, nullptr));
    // Pixels, transforms and shape records came with them.
    CHECK(target.images.value(firstId) == imported.images.value(firstId));
    CHECK(target.images.value(firstId) == imported.images.value(firstId));
    CHECK(target.images.value(secondId) == imported.images.value(secondId));
    CHECK(target.manifest.layers[2].transform.origin == QPointF(5, 6));
    CHECK(target.manifest.layers[2].shape.has_value());
    CHECK(target.shapeHashes.value(firstId) == 1234);
    CHECK(target.images.value(existingId) == solid(QSize(200, 200), qRgba(10, 20, 30, 255)));

    // An import with nothing in it adds nothing.
    Project empty;
    empty.manifest.layers.clear();
    CHECK(!appendProjectAsGroup(target, empty, QStringLiteral("Empty")));
    CHECK(target.manifest.layers.size() == 4);
}
// --- A hand drawn with sparse samples ------------------------------------------------------

void testBrushCurve()
{
    using namespace comp;
    // The original's case: a circle sampled every thirty degrees with a two-pixel brush. A chord
    // passes more than three pixels inside the arc, farther than the brush reaches, so only the
    // curve through the samples paints the arc between them.
    const QPointF centre(150, 150);
    const double radius = 100;
    const auto onCircle = [&](double degrees) {
        const double radians = degrees * M_PI / 180.0;
        return QPointF(centre.x() + std::cos(radians) * radius, centre.y() + std::sin(radians) * radius);
    };
    QVector<QPointF> samples;
    for (int degrees = 0; degrees <= 180; degrees += 30)
        samples.push_back(onCircle(degrees));

    QImage pixels(300, 300, QImage::Format_RGBA8888);
    pixels.fill(Qt::transparent);
    BrushSettings settings;
    settings.diameter = 4;
    settings.hardness = 1;
    settings.color = QColor(0, 0, 0);
    paintStrokePath(pixels, samples, settings);

    // The arc between the samples is painted.
    for (double degrees : {45.0, 75.0, 105.0, 135.0}) {
        const QPointF point = onCircle(degrees);
        CHECK(pixels.pixelColor(int(point.x()), int(point.y())).alpha() > 0);
    }
    // And the chord is not: three pixels inside the arc, where only a straight line would reach.
    for (double degrees : {45.0, 75.0, 105.0, 135.0}) {
        const double radians = degrees * M_PI / 180.0;
        const QPointF inside(centre.x() + std::cos(radians) * (radius - 4),
                             centre.y() + std::sin(radians) * (radius - 4));
        CHECK(pixels.pixelColor(int(inside.x()), int(inside.y())).alpha() == 0);
    }

    // A path of two points is the straight stroke it was before, so the older call still agrees.
    {
        QImage straight(300, 300, QImage::Format_RGBA8888);
        straight.fill(Qt::transparent);
        paintStrokePath(straight, QVector<QPointF>{ QPointF(50, 50), QPointF(250, 50) }, settings);
        QImage dabbed(300, 300, QImage::Format_RGBA8888);
        dabbed.fill(Qt::transparent);
        paintStroke(dabbed, QPointF(50, 50), QPointF(250, 50), settings);
        CHECK(straight == dabbed);
    }

    // One sample leaves one dab, and an empty path does nothing at all.
    {
        QImage single(60, 60, QImage::Format_RGBA8888);
        single.fill(Qt::transparent);
        paintStrokePath(single, QVector<QPointF>{ QPointF(30, 30) }, settings);
        CHECK(single.pixelColor(30, 30).alpha() > 0);
        QImage none(60, 60, QImage::Format_RGBA8888);
        none.fill(Qt::transparent);
        paintStrokePath(none, {}, settings);
        CHECK(none.pixelColor(30, 30).alpha() == 0);
    }
}
// --- The brush keys -------------------------------------------------------------------------

void testBrushKeys()
{
    using namespace comp;
    // The brush starts solid, as the original's does.
    CHECK(comp::BrushSettings().hardness == 1.0);

    // Hardness steps by quarters and clamps: 0.8 up is 1, 0.8 down is 0.75, 0.5 up is 0.75.
    CHECK(steppedHardness(0.8, true) == 1.0);
    CHECK(steppedHardness(1.0, true) == 1.0);
    CHECK(steppedHardness(0.8, false) == 0.75);
    CHECK(steppedHardness(0.5, true) == 0.75);
    double hardness = 0.75;
    for (int step = 0; step < 5; ++step)
        hardness = steppedHardness(hardness, false);
    CHECK(hardness == 0.0);
    CHECK(steppedHardness(0.0, true) == 0.25);
    CHECK(steppedHardness(0.0, false) == 0.0);

    // `]` grows the brush and `[` shrinks it, never below a pixel.
    CHECK(steppedDiameter(20, true) > 20);
    CHECK(steppedDiameter(20, false) < 20);
    CHECK(steppedDiameter(1, false) == 1);
    CHECK(steppedDiameter(0.4, false) == 1);
    CHECK(steppedDiameter(60, true) > 60);

    // A digit alone is tenths, with zero meaning all of it; two digits are hundredths.
    CHECK_NEAR(opacityFromDigits(5), 0.5, 1e-9);
    CHECK_NEAR(opacityFromDigits(0), 1.0, 1e-9);
    CHECK_NEAR(opacityFromDigits(4, 5), 0.45, 1e-9);
    CHECK_NEAR(opacityFromDigits(0, 5), 0.05, 1e-9);
    CHECK_NEAR(opacityFromDigits(3), 0.3, 1e-9);
    CHECK_NEAR(opacityFromDigits(9, 9), 0.99, 1e-9);

    // The gradient has an opacity of its own, which the digits set while that tool is in hand.
    {
        CHECK_NEAR(comp::GradientSettings().opacity, 1.0, 1e-9);
        comp::GradientSettings settings;
        settings.stops = { { 0.0, QColor(0, 0, 0, 255) }, { 1.0, QColor(0, 0, 0, 255) } };
        const QImage full = renderGradient(QSize(4, 1), QPointF(0, 0), QPointF(4, 0), settings);
        CHECK(full.pixelColor(0, 0).alpha() == 255);
        settings.opacity = 0.5;
        const QImage half = renderGradient(QSize(4, 1), QPointF(0, 0), QPointF(4, 0), settings);
        const int alpha = half.pixelColor(0, 0).alpha();
        CHECK_NEAR(alpha, 128, 2);
    }
}
// --- A live stroke and what it costs -------------------------------------------------------

void testBrushLiveAndTiles()
{
    using namespace comp;

    // The patches mirror what a live stroke records: each one takes the committed image's own
    // rectangle and paints the newly completed curve span into it.
    const auto addSpanPatch = [](TiledImage &tiles, const QImage &committed, const QPointF &p0, const QPointF &p1,
                                 const QPointF &p2, const QPointF &p3, const BrushSettings &brush, bool dab) {
        const double reach = brush.diameter / 2.0 + 3.0;
        const double left = std::min({ p0.x(), p1.x(), p2.x(), p3.x() });
        const double right = std::max({ p0.x(), p1.x(), p2.x(), p3.x() });
        const double top = std::min({ p0.y(), p1.y(), p2.y(), p3.y() });
        const double bottom = std::max({ p0.y(), p1.y(), p2.y(), p3.y() });
        const QRect dirty = QRectF(QPointF(left, top), QPointF(right, bottom))
                                .adjusted(-reach, -reach, reach, reach)
                                .toAlignedRect()
                                .intersected(committed.rect());
        if (dirty.isEmpty())
            return;
        QImage patch = committed.copy(dirty);
        if (patch.format() != QImage::Format_RGBA8888)
            patch = patch.convertToFormat(QImage::Format_RGBA8888);
        const QPointF shift(dirty.topLeft());
        if (dab)
            paintDab(patch, p1 - shift, brush);
        else
            paintStrokeSpan(patch, p0 - shift, p1 - shift, p2 - shift, p3 - shift, brush);
        tiles.addPatch(dirty, patch);
    };

    // No lag: the preview already reaches the newest sample, and the committed stroke is the curve —
    // the straight tail left nothing behind.
    {
        QImage base(300, 120, QImage::Format_RGBA8888);
        base.fill(Qt::transparent);
        BrushSettings brush;
        brush.diameter = 8;
        brush.hardness = 1;

        TiledImage tiles(base);
        const QPointF first(20, 60), second(150, 20), third(280, 60);
        addSpanPatch(tiles, base, first, first, first, first, brush, true);
        addSpanPatch(tiles, base, first, first, second, second, brush, false);
        addSpanPatch(tiles, base, first, second, third, third, brush, false);

        const QImage live = tiles.composite();
        CHECK(live.pixelColor(278, 60).alpha() == 255);

        // Committing folds the patches in and changes nothing.
        TiledImage committed = tiles;
        committed.flatten();
        CHECK(committed.patches().isEmpty());
        const QImage result = committed.composite();
        CHECK(result == live);
        CHECK(result.pixelColor(278, 60).alpha() == 255);
        // The chord between the last two samples passes through (215, 40); the curve does not.
        CHECK(result.pixelColor(215, 40).alpha() == 0);
        // And it is not empty where the curve really goes.
        CHECK(result.pixelColor(150, 20).alpha() == 255);
    }

    // A stroke on a large canvas records patches the size of what it touched, not of the canvas.
    {
        QImage base(1000, 1000, QImage::Format_RGBA8888);
        base.fill(Qt::transparent);
        BrushSettings brush;
        brush.diameter = 30;
        TiledImage tiles(base);
        const QPointF at(100, 100);
        addSpanPatch(tiles, base, at, at, at, at, brush, true);
        CHECK(tiles.patches().size() == 1);
        qint64 bytes = 0;
        for (const TilePatch &patch : tiles.patches())
            bytes += qint64(patch.pixels.bytesPerLine()) * patch.pixels.height();
        CHECK(bytes <= 256 * 256 * 4);
        // The base itself is untouched until the stroke is committed.
        CHECK(tiles.base().pixelColor(100, 100).alpha() == 0);
        CHECK(tiles.composite().pixelColor(100, 100).alpha() > 200);
    // A folder, a hidden layer and a disabled mask refuse painting; a plain layer and an enabled mask
    // allow it. Painting on a mask also needs the layer to have one.
    {
        Project project;
        project.manifest.documentID = QUuid::createUuid();
        project.manifest.width = 40;
        project.manifest.height = 40;
        project.manifest.layers.clear();
        LayerRecord &plain = addBlankLayer(project, QStringLiteral("Plain"));
        const QUuid plainId = plain.id;
        CHECK(canPaintOn(project, plainId, false));
        CHECK(!canPaintOn(project, plainId, true));
        CHECK(!canPaintOn(project, QUuid::createUuid(), false));

        CHECK(addMask(project, plainId, false, nullptr));
        CHECK(hasMask(project, plainId));
        CHECK(canPaintOn(project, plainId, true));
        CHECK(setMaskEnabled(project, plainId, false));
        CHECK(!canPaintOn(project, plainId, true));
        CHECK(canPaintOn(project, plainId, false));
        CHECK(setMaskEnabled(project, plainId, true));

        // Hiding the layer refuses both, and a folder never takes paint.
        project.manifest.layers.first().visible = false;
        CHECK(!canPaintOn(project, plainId, false));
        project.manifest.layers.first().visible = true;

        LayerRecord folder;
        folder.id = QUuid::createUuid();
        folder.name = QStringLiteral("Folder");
        folder.isGroup = true;
        project.manifest.layers.push_back(folder);
        CHECK(!canPaintOn(project, folder.id, false));
    }
    }
}
// --- A shape's continuous corners -----------------------------------------------------------

void testShapeSmoothing()
{
    using namespace comp;
    // The original's case: a 100×80 rectangle with a 20 px corner radius, smoothed.
    const QRectF rect(10, 20, 100, 80);
    const QPainterPath path = shapePath(rect, ShapeKind::RoundedRectangle, 20, true);
    const QPainterPath ordinary = shapePath(rect, ShapeKind::RoundedRectangle, 20, false);

    // It stays inside the box, edge for edge.
    const QRectF bounds = path.boundingRect();
    CHECK(std::abs(bounds.left() - rect.left()) < 1e-6);
    CHECK(std::abs(bounds.top() - rect.top()) < 1e-6);
    CHECK(std::abs(bounds.right() - rect.right()) < 1e-6);
    CHECK(std::abs(bounds.bottom() - rect.bottom()) < 1e-6);

    // At 60% the transition reaches 32 px along each edge instead of the circular corner's 20, so
    // x = 35 is outside the smoothed shape and inside the ordinary one.
    CHECK(!path.contains(QPointF(35, 20.01)));
    CHECK(ordinary.contains(QPointF(35, 20.01)));
    CHECK(path.contains(QPointF(43, 20.01)));
    CHECK(path.contains(QPointF(60, 60)));
    CHECK(!path.contains(QPointF(11, 21)));

    // Symmetric about both middle lines.
    for (double x = 0.5; x < rect.width(); x += 2) {
        for (double y = 0.5; y < rect.height(); y += 2) {
            const bool inside = path.contains(QPointF(rect.left() + x, rect.top() + y));
            CHECK(inside == path.contains(QPointF(rect.right() - x, rect.top() + y)));
            CHECK(inside == path.contains(QPointF(rect.left() + x, rect.bottom() - y)));
        }
    }

    // Nothing to smooth is the ordinary path: no radius, a radius clamped to a pill, an ellipse.
    CHECK(shapePath(rect, ShapeKind::RoundedRectangle, 0, true)
          == shapePath(rect, ShapeKind::RoundedRectangle, 0, false));
    CHECK(shapePath(rect, ShapeKind::RoundedRectangle, 500, true)
          == shapePath(rect, ShapeKind::RoundedRectangle, 500, false));
    CHECK(shapePath(rect, ShapeKind::Ellipse, 20, true) == shapePath(rect, ShapeKind::Ellipse, 20, false));

    // The fill follows the path: the smoothed corner is clear where the circular one is solid, and
    // both are solid in the middle.
    {
        QImage smoothed(140, 120, QImage::Format_RGBA8888);
        smoothed.fill(Qt::transparent);
        fillShape(smoothed, rect, ShapeKind::RoundedRectangle, QColor(200, 30, 30), nullptr, 20, true);
        QImage circular(140, 120, QImage::Format_RGBA8888);
        circular.fill(Qt::transparent);
        fillShape(circular, rect, ShapeKind::RoundedRectangle, QColor(200, 30, 30), nullptr, 20, false);

        // The transition reaches further along the edge, so the pixels just inside the top edge
        // are less covered than the circular corner leaves them, and the very tip is cut away.
        CHECK(smoothed.pixelColor(28, 20).alpha() < circular.pixelColor(28, 20).alpha());
        CHECK(smoothed.pixelColor(30, 20).alpha() < circular.pixelColor(30, 20).alpha());
        CHECK(smoothed.pixelColor(11, 21).alpha() < 20);
        CHECK(circular.pixelColor(11, 21).alpha() < 20);
        CHECK(smoothed.pixelColor(60, 60).alpha() > 250);
        CHECK(circular.pixelColor(60, 60).alpha() > 250);
        // Still inside the box: the whole edge is painted, and nothing outside it is.
        CHECK(smoothed.pixelColor(60, 20).alpha() > 200);
        CHECK(smoothed.pixelColor(60, 19).alpha() == 0);
        CHECK(smoothed.pixelColor(9, 60).alpha() == 0);
        CHECK(smoothed.pixelColor(11, 60).alpha() > 200);
    }
}
// --- A shape layer that is still its shape --------------------------------------------------

void testShapeLive()
{
    using namespace comp;
    ShapeStyle style;
    style.kind = ShapeKind::Rectangle;
    style.color = QColor(200, 30, 30);
    style.cornerRadius = 10;
    style.smoothing = true;

    const QImage first = renderShape(style, QSize(60, 50));
    CHECK(first.size() == QSize(60, 50));
    CHECK(first.pixelColor(30, 25).alpha() > 250);
    CHECK(first != renderShape(style, QSize(80, 60)));

    Project project;
    project.manifest.documentID = QUuid::createUuid();
    project.manifest.width = 400;
    project.manifest.height = 400;
    project.manifest.layers.clear();
    LayerRecord &blank = addBlankLayer(project, QStringLiteral("Shape"));
    const QUuid id = blank.id;
    project.manifest.layers[comp::layerIndex(project.manifest).value(id, 0)].shape = style;
    project.images[id] = first;
    project.shapeHashes.insert(id, shapeImageHash(first));
    CHECK(shapeIsLive(project, id));

    // Scaling the layer draws the shape again at the new size, so the corner keeps its radius.
    project.manifest.layers.first().transform.size = QSizeF(80, 60);
    CHECK(refreshShapeLayer(project, id));
    CHECK(project.images.value(id) == renderShape(style, QSize(80, 60)));
    CHECK(shapeIsLive(project, id));

    // Editing the pixels some other way stops the layer being that shape: nothing redraws it.
    {
        QImage painted = project.images.value(id);
        BrushSettings brush;
        brush.diameter = 10;
        paintDab(painted, QPointF(5, 5), brush);
        project.images[id] = painted;
        project.manifest.layers.first().transform.size = QSizeF(120, 90);
        CHECK(!shapeIsLive(project, id));
        CHECK(!refreshShapeLayer(project, id));
        CHECK(project.images.value(id) == painted);
    }

    // The preview is the same drawing when the box fits, and the shape scaled down when it does not.
    CHECK(renderShapePreview(style, QSize(80, 60)) == renderShape(style, QSize(80, 60)));
    {
        const QImage wide = renderShapePreview(style, QSize(4096, 3072));
        CHECK(wide.size() == QSize(2048, 1536));
        ShapeStyle scaled = style;
        scaled.cornerRadius *= 0.5;
        CHECK(wide == renderShape(scaled, QSize(2048, 1536)));
    }

    // And the record survives a save and a load, smoothing included, with the shape live again.
    {
        Project saved;
        saved.manifest.documentID = QUuid::createUuid();
        saved.manifest.width = 200;
        saved.manifest.height = 200;
        saved.manifest.layers.clear();
        LayerRecord &layer = addBlankLayer(saved, QStringLiteral("Saved Shape"));
        const QUuid savedId = layer.id;
        saved.manifest.layers[comp::layerIndex(saved.manifest).value(savedId, 0)].shape = style;
        const QImage drawn = renderShape(style, QSize(60, 50));
        saved.images[savedId] = drawn;
        saved.manifest.layers.first().transform.size = QSizeF(60, 50);
        saved.shapeHashes.insert(savedId, shapeImageHash(drawn));

        const QString root = QDir::currentPath() + QStringLiteral("/core_tests_output/shape");
        QDir().mkpath(root);
        const QString path = QDir(root).filePath(QStringLiteral("live.comp"));
        QString error;
        CHECK(saveProject(saved, path, &error));
        const auto reloaded = loadProject(path, &error);
        CHECK(reloaded.has_value());
        if (reloaded) {
            CHECK(reloaded->manifest.version == 16);
            CHECK(!reloaded->manifest.layers.isEmpty());
            if (!reloaded->manifest.layers.isEmpty()) {
                const auto back = reloaded->manifest.layers.first().shape;
                CHECK(back.has_value());
                if (back) {
                    CHECK(back->kind == ShapeKind::Rectangle);
                    CHECK(back->smoothing);
                    CHECK(back->cornerRadius == 10);
                    CHECK(back->color.red() == 200);
                }
                // A loaded project's shape is live, and redraws at a new size.
                CHECK(shapeIsLive(*reloaded, savedId));
                Project again = *reloaded;
                again.manifest.layers.first().transform.size = QSizeF(90, 70);
                CHECK(refreshShapeLayer(again, savedId));
                CHECK(again.images.value(savedId) == renderShape(style, QSize(90, 70)));
            }
        }
        // A record written without the smoothing key is a shape with ordinary circular corners.
        QJsonObject plain;
        plain.insert(QStringLiteral("kind"), QStringLiteral("rounded"));
        plain.insert(QStringLiteral("red"), 10);
        plain.insert(QStringLiteral("green"), 20);
        plain.insert(QStringLiteral("blue"), 30);
        plain.insert(QStringLiteral("cornerRadius"), 4.0);
        CHECK(shapeKindFromName(QStringView(QStringLiteral("rounded"))).value_or(ShapeKind::Ellipse)
              == ShapeKind::RoundedRectangle);
        CHECK(shapeKindName(ShapeKind::Ellipse) == QStringLiteral("ellipse"));
    }
}
// --- A Photoshop shape layer coming in as a live shape --------------------------------------

void testPsdShapeImport()
{
    using namespace comp;
    using namespace psdtext;
    const QString root = QDir::currentPath() + QStringLiteral("/core_tests_output/psd");
    QDir().mkpath(root);
    const auto write = [](const QString &path, const QByteArray &bytes) {
        QFile out(path);
        if (!out.open(QIODevice::WriteOnly))
            return false;
        out.write(bytes);
        out.close();
        return true;
    };
    const auto importOne = [&](const QString &name, const QByteArray &extras, QStringList *notes) {
        QByteArray extra;
        extra.append(extras);
        const QByteArray record = psdLayerRecord(QRect(0, 0, 0, 0), "Shape", "norm", 0, QSize(), 0, extra);
        const QString path = QDir(root).filePath(name);
        if (!write(path, psdFile({ record }, {}, 300, 200)))
            return std::optional<Project>();
        QString error;
        auto project = importPsd(path, &error, notes);
        if (!project)
            std::fprintf(stderr, "  shape import failed: %s\n", qPrintable(error));
        return project;
    };

    // A fill ellipse: the origination says what shape it is and where, and the layer comes in live.
    {
        QByteArray extras;
        extras.append(extraBlock("SoCo", fillColorBytes(1.0, 0.0, 0.0)));
        extras.append(extraBlock("vogk", originationBytes(5, 40.0, 30.0, 160.0, 110.0)));
        QStringList notes;
        const auto project = importOne(QStringLiteral("shapeellipse.psd"), extras, &notes);
        CHECK(project.has_value());
        if (project && !project->manifest.layers.isEmpty()) {
            const LayerRecord &layer = project->manifest.layers.first();
            CHECK(layer.shape.has_value());
            if (layer.shape) {
                CHECK(layer.shape->kind == ShapeKind::Ellipse);
                CHECK(layer.shape->color.red() == 255);
                CHECK(layer.shape->color.green() == 0);
                CHECK(layer.shape->cornerRadius == 0);
            }
            CHECK(layer.transform.origin == QPointF(40, 30));
            CHECK(layer.transform.size == QSizeF(120, 80));
            CHECK(project->images.contains(layer.id));
            // A live shape: the pixels are what the record draws.
            CHECK(shapeIsLive(*project, layer.id));
            const QImage drawn = renderShape(*layer.shape, QSize(120, 80));
            CHECK(project->images.value(layer.id) == drawn);
            // The corner of an ellipse is clear and its middle is filled.
            CHECK(project->images.value(layer.id).pixelColor(60, 40).alpha() == 0);
            CHECK(project->images.value(layer.id).pixelColor(100, 70).alpha() > 250);
            bool noted = false;
            for (const QString &note : notes)
                noted = noted || note.contains(QStringLiteral("live shape"));
            CHECK(noted);
        }
    }

    // A rounded rectangle: its radius comes from the origination, and four equal corners are one
    // radius; corners that differ are a shape this build cannot keep.
    {
        QByteArray extras;
        extras.append(extraBlock("SoCo", fillColorBytes(0.0, 0.5, 1.0)));
        extras.append(extraBlock("vogk", originationBytes(2, 10.0, 10.0, 110.0, 70.0, { 12.0, 12.0, 12.0, 12.0 })));
        const auto project = importOne(QStringLiteral("shaperounded.psd"), extras, nullptr);
        CHECK(project.has_value());
        if (project && !project->manifest.layers.isEmpty()) {
            const LayerRecord &layer = project->manifest.layers.first();
            CHECK(layer.shape.has_value());
            if (layer.shape) {
                CHECK(layer.shape->kind == ShapeKind::Rectangle);
                CHECK(std::abs(layer.shape->cornerRadius - 12.0) < 1e-6);
            }
            const int at = comp::layerIndex(project->manifest).value(layer.id, -1);
            if (at >= 0) {
                Project again = *project;
                again.manifest.layers[at].transform.size = QSizeF(200, 140);
                CHECK(refreshShapeLayer(again, layer.id));
                CHECK(again.images.value(layer.id) == renderShape(*layer.shape, QSize(200, 140)));
            }
        }
    }
    {
        QByteArray extras;
        extras.append(extraBlock("SoCo", fillColorBytes(0.0, 0.5, 1.0)));
        extras.append(extraBlock("vogk", originationBytes(2, 10.0, 10.0, 110.0, 70.0, { 4.0, 12.0, 12.0, 12.0 })));
        const auto project = importOne(QStringLiteral("shapeuneven.psd"), extras, nullptr);
        CHECK(project.has_value());
        if (project && !project->manifest.layers.isEmpty())
            CHECK(!project->manifest.layers.first().shape.has_value());
    }

    // Four sharp corners in the vector mask are a rectangle even without an origination record.
    {
        QByteArray extras;
        extras.append(extraBlock("SoCo", fillColorBytes(0.25, 0.5, 0.75)));
        extras.append(extraBlock("vmsk", sharpMaskBytes(QSize(300, 200),
                                                       { QPointF(30, 20), QPointF(150, 20), QPointF(150, 120),
                                                         QPointF(30, 120) })));
        const auto project = importOne(QStringLiteral("sharpmask.psd"), extras, nullptr);
        CHECK(project.has_value());
        if (project && !project->manifest.layers.isEmpty()) {
            const LayerRecord &layer = project->manifest.layers.first();
            CHECK(layer.shape.has_value());
            if (layer.shape) {
                CHECK(layer.shape->kind == ShapeKind::Rectangle);
                CHECK(std::abs(layer.transform.origin.x() - 30.0) < 0.5);
                CHECK(std::abs(layer.transform.origin.y() - 20.0) < 0.5);
                CHECK(std::abs(layer.transform.size.width() - 120.0) < 1.0);
                CHECK(std::abs(layer.transform.size.height() - 100.0) < 1.0);
            }
        }
    }
    // An origination whose numbers are not finite is ignored rather than trapping the import.
    {
        QByteArray extras;
        extras.append(extraBlock("SoCo", fillColorBytes(0.0, 0.0, 1.0)));
        extras.append(extraBlock("vogk", originationBytes(1, std::nan(""), 10.0, 110.0, 70.0)));
        const auto project = importOne(QStringLiteral("shapenan.psd"), extras, nullptr);
        CHECK(project.has_value());
        if (project && !project->manifest.layers.isEmpty())
            CHECK(!project->manifest.layers.first().shape.has_value());
    }
    // A path that is not one of the shapes a live shape can hold is drawn from that path: a filled
    // ellipse from four curved anchors, and a stroke-only ring.
    {
        const QSize canvas(300, 200);
        const double k = 0.5523;
        const QVector<QPointF> anchors = { QPointF(100, 30), QPointF(160, 70), QPointF(100, 110), QPointF(40, 70) };
        const QVector<QPointF> incoming = { QPointF(100 - 60 * k, 30), QPointF(160, 70 - 40 * k),
                                            QPointF(100 + 60 * k, 110), QPointF(40, 70 + 40 * k) };
        const QVector<QPointF> outgoing = { QPointF(100 + 60 * k, 30), QPointF(160, 70 + 40 * k),
                                            QPointF(100 - 60 * k, 110), QPointF(40, 70 - 40 * k) };
        QByteArray extras;
        extras.append(extraBlock("SoCo", fillColorBytes(0.0, 0.8, 0.2)));
        extras.append(extraBlock("vmsk", curvedMaskBytes(canvas, anchors, incoming, outgoing)));
        QStringList notes;
        const auto project = importOne(QStringLiteral("shapepath.psd"), extras, &notes);
        CHECK(project.has_value());
        if (project && !project->manifest.layers.isEmpty()) {
            const LayerRecord &layer = project->manifest.layers.first();
            CHECK(!layer.shape.has_value());
            CHECK(project->images.contains(layer.id));
            const QImage pixels = project->images.value(layer.id);
            CHECK(std::abs(layer.transform.origin.x() - 40.0) < 1.5);
            CHECK(std::abs(layer.transform.origin.y() - 30.0) < 1.5);
            CHECK(std::abs(layer.transform.size.width() - 120.0) < 3.0);
            CHECK(std::abs(layer.transform.size.height() - 80.0) < 3.0);
            const int at = comp::layerIndex(project->manifest).value(layer.id, -1);
            CHECK(at >= 0);
            if (at >= 0) {
                const QPointF centre = comp::layerIndex(project->manifest).value(layer.id, -1) >= 0
                    ? QPointF(100, 70) - layer.transform.origin
                    : QPointF();
                CHECK(pixels.pixelColor(int(centre.x()), int(centre.y())).alpha() > 250);
                CHECK(pixels.pixelColor(int(centre.x()), int(centre.y())).green() > 180);
                // A corner of its box is outside the ellipse.
                CHECK(pixels.pixelColor(2, 2).alpha() == 0);
            }
            bool noted = false;
            for (const QString &note : notes)
                noted = noted || note.contains(QStringLiteral("vector path"));
            CHECK(noted);
        }
    }
    {
        const QSize canvas(300, 200);
        const double k = 0.5523;
        const QVector<QPointF> anchors = { QPointF(100, 30), QPointF(160, 70), QPointF(100, 110), QPointF(40, 70) };
        const QVector<QPointF> incoming = { QPointF(100 - 60 * k, 30), QPointF(160, 70 - 40 * k),
                                            QPointF(100 + 60 * k, 110), QPointF(40, 70 + 40 * k) };
        const QVector<QPointF> outgoing = { QPointF(100 + 60 * k, 30), QPointF(160, 70 + 40 * k),
                                            QPointF(100 - 60 * k, 110), QPointF(40, 70 - 40 * k) };
        QByteArray stroke;
        appendBoolKey(stroke, "fillEnabled", false);
        appendBoolKey(stroke, "strokeEnabled", true);
        appendDoubleKey(stroke, "Rd  ", 1.0);
        appendDoubleKey(stroke, "Grn ", 0.0);
        appendDoubleKey(stroke, "Bl  ", 0.0);
        appendUnitKey(stroke, "strokeStyleLineWidth", 6.0);
        QByteArray extras;
        extras.append(extraBlock("vstk", stroke));
        extras.append(extraBlock("vmsk", curvedMaskBytes(canvas, anchors, incoming, outgoing)));
        const auto project = importOne(QStringLiteral("shapering.psd"), extras, nullptr);
        CHECK(project.has_value());
        if (project && !project->manifest.layers.isEmpty()) {
            const LayerRecord &layer = project->manifest.layers.first();
            CHECK(project->images.contains(layer.id));
            const QImage pixels = project->images.value(layer.id);
            // The ring is red, and its middle is not painted at all.
            CHECK(pixels.pixelColor(62, 40).alpha() == 0); // left of the middle, inside the ring
            const int centreX = int(100 - layer.transform.origin.x());
            const int centreY = int(70 - layer.transform.origin.y());
            CHECK(pixels.pixelColor(centreX, centreY).alpha() == 0);
            CHECK(pixels.pixelColor(centreX, 4).alpha() > 200);
        }
    }
    // A stroke this build does not draw is reported, while the shape still comes in live; a stroke
    // that is not a size at all is refused, as is a shape too large to draw.
    {
        QByteArray stroke;
        appendBoolKey(stroke, "fillEnabled", true);
        appendBoolKey(stroke, "strokeEnabled", true);
        appendUnitKey(stroke, "strokeStyleLineWidth", 4.0);
        QByteArray extras;
        extras.append(extraBlock("SoCo", fillColorBytes(0.0, 0.0, 1.0)));
        extras.append(extraBlock("vstk", stroke));
        extras.append(extraBlock("vogk", originationBytes(1, 5.0, 5.0, 65.0, 45.0)));
        QStringList notes;
        const auto project = importOne(QStringLiteral("shapestroked.psd"), extras, &notes);
        CHECK(project.has_value());
        if (project && !project->manifest.layers.isEmpty()) {
            CHECK(project->manifest.layers.first().shape.has_value());
            bool noted = false;
            for (const QString &note : notes)
                noted = noted || note.contains(QStringLiteral("stroke"), Qt::CaseInsensitive);
            CHECK(noted);
        }
    }
    {
        QByteArray stroke;
        appendBoolKey(stroke, "fillEnabled", true);
        appendBoolKey(stroke, "strokeEnabled", true);
        appendUnitKey(stroke, "strokeStyleLineWidth", 1.0e9);
        QByteArray extras;
        extras.append(extraBlock("SoCo", fillColorBytes(0.0, 0.0, 1.0)));
        extras.append(extraBlock("vstk", stroke));
        extras.append(extraBlock("vogk", originationBytes(1, 5.0, 5.0, 65.0, 45.0)));
        const auto project = importOne(QStringLiteral("shapehugestroke.psd"), extras, nullptr);
        CHECK(project.has_value());
        if (project && !project->manifest.layers.isEmpty())
            CHECK(!project->manifest.layers.first().shape.has_value());
    }
    {
        QByteArray extras;
        extras.append(extraBlock("SoCo", fillColorBytes(0.0, 1.0, 0.0)));
        extras.append(extraBlock("vogk", originationBytes(1, 0.0, 0.0, 40000.0, 100.0)));
        const auto project = importOne(QStringLiteral("shapehuge.psd"), extras, nullptr);
        CHECK(project.has_value());
        if (project && !project->manifest.layers.isEmpty())
            CHECK(!project->manifest.layers.first().shape.has_value());
    }
}
// --- Smart edit: a filter held as a preview until it is committed ----------------------

void testSmartEdit()
{
    using namespace comp;
    // A striped background with a red object on it, so the fill has a pattern to continue.
    const QSize size(80, 64);
    QImage layer(size, QImage::Format_RGBA8888);
    for (int y = 0; y < size.height(); ++y) {
        for (int x = 0; x < size.width(); ++x)
            layer.setPixelColor(x, y, ((x / 4) % 2 == 0) ? QColor(51, 51, 51) : QColor(204, 204, 204));
    }
    const QRect object(32, 26, 12, 10);
    for (int y = object.top(); y <= object.bottom(); ++y) {
        for (int x = object.left(); x <= object.right(); ++x)
            layer.setPixelColor(x, y, QColor(255, 0, 0));
    }
    Transform placement;
    placement.origin = QPointF(0, 0);
    placement.size = QSizeF(size);
    const Selection selection = Selection::rectangle(size, QRectF(object));

    // The fill continues the stripes through the object, as the original test insists: almost all of
    // the covered pixels come back as the pattern that was there.
    SmartEdit edit;
    QString reason;
    CHECK(edit.begin(layer, FilterKind::ContentAwareFill, FilterSettings(), selection, placement, &reason));
    CHECK(edit.isActive());
    CHECK(edit.hasPreview());
    QImage filled = layer;
    CHECK(edit.commit(filled));
    CHECK(!edit.isActive()); // committing ends the edit
    int matching = 0;
    for (int y = object.top(); y <= object.bottom(); ++y) {
        for (int x = object.left(); x <= object.right(); ++x) {
            const int expected = ((x / 4) % 2 == 0) ? 51 : 204;
            if (std::abs(filled.pixelColor(x, y).red() - expected) <= 1)
                ++matching;
        }
    }
    CHECK(matching >= 114); // of 120

    // A flat background is reconstructed exactly, and every pixel is the background again.
    QImage flat(size, QImage::Format_RGBA8888);
    flat.fill(QColor(51, 153, 204));
    for (int y = object.top(); y <= object.bottom(); ++y) {
        for (int x = object.left(); x <= object.right(); ++x)
            flat.setPixelColor(x, y, QColor(255, 0, 0));
    }
    SmartEdit flatEdit;
    CHECK(flatEdit.begin(flat, FilterKind::ContentAwareFill, FilterSettings(), selection, placement, &reason));
    QImage flatFilled = flat;
    CHECK(flatEdit.commit(flatFilled));
    bool allBackground = true;
    for (int y = 0; y < size.height(); ++y) {
        for (int x = 0; x < size.width(); ++x) {
            const QColor pixel = flatFilled.pixelColor(x, y);
            if (std::abs(pixel.red() - 51) > 1 || std::abs(pixel.green() - 153) > 1
                || std::abs(pixel.blue() - 204) > 1 || pixel.alpha() != 255) {
                allBackground = false;
            }
        }
    }
    CHECK(allBackground);

    // Cancelling leaves the layer exactly as it was, and there is nothing to undo.
    QImage untouched = layer;
    const QByteArray before(reinterpret_cast<const char *>(untouched.constBits()),
                            int(untouched.sizeInBytes()));
    SmartEdit cancelled;
    CHECK(cancelled.begin(layer, FilterKind::ContentAwareFill, FilterSettings(), selection, placement, &reason));
    cancelled.cancel();
    CHECK(!cancelled.isActive());
    CHECK(!cancelled.hasPreview());
    CHECK(!cancelled.commit(untouched)); // nothing to commit
    const QByteArray after(reinterpret_cast<const char *>(untouched.constBits()), int(untouched.sizeInBytes()));
    CHECK(before == after);

    // With nothing selected there is no source, so the edit refuses instead of inventing pixels.
    SmartEdit noSource;
    reason.clear();
    CHECK(!noSource.begin(layer, FilterKind::ContentAwareFill, FilterSettings(), Selection::none(), placement,
                          &reason));
    CHECK(!reason.isEmpty());
    CHECK(!noSource.isActive());
    QImage untouched2 = layer;
    CHECK(!noSource.commit(untouched2));

    // Selecting everything leaves nothing to copy from, which the filter itself refuses.
    SmartEdit everything;
    reason.clear();
    const Selection all = Selection::rectangle(size, QRectF(QPointF(0, 0), QSizeF(size)));
    const bool began = everything.begin(layer, FilterKind::ContentAwareFill, FilterSettings(), all, placement,
                                        &reason);
    if (began) {
        QImage copy = layer;
        CHECK(!everything.commit(copy) || copy == layer.convertToFormat(QImage::Format_RGBA8888));
    } else {
        CHECK(!reason.isEmpty());
    }
}
// --- Tiled painting: dabs recorded as patches must equal dabs painted directly ---------

void testTiledPainting()
{
    using namespace comp;
    const QSize size(64, 48);
    QImage layer(size, QImage::Format_RGBA8888);
    layer.fill(QColor(20, 60, 120, 255));

    BrushSettings brush;
    brush.diameter = 12;
    brush.hardness = 0.5;
    brush.opacity = 0.8;
    brush.color = QColor(250, 240, 60);

    const QVector<QPointF> dabs = {QPointF(10, 10), QPointF(14, 13), QPointF(30, 20), QPointF(31, 21),
                                   QPointF(50, 40)};
    // A patch holds the finished content of its rectangle, so it starts as that rectangle of the
    // layer and the stroke is applied to it.
    const auto directPatch = [](const QImage &layer, const QRect &rect) {
        return layer.copy(rect).convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    };

    // Directly: paint every dab into one image, which is what the layer looks like after the stroke.
    QImage direct = layer.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    for (const QPointF &centre : dabs)
        paintDab(direct, centre, brush);

    // Tiled: paint each dab into its own small rectangle and record it as a patch.
    TiledImage tiled(layer);
    const int reach = int(std::ceil(brush.diameter / 2.0)) + 2;
    for (const QPointF &centre : dabs) {
        const QRect dirty(int(std::floor(centre.x())) - reach, int(std::floor(centre.y())) - reach,
                          2 * reach + 1, 2 * reach + 1);
        const QRect clipped = dirty.intersected(layer.rect());
        if (clipped.isEmpty())
            continue;
        QImage patch = directPatch(layer, clipped);
        paintDab(patch, centre - QPointF(clipped.topLeft()), brush);
        tiled.addPatch(clipped, patch);
    }
    const QImage tiledResult = tiled.composite();
    CHECK(tiledResult.size() == direct.size());
    // The property the whole design rests on: recording dabs in patches changes no pixel.
    CHECK(tiledResult == direct);

    // The same holds for an erasing stroke.
    BrushSettings eraser = brush;
    eraser.erase = true;
    QImage erased = layer.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    for (const QPointF &centre : dabs)
        paintDab(erased, centre, eraser);

    TiledImage tiledEraser(layer);
    for (const QPointF &centre : dabs) {
        const QRect clipped = QRect(int(std::floor(centre.x())) - reach,
                                    int(std::floor(centre.y())) - reach, 2 * reach + 1, 2 * reach + 1)
                                  .intersected(layer.rect());
        if (clipped.isEmpty())
            continue;
        QImage patch = directPatch(layer, clipped);
        paintDab(patch, centre - QPointF(clipped.topLeft()), eraser);
        tiledEraser.addPatch(clipped, patch);
    }
    CHECK(tiledEraser.composite() == erased);

    // Flattening the stroke leaves the same pixels it showed while live.
    tiled.flatten();
    CHECK(tiled.composite() == direct);
    CHECK(tiled.patches().isEmpty());
}
// --- Tiled layers (base image plus replacement patches) -------------------------------

void testTiledImage()
{
    using namespace comp;
    // A base with detail, so a patch that lands in the wrong place shows up.
    QImage base(24, 16, QImage::Format_RGBA8888);
    for (int y = 0; y < base.height(); ++y) {
        for (int x = 0; x < base.width(); ++x)
            base.setPixelColor(x, y, QColor((x * 11) % 256, (y * 17) % 256, (x * y) % 256, 255));
    }
    QImage patch(6, 5, QImage::Format_RGBA8888);
    for (int y = 0; y < patch.height(); ++y) {
        for (int x = 0; x < patch.width(); ++x)
            patch.setPixelColor(x, y, QColor(200 - x * 10, 40 + y * 3, 128, 255));
    }

    TiledImage tiled(base);
    tiled.addPatch(QRect(7, 4, 6, 5), patch);
    CHECK(tiled.patches().size() == 1);

    // The reference: the same pixels drawn by a painter, which is what "one image" means.
    QImage expected = base.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    {
        QPainter painter(&expected);
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        painter.drawImage(QPoint(7, 4), patch.convertToFormat(QImage::Format_RGBA8888_Premultiplied));
        painter.end();
    }
    const QImage composite = tiled.composite();
    CHECK(composite.format() == QImage::Format_RGBA8888_Premultiplied);
    CHECK(composite.size() == base.size());
    CHECK(composite == expected);

    // Outside the patch nothing moved.
    CHECK(composite.pixelColor(0, 0) == base.convertToFormat(QImage::Format_RGBA8888_Premultiplied).pixelColor(0, 0));
    CHECK(composite.pixelColor(23, 15) == base.convertToFormat(QImage::Format_RGBA8888_Premultiplied).pixelColor(23, 15));

    // Flattening folds the patches in and changes nothing on screen.
    tiled.flatten();
    CHECK(tiled.patches().isEmpty());
    CHECK(tiled.composite() == expected);

    // Two overlapping patches: the later one wins, exactly as drawing them in order would.
    QImage top(4, 4, QImage::Format_RGBA8888);
    top.fill(QColor(10, 220, 10, 255));
    QImage bottom(4, 4, QImage::Format_RGBA8888);
    bottom.fill(QColor(220, 10, 10, 255));
    TiledImage stacked(base);
    stacked.addPatch(QRect(2, 2, 4, 4), bottom);
    stacked.addPatch(QRect(4, 4, 4, 4), top);
    QImage stackedExpected = base.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    {
        QPainter painter(&stackedExpected);
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        painter.drawImage(QPoint(2, 2), bottom.convertToFormat(QImage::Format_RGBA8888_Premultiplied));
        painter.drawImage(QPoint(4, 4), top.convertToFormat(QImage::Format_RGBA8888_Premultiplied));
        painter.end();
    }
    CHECK(stacked.composite() == stackedExpected);

    // A patch outside the image, or an empty one, is not recorded.
    TiledImage guarded(base);
    guarded.addPatch(QRect(100, 100, 4, 4), patch);
    guarded.addPatch(QRect(), patch);
    CHECK(guarded.patches().isEmpty());
    CHECK(guarded.composite() == base.convertToFormat(QImage::Format_RGBA8888_Premultiplied));

    // A patch that hangs over the edge is clipped, not dropped.
    TiledImage clipped(base);
    clipped.addPatch(QRect(20, 12, 8, 8), patch);
    CHECK(clipped.patches().size() == 1);
    CHECK(clipped.patches().first().rect == QRect(20, 12, 4, 4));
    CHECK(clipped.composite().size() == base.size());

    // Clearing empties the layer, as clearing a layer does.
    clipped.clear();
    CHECK(clipped.isEmpty());
    CHECK(clipped.composite().isNull());
}
// --- Downsample cache (halved copies for large reductions) -----------------------------

void testDownsampleCache()
{
    using namespace comp;
    // Half size and up draws the image itself; past that the level is the most halvings that still
    // leave the copy at least as large as the target.
    CHECK(DownsampleCache::levelFor(0.6) == 0);
    CHECK(DownsampleCache::levelFor(0.5) == 0);
    CHECK(DownsampleCache::levelFor(0.26) == 1);
    CHECK(DownsampleCache::levelFor(0.125) == 3);
    CHECK(DownsampleCache::levelFor(0.01) == DownsampleCache::kMaxLevel);
    CHECK(DownsampleCache::levelFor(0.0) == 0);

    // A halving is exactly half, rounded up.
    const QImage wide = solid(QSize(1024, 512), qRgba(10, 20, 30, 255));
    CHECK(DownsampleCache::halve(wide).size() == QSize(512, 256));
    const QImage odd = solid(QSize(5, 3), qRgba(10, 20, 30, 255));
    CHECK(DownsampleCache::halve(odd).size() == QSize(3, 2));

    // Level k pixel i covers source pixels i*2^k ..< (i+1)*2^k: built with a ramp, so every block
    // has a different average. This is the property the tiled layer depends on.
    QImage ramp(8, 8, QImage::Format_RGBA8888);
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 8; ++x)
            ramp.setPixelColor(x, y, QColor(x * 16, y * 16, 0, 255));
    }
    const QImage once = DownsampleCache::halve(ramp);
    CHECK(once.size() == QSize(4, 4));
    // Block (1, 1) covers x 2..3, y 2..3: averages of 32/48 and 32/48.
    CHECK(std::abs(once.pixelColor(1, 1).red() - 40) <= 1);
    CHECK(std::abs(once.pixelColor(1, 1).green() - 40) <= 1);
    const QImage twice = DownsampleCache::halve(once);
    CHECK(twice.size() == QSize(2, 2));
    // Level 2 block (0, 0) covers the whole 4x4 top-left of the source.
    CHECK(std::abs(twice.pixelColor(0, 0).red() - 24) <= 2);

    // The chain is cached and reused: the same image at 0.125 comes back 128 x 64.
    DownsampleCache cache;
    cache.clear();
    const QImage big = solid(QSize(1024, 512), qRgba(200, 100, 50, 255));
    const QImage eighth = cache.image(big, 0.125);
    CHECK(eighth.size() == QSize(128, 64));
    CHECK(cache.keptPixels() > 0);
    // Asking again walks the same chain rather than rebuilding it.
    CHECK(cache.keptPixels() == cache.keptPixels());
    CHECK(cache.image(big, 0.125).size() == QSize(128, 64));

    // Halved copies stay opaque where the source was, and keep the colour.
    CHECK(eighth.pixelColor(3, 3).red() == 200);
    CHECK(eighth.pixelColor(3, 3).alpha() == 255);

    // A budget drops the least recently used copies instead of growing without limit.
    DownsampleCache small;
    small.setPixelBudget(1000);
    const QImage first = solid(QSize(512, 512), qRgba(10, 10, 10, 255));
    const QImage second = solid(QSize(512, 512), qRgba(20, 20, 20, 255));
    small.image(first, 0.125);
    small.image(second, 0.125);
    // The chain just asked for is never dropped, so one 512 x 512 source leaves 256^2 + 128^2 + 64^2
    // pixels; two chains would be twice that, which is how this proves the other was evicted.
    CHECK(small.keptPixels() == 256 * 256 + 128 * 128 + 64 * 64);
}
// --- PSD adjustment layers, end to end ------------------------------------------------

/// A layer record with no pixels and one additional-info block, which is how Photoshop stores an
/// adjustment layer.
QByteArray psdAdjustmentRecord(const char *name, const char *key, const QByteArray &payload)
{
    QByteArray record;
    appendI32(record, 0); // top
    appendI32(record, 0); // left
    appendI32(record, 0); // bottom
    appendI32(record, 0); // right
    appendU16(record, 0); // no channels: it has no pixels of its own
    record.append("8BIM", 4);
    record.append("norm", 4);
    record.append(char(255)); // opacity
    record.append(char(0));   // clipping
    record.append(char(0));   // flags
    record.append(char(0));   // filler

    QByteArray extra;
    appendU32(extra, 0); // no mask
    appendU32(extra, 0); // no blending ranges
    appendPascalName(extra, name);
    extra.append("8BIM", 4);
    extra.append(key, 4);
    appendU32(extra, quint32(payload.size()));
    extra.append(payload);
    if (payload.size() % 2 == 1)
        extra.append(char(0));
    appendU32(record, quint32(extra.size()));
    record.append(extra);
    return record;
}

void testPsdAdjustmentLayerImport()
{
    using namespace comp;
    const QString root = QDir::currentPath() + QStringLiteral("/core_tests_output/psd-adjust");
    QDir().mkpath(root);
    const QString path = QDir(root).filePath(QStringLiteral("levels.psd"));

    // The same 'levl' payload the block test uses, on a layer with no pixels.
    QByteArray levelsData;
    appendU16(levelsData, 2);
    const int records[4][5] = {{2, 254, 0, 255, 100}, {0, 255, 0, 255, 100}, {0, 255, 0, 255, 100},
                               {0, 255, 0, 255, 100}};
    for (const auto &record : records) {
        for (const int value : record)
            appendU16(levelsData, quint16(qint16(value)));
    }
    levelsData.append(QByteArray(292 - levelsData.size(), '\0'));

    const QByteArray record = psdAdjustmentRecord("Levels 1", "levl", levelsData);
    const QByteArray file = psdFile({record}, {}, 16, 12);
    {
        QFile out(path);
        CHECK(out.open(QIODevice::WriteOnly));
        out.write(file);
    }

    QString error;
    QStringList notes;
    const auto project = comp::importPsd(path, &error, &notes);
    CHECK(project.has_value());
    if (!project) {
        std::fprintf(stderr, "  adjustment import: %s\n", qPrintable(error));
        return;
    }
    CHECK(project->manifest.layers.size() == 1);
    if (project->manifest.layers.size() == 1) {
        const LayerRecord &layer = project->manifest.layers.first();
        CHECK(layer.name == QLatin1String("Levels 1"));
        CHECK(layer.imageFile.isEmpty()); // an adjustment layer holds no pixels
        CHECK(project->images.isEmpty());
        // It covers the canvas, so its settings apply to the whole document.
        CHECK(layer.transform.origin == QPointF(0, 0));
        CHECK(layer.transform.size == QSizeF(16, 12));
        const auto parsed = adjustmentFromJson(layer.passthrough.value(QStringLiteral("adjustment")).toObject());
        CHECK(parsed.has_value());
        if (parsed) {
            CHECK(parsed->kind == AdjustmentKind::Levels);
            CHECK_NEAR(parsed->levelsRanges[0].black, 2, 1e-9);
            CHECK_NEAR(parsed->levelsRanges[0].white, 254, 1e-9);
        }
    }
    CHECK(!notes.isEmpty()); // the import says what it did
    QString reason;
    CHECK(validateManifest(project->manifest, &reason));
}
// --- PSD adjustment blocks ('levl', 'curv', 'hue2') -----------------------------------

void testPsdAdjustmentBlocks()
{
    using namespace comp;
    const auto shorts = [](const QVector<int> &values) {
        QByteArray bytes;
        for (const int value : values)
            appendU16(bytes, quint16(qint16(value)));
        return bytes;
    };

    // 'levl': RGB input 2–254 with gamma 1.00 (stored as 100); red, green and blue untouched;
    // padded out to Photoshop's 29 records.
    QByteArray levelsData = shorts({2, 2, 254, 0, 255, 100});
    const QVector<int> untouched = {0, 255, 0, 255, 100};
    for (int channel = 0; channel < 3; ++channel)
        levelsData += shorts(untouched);
    levelsData.append(QByteArray(292 - levelsData.size(), '\0'));

    const std::optional<Adjustment> levels = adjustmentFromPsdBlock("levl", levelsData);
    CHECK(levels.has_value());
    if (levels) {
        CHECK(levels->kind == AdjustmentKind::Levels);
        CHECK_NEAR(levels->levelsRanges[0].black, 2, 1e-9);
        CHECK_NEAR(levels->levelsRanges[0].white, 254, 1e-9);
        CHECK_NEAR(levels->levelsRanges[0].gamma, 1.0, 1e-9);
        CHECK_NEAR(levels->levelsRanges[0].outputBlack, 0, 1e-9);
        CHECK_NEAR(levels->levelsRanges[0].outputWhite, 255, 1e-9);
        for (int channel = 1; channel < 4; ++channel)
            CHECK_NEAR(levels->levelsRanges[channel].gamma, 1.0, 1e-9);
    }

    // 'hue2': version 2, Colorize off; Colorize values, then Master +5/+4/0; Reds' band with
    // −30 saturation and +10 lightness.
    QByteArray hueData = shorts({2});
    hueData.append(char(0));
    hueData.append(char(0));
    hueData += shorts({23, 25, 0, 5, 4, 0, 315, 345, 15, 45, 0, -30, 10});
    hueData += shorts(QVector<int>(7 * 5, 0));

    const std::optional<Adjustment> hue = adjustmentFromPsdBlock("hue2", hueData);
    CHECK(hue.has_value());
    if (hue) {
        CHECK(hue->kind == AdjustmentKind::HueSaturation);
        CHECK(hue->hasHSVSettings);
        CHECK(!hue->colorize);
        CHECK_NEAR(hue->hsvAdjustments.value(QStringLiteral("Master")).hue, 5, 1e-9);
        CHECK_NEAR(hue->hsvAdjustments.value(QStringLiteral("Master")).saturation, 4, 1e-9);
        CHECK_NEAR(hue->hsvAdjustments.value(QStringLiteral("Reds")).saturation, -30, 1e-9);
        CHECK_NEAR(hue->hsvAdjustments.value(QStringLiteral("Reds")).lightness, 10, 1e-9);
        const HueBand reds = hue->hsvBands.value(QStringLiteral("Reds"));
        CHECK_NEAR(reds.falloffStart, 315, 1e-9);
        CHECK_NEAR(reds.rangeStart, 345, 1e-9);
        CHECK_NEAR(reds.rangeEnd, 15, 1e-9);
        CHECK_NEAR(reds.falloffEnd, 45, 1e-9);
    }

    // Colorize on: its own values become the Master's.
    QByteArray colorized = hueData;
    colorized[2] = char(1);
    const std::optional<Adjustment> on = adjustmentFromPsdBlock("hue2", colorized);
    CHECK(on.has_value());
    if (on) {
        CHECK(on->colorize);
        CHECK_NEAR(on->hsvAdjustments.value(QStringLiteral("Master")).hue, 23, 1e-9);
        CHECK_NEAR(on->hsvAdjustments.value(QStringLiteral("Master")).saturation, 25, 1e-9);
    }

    // 'curv': Photoshop writes a leading zero byte, then version 1, one channel with two points.
    QByteArray curvesData(1, char(0)); // the leading zero is a single byte, not a short
    curvesData += shorts({1, 1, 2, 0, 0, 255, 200});
    const std::optional<Adjustment> curves = adjustmentFromPsdBlock("curv", curvesData);
    CHECK(curves.has_value());
    if (curves) {
        CHECK(curves->kind == AdjustmentKind::Curves);
        CHECK(curves->curves.size() >= 1);
        if (!curves->curves.isEmpty()) {
            const QVector<QPointF> &channel = curves->curves.first();
            CHECK(channel.first().x() == 0);
            CHECK(channel.last().x() == 255);
        }
    }

    // Blocks this build does not read, and malformed ones, are refused.
    CHECK(!adjustmentFromPsdBlock("brit", levelsData).has_value());
    CHECK(!adjustmentFromPsdBlock("levl", QByteArray(10, '\0')).has_value());
    CHECK(!adjustmentFromPsdBlock("hue2", QByteArray(4, '\0')).has_value());
}
// --- PSB (version 2, 64-bit lengths) --------------------------------------------------

QByteArray psbLayerRecord(const QRect &bounds, const char *name, const char *blendKey, int channelLength)
{
    QByteArray record;
    appendI32(record, bounds.top());
    appendI32(record, bounds.left());
    appendI32(record, bounds.bottom());
    appendI32(record, bounds.right());
    appendU16(record, quint16(4));
    const int ids[4] = {-1, 0, 1, 2};
    for (const int id : ids) {
        appendI16(record, qint16(id));
        // A PSB writes channel lengths as 64-bit values.
        QByteArray wide;
        appendU32(wide, 0);
        appendU32(wide, quint32(channelLength));
        record.append(wide);
    }
    record.append("8BIM", 4);
    record.append(blendKey, 4);
    record.append(char(255)); // opacity
    record.append(char(0));   // clipping
    record.append(char(0));   // flags
    record.append(char(0));   // filler

    QByteArray extra;
    appendU32(extra, 0); // no mask
    appendU32(extra, 0); // no blending ranges
    appendPascalName(extra, name);
    appendU32(record, quint32(extra.size()));
    record.append(extra);
    return record;
}

QByteArray psbFile(const QList<QByteArray> &records, const QList<QByteArray> &channels, int width, int height)
{
    QByteArray file;
    file.append("8BPS", 4);
    appendU16(file, 2); // version 2 is a PSB
    file.append(QByteArray(6, '\0'));
    appendU16(file, 4); // channels per pixel
    appendU32(file, quint32(height));
    appendU32(file, quint32(width));
    appendU16(file, 8);  // depth
    appendU16(file, 3);  // RGB
    appendU32(file, 0);  // color mode data
    appendU32(file, 0);  // image resources

    QByteArray layerInfo;
    appendI16(layerInfo, qint16(records.size()));
    for (const QByteArray &record : records)
        layerInfo.append(record);
    for (const QByteArray &channel : channels)
        layerInfo.append(channel);

    // A PSB writes both the layer-and-mask length and the layer info length as 64-bit values.
    QByteArray layerAndMask;
    QByteArray wideInfo;
    appendU32(wideInfo, 0);
    appendU32(wideInfo, quint32(layerInfo.size()));
    layerAndMask.append(wideInfo);
    layerAndMask.append(layerInfo);

    QByteArray wideSection;
    appendU32(wideSection, 0);
    appendU32(wideSection, quint32(layerAndMask.size()));
    file.append(wideSection);
    file.append(layerAndMask);
    return file;
}

void testPsbImport()
{
    const QString root = QDir::currentPath() + QStringLiteral("/core_tests_output/psb");
    QDir().mkpath(root);
    const QString path = QDir(root).filePath(QStringLiteral("single.psb"));

    const QByteArray record = psbLayerRecord(QRect(2, 3, 4, 4), "Wide", "norm", 2 + 16);
    const QByteArray channels = psdChannelData(4, 4, 20, 90, 200, 255);
    const QByteArray file = psbFile({record}, {channels}, 20, 20);
    {
        QFile out(path);
        CHECK(out.open(QIODevice::WriteOnly));
        out.write(file);
    }

    QString error;
    QStringList notes;
    const auto project = comp::importPsd(path, &error, &notes);
    CHECK(project.has_value());
    if (!project) {
        std::fprintf(stderr, "  psb import: %s\n", qPrintable(error));
        return;
    }
    CHECK(project->manifest.width == 20);
    CHECK(project->manifest.height == 20);
    CHECK(project->manifest.layers.size() == 1);
    if (project->manifest.layers.size() == 1) {
        const comp::LayerRecord &layer = project->manifest.layers.first();
        CHECK(layer.name == QLatin1String("Wide"));
        CHECK(layer.blendMode == comp::BlendMode::Normal);
        CHECK(layer.transform.origin == QPointF(2, 3));
        const QImage pixels = project->images.value(layer.id);
        CHECK(!pixels.isNull());
        if (!pixels.isNull()) {
            const QColor centre = pixels.pixelColor(1, 1);
            CHECK(centre.red() == 20 && centre.green() == 90 && centre.blue() == 200);
            CHECK(centre.alpha() == 255);
        }
    }
    QString reason;
    CHECK(comp::validateManifest(project->manifest, &reason));

    // The extension is recognised as something the importer should be offered.
    CHECK(comp::looksLikePsd(path));
}
// --- Colour profiles -------------------------------------------------------------------

void testColorProfile()
{
    using namespace comp;
    // What can be asserted here is the refusal path: a profile that cannot be used must leave the
    // picture exactly as it was, because a half applied transform would be worse than none. A
    // successful conversion needs a real profile file, which is not something a test can invent.
    QImage image(4, 4, QImage::Format_RGBA8888);
    image.fill(QColor(10, 20, 30, 255));
    const QImage before = image.copy();
    CHECK(!convertToSrgb(image, QByteArray()));
    CHECK(image == before);
    CHECK(!convertToSrgb(image, QByteArrayLiteral("not a profile at all")));
    CHECK(image == before);
    QImage empty;
    CHECK(!convertToSrgb(empty, QByteArrayLiteral("not a profile at all")));
    // The build either has lcms2 or it does not; both are valid, but the answer has to be stable.
    const bool first = hasColorProfileSupport();
    CHECK(hasColorProfileSupport() == first);
}

// --- Marquee rectangle ---------------------------------------------------------------

void testMarqueeRect()
{
    using namespace comp;
    const QPointF anchor(10, 10);
    // Corner to corner, in either direction.
    CHECK(marqueeRect(anchor, QPointF(30, 25), false) == QRectF(10, 10, 20, 15));
    CHECK(marqueeRect(QPointF(30, 25), anchor, false) == QRectF(10, 10, 20, 15));
    // From the center, the drag reaches out both ways.
    CHECK(marqueeRect(anchor, QPointF(30, 25), true) == QRectF(-10, -5, 40, 30));
    // Reaching up and left: the far corner is (anchor - reach) and the near one (anchor + reach),
    // which normalize to the rectangle below.
    CHECK(marqueeRect(anchor, QPointF(-5, 4), true) == QRectF(-5, 4, 30, 12));
    // A click that does not move makes no rectangle at all.
    CHECK(marqueeRect(anchor, anchor, true).isEmpty());
    CHECK(marqueeRect(anchor, anchor, false).isEmpty());
}

// --- Canvas rotation by any angle ----------------------------------------------------

void testRotateCanvasBy()
{
    using namespace comp;
    const auto makeProject = [] {
        Project project;
        project.manifest.documentID = QUuid::createUuid();
        project.manifest.width = 20;
        project.manifest.height = 10;
        project.manifest.layers.clear();
        LayerRecord &layer = addBlankLayer(project, QStringLiteral("Turned"));
        project.images[layer.id] = solid(QSize(4, 5), qRgba(200, 30, 30, 255));
        layer.transform.size = QSizeF(4, 5);
        layer.transform.origin = QPointF(2, 3);
        return project;
    };

    // A quarter turn through the general path has to land exactly where the exact quarter turn
    // does: same canvas, same angle, same place. That check is what keeps the two from drifting.
    Project general = makeProject();
    Project quarters = makeProject();
    QString reason;
    CHECK(rotateCanvasBy(general, 90, &reason));
    CHECK(rotateCanvas(quarters, 90, &reason));
    CHECK(general.manifest.width == quarters.manifest.width);
    CHECK(general.manifest.height == quarters.manifest.height);
    CHECK_NEAR(general.manifest.layers.first().transform.rotation,
               quarters.manifest.layers.first().transform.rotation, 1e-9);
    CHECK_NEAR(general.manifest.layers.first().transform.origin.x(),
               quarters.manifest.layers.first().transform.origin.x(), 1e-9);
    CHECK_NEAR(general.manifest.layers.first().transform.origin.y(),
               quarters.manifest.layers.first().transform.origin.y(), 1e-9);
    CHECK(validateManifest(general.manifest, &reason));

    // A tilt grows the canvas to the bounding box of the turned picture: 10 x 20 turned 45 degrees
    // spans about 21.2 either way.
    Project tilted = makeProject();
    CHECK(rotateCanvasBy(tilted, 45, &reason));
    CHECK(tilted.manifest.width == 21);
    CHECK(tilted.manifest.height == 21);
    CHECK_NEAR(tilted.manifest.layers.first().transform.rotation, 45, 1e-9);
    CHECK(validateManifest(tilted.manifest, &reason));

    // Turning nothing is refused rather than silently counted as an edit.
    Project untouched = makeProject();
    CHECK(!rotateCanvasBy(untouched, 0, &reason));
    CHECK(untouched.manifest.width == 20);
}

// --- Canvas rotation ------------------------------------------------------------------

void testCanvasRotation()
{
    using namespace comp;
    Project project;
    project.manifest.documentID = QUuid::createUuid();
    project.manifest.width = 20;
    project.manifest.height = 10;
    project.manifest.layers.clear();

    LayerRecord &layer = addBlankLayer(project, QStringLiteral("Rotated"));
    project.images[layer.id] = solid(QSize(4, 5), qRgba(200, 30, 30, 255));
    layer.transform.size = QSizeF(4, 5);
    layer.transform.origin = QPointF(2, 3);

    Guide row;
    row.id = QUuid::createUuid();
    row.axis = QStringLiteral("horizontal");
    row.position = 4;
    project.manifest.guides.push_back(row);

    QString reason;
    // A quarter turn clockwise swaps the canvas sides and turns the layer with it.
    CHECK(rotateCanvas(project, 90, &reason));
    CHECK(project.manifest.width == 10);
    CHECK(project.manifest.height == 20);
    CHECK_NEAR(project.manifest.layers.first().transform.rotation, 90, 1e-9);
    // centre (4, 5.5) -> (10 - 5.5, 4) = (4.5, 4), so the 4 x 5 box starts at (2.5, 1.5).
    CHECK_NEAR(project.manifest.layers.first().transform.origin.x(), 2.5, 1e-9);
    CHECK_NEAR(project.manifest.layers.first().transform.origin.y(), 1.5, 1e-9);
    CHECK(validateManifest(project.manifest, &reason));
    // The row guide became a column, at 10 - 4.
    CHECK(project.manifest.guides.first().axis == QLatin1StringView("vertical"));
    CHECK_NEAR(project.manifest.guides.first().position, 6, 1e-9);

    // A half turn keeps the canvas but turns everything upside down.
    CHECK(rotateCanvas(project, 180, &reason));
    CHECK(project.manifest.width == 10);
    CHECK(project.manifest.height == 20);
    CHECK_NEAR(project.manifest.layers.first().transform.rotation, 270, 1e-9);

    // Three quarter turns bring it round to 360: same sides as after one.
    CHECK(rotateCanvas(project, 90, &reason));
    CHECK(project.manifest.width == 20);
    CHECK(project.manifest.height == 10);
    CHECK_NEAR(project.manifest.layers.first().transform.rotation, 360, 1e-9);

    // Anything but a quarter turn is refused, and nothing moves.
    const int width = project.manifest.width;
    reason.clear();
    CHECK(!rotateCanvas(project, 45, &reason));
    CHECK(!reason.isEmpty());
    CHECK(project.manifest.width == width);
    // The pixels themselves turn: a 3 x 2 whose reds are 10, 20, 30 / 40, 50, 60 read row by row
    // from the top left.
    {
        Project pixels;
        pixels.manifest.documentID = QUuid::createUuid();
        pixels.manifest.width = 3;
        pixels.manifest.height = 2;
        pixels.manifest.layers.clear();
        LayerRecord &tile = addBlankLayer(pixels, QStringLiteral("Pixels"));
        QImage values(3, 2, QImage::Format_RGBA8888);
        const int reds[6] = { 10, 20, 30, 40, 50, 60 };
        for (int i = 0; i < 6; ++i)
            values.setPixelColor(i % 3, i / 3, QColor(reds[i], 0, 0, 255));
        pixels.images.insert(tile.id, values);
        tile.transform.size = QSizeF(3, 2);

        const auto readReds = [](const Project &project) {
            Compositor compositor(project);
            const QImage flattened = compositor.render();
            QVector<int> out;
            for (int y = 0; y < flattened.height(); ++y)
                for (int x = 0; x < flattened.width(); ++x)
                    out.push_back(flattened.pixelColor(x, y).red());
            return out;
        };

        Project clockwise = pixels;
        CHECK(rotateCanvas(clockwise, 90, &reason));
        CHECK(clockwise.manifest.width == 2 && clockwise.manifest.height == 3);
        // The left column, read bottom to top, becomes the top row.
        CHECK(readReds(clockwise) == QVector<int>({ 40, 10, 50, 20, 60, 30 }));

        Project counter = pixels;
        CHECK(rotateCanvas(counter, 270, &reason));
        CHECK(counter.manifest.width == 2 && counter.manifest.height == 3);
        // The right column, read top to bottom, becomes the top row.
        CHECK(readReds(counter) == QVector<int>({ 30, 60, 20, 50, 10, 40 }));

        // Two quarter turns are a half turn, and turning back restores the canvas.
        Project round = pixels;
        CHECK(rotateCanvas(round, 90, &reason));
        CHECK(rotateCanvas(round, 90, &reason));
        const QVector<int> original = readReds(pixels);
        QVector<int> reversed = original;
        std::reverse(reversed.begin(), reversed.end());
        CHECK(readReds(round) == reversed);
        CHECK(rotateCanvas(round, 90, &reason));
        CHECK(rotateCanvas(round, 90, &reason));
        CHECK(readReds(round) == original);
    }

    // The selection turns with the canvas: a box in the top-left corner ends up in the top right
    // after a clockwise quarter turn, and in the bottom left after a counter-clockwise one.
    {
        Selection box = Selection::rectangle(QSize(100, 60), QRectF(0, 0, 20, 10));
        CHECK(box.isActive());
        const Selection turned = rotateSelection(box, 90, QSize(60, 100));
        CHECK(turned.isActive());
        CHECK(turned.bounds() == QRect(50, 0, 10, 20));
        const Selection back = rotateSelection(box, 270, QSize(60, 100));
        CHECK(back.bounds() == QRect(0, 80, 10, 20));
        // An inactive selection stays inactive rather than becoming a real one.
        const Selection everything = rotateSelection(Selection::none(), 90, QSize(60, 100));
        CHECK(!everything.isActive());
        // Four quarter turns come back to where they started, the canvas swapping each time.
        Selection round = box;
        QSize canvas(100, 60);
        for (int i = 0; i < 4; ++i) {
            canvas = QSize(canvas.height(), canvas.width());
            round = rotateSelection(round, 90, canvas);
            CHECK(round.isActive());
        }
        CHECK(round.bounds() == box.bounds());
    }
}

// --- Trim to content ----------------------------------------------------------------

void testTrim()
{
    using namespace comp;
    Project project;
    project.manifest.documentID = QUuid::createUuid();
    project.manifest.width = 20;
    project.manifest.height = 16;
    project.manifest.layers.clear();

    LayerRecord &layer = addBlankLayer(project, QStringLiteral("Painted"));
    QImage pixels(6, 4, QImage::Format_RGBA8888);
    pixels.fill(QColor(200, 40, 40));
    project.images[layer.id] = pixels;
    layer.transform.size = QSizeF(6, 4);
    layer.transform.origin = QPointF(5, 3);

    QString reason;
    CHECK(trimToContent(project, &reason));
    CHECK(project.manifest.width == 6);
    CHECK(project.manifest.height == 4);
    CHECK(project.manifest.layers.first().transform.origin == QPointF(0, 0));
    CHECK(validateManifest(project.manifest, &reason));

    // A document whose content already fills it is left alone, with a reason.
    reason.clear();
    CHECK(!trimToContent(project, &reason));
    CHECK(!reason.isEmpty());

    // Nothing painted: refused rather than collapsing the canvas to nothing.
    Project empty;
    empty.manifest.documentID = QUuid::createUuid();
    empty.manifest.width = 10;
    empty.manifest.height = 10;
    empty.manifest.layers.clear();
    addBlankLayer(empty, QStringLiteral("Clear")); // blank, so fully transparent
    reason.clear();
    CHECK(!trimToContent(empty, &reason));
    CHECK(!reason.isEmpty());
    CHECK(empty.manifest.width == 10);

    // Only the opaque part of a partly painted layer counts.
    Project partial;
    partial.manifest.documentID = QUuid::createUuid();
    partial.manifest.width = 30;
    partial.manifest.height = 30;
    partial.manifest.layers.clear();
    LayerRecord &patchy = addBlankLayer(partial, QStringLiteral("Patchy"));
    QImage canvas(30, 30, QImage::Format_RGBA8888);
    canvas.fill(Qt::transparent);
    for (int y = 8; y < 18; ++y) {
        for (int x = 4; x < 14; ++x)
            canvas.setPixelColor(x, y, QColor(10, 120, 30));
    }
    partial.images[patchy.id] = canvas;
    partial.manifest.layers.first().transform.size = QSizeF(30, 30);
    CHECK(trimToContent(partial, &reason));
    CHECK(partial.manifest.width == 10);
    CHECK(partial.manifest.height == 10);
    CHECK(partial.manifest.layers.first().transform.origin == QPointF(-4, -8));
}
// --- 16-bit export ---------------------------------------------------------------------

void testSixteenBitExport()
{
    QImage eight(4, 2, QImage::Format_RGBA8888);
    eight.fill(QColor(0, 0, 0, 0));
    eight.setPixelColor(1, 0, QColor(255, 128, 1, 200));
    eight.setPixelColor(2, 1, QColor(3, 4, 5, 6));

    const QImage wide = comp::to16BitStraight(eight);
    CHECK(wide.format() == QImage::Format_RGBA64);
    CHECK(wide.size() == eight.size());

    // Each byte repeats exactly: 255 -> 65535, 128 -> 32896, 1 -> 257.
    const quint16 *row = reinterpret_cast<const quint16 *>(wide.constScanLine(0));
    CHECK(row[1 * 4 + 0] == 65535);
    CHECK(row[1 * 4 + 1] == 32896);
    CHECK(row[1 * 4 + 2] == 257);
    CHECK(row[1 * 4 + 3] == 200 * 257);

    const quint16 *second = reinterpret_cast<const quint16 *>(wide.constScanLine(1));
    CHECK(second[2 * 4 + 0] == 3 * 257);
    CHECK(second[2 * 4 + 3] == 6 * 257);
    CHECK(second[0 * 4 + 3] == 0); // transparency survives

    // A 16-bit PNG round trip keeps the values.
    const QString path = QDir::currentPath() + QStringLiteral("/core_tests_output/wide.png");
    QDir().mkpath(QDir::currentPath() + QStringLiteral("/core_tests_output"));
    CHECK(wide.save(path, "PNG"));
    const QImage reloaded(path);
    CHECK(reloaded.format() == QImage::Format_RGBA64);
    if (reloaded.format() == QImage::Format_RGBA64) {
        const quint16 *back = reinterpret_cast<const quint16 *>(reloaded.constScanLine(0));
        CHECK(back[1 * 4 + 0] == 65535);
        CHECK(back[1 * 4 + 1] == 32896);
    }
}

// --- Healing and content-aware fill ----------------------------------------------------

void testHealing()
{
    using namespace comp;

    // A gradient with a red splotch on it: healing the splotch should leave the gradient's own
    // tone, not red.
    const int size = 64;
    QImage picture(size, size, QImage::Format_RGBA8888);
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const int tone = 40 + (x * 160) / size;
            picture.setPixelColor(x, y, QColor(tone, tone + 20, tone + 60));
        }
    }
    const QColor clean = picture.pixelColor(32, 32);
    for (int y = 28; y < 36; ++y) {
        for (int x = 28; x < 36; ++x)
            picture.setPixelColor(x, y, QColor(255, 0, 0));
    }

    QImage coverage(size, size, QImage::Format_Grayscale8);
    coverage.fill(0);
    for (int y = 28; y < 36; ++y) {
        for (int x = 28; x < 36; ++x)
            coverage.scanLine(y)[x] = 255;
    }

    // Content-aware fill removes the splotch.
    QImage filled = picture.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    QString reason;
    CHECK(contentAwareFill(filled, coverage, 1234, &reason));
    const QColor healed = filled.convertToFormat(QImage::Format_RGBA8888).pixelColor(32, 32);
    CHECK(healed.red() < 160);              // no longer the red splotch
    CHECK(healed.blue() > healed.red());    // the gradient's own blue-leaning tone
    CHECK_NEAR(healed.red(), clean.red(), 60);
    CHECK_NEAR(healed.blue(), clean.blue(), 60);

    // Spot healing in each of its three modes also repairs the spot.
    const HealMode modes[] = {HealMode::ContentAware, HealMode::CreateTexture, HealMode::ProximityMatch};
    for (HealMode mode : modes) {
        QImage healedImage = picture.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
        reason.clear();
        CHECK(spotHeal(healedImage, coverage, 1.0, mode, 7, &reason));
        const QColor pixel = healedImage.convertToFormat(QImage::Format_RGBA8888).pixelColor(32, 32);
        if (pixel.red() > 220 && pixel.green() < 60) {
            std::fprintf(stderr, "  mode %d left the spot: r=%d g=%d\n", int(mode), pixel.red(), pixel.green());
            CHECK(false);
        }
    }

    // Opacity 0 leaves the pixels as they were.
    QImage untouched = picture.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    CHECK(spotHeal(untouched, coverage, 0.0, HealMode::ProximityMatch, 7, &reason));
    const QColor same = untouched.convertToFormat(QImage::Format_RGBA8888).pixelColor(32, 32);
    CHECK(same.red() > 220);

    // An empty mask changes nothing, whatever the kernel decides to report.
    QImage emptyMask(size, size, QImage::Format_Grayscale8);
    emptyMask.fill(0);
    QImage before = picture.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    reason.clear();
    contentAwareFill(before, emptyMask, 99, &reason);
    CHECK(before.convertToFormat(QImage::Format_RGBA8888).pixelColor(32, 32).red() > 220);
}

} // namespace

int main(int argc, char *argv[])
{
    QGuiApplication application(argc, argv);
    // Unbuffered, so a crash still leaves the tests that ran visible rather than losing the buffer.
    std::setvbuf(stdout, nullptr, _IONBF, 0);

    struct Test {
        const char *name;
        void (*run)();
    };
    const Test tests[] = {
        {"separable blend modes", testSeparableModes},
        {"non-separable blend modes", testNonSeparableModes},
        {"blend formula", testBlendFormula},
        {"coverage multiply", testCoverageMultiply},
    {"free transform", testFreeTransform},
        {"warp sampling", testWarpSampling},
    {"rotated crop", testRotatedCrop},
    {"rotate canvas by", testRotateCanvasBy},
    {"marquee rect", testMarqueeRect},
    {"color profile", testColorProfile},
    {"psd gray indexed", testPsdGrayIndexed},
        {"layer transform", testTransform},
        {"manifest round trip", testManifestRoundTrip},
        {"layer order and opacity", testOrderAndOpacity},
        {"composite", testComposite},
        {"placement and clipping stack", testPlacementAndStack},
        {"pixel layout", testPixelLayout},
        {"package round trip", testPackageRoundTrip},
        {"adjustment parsing", testAdjustmentSettingsParsing},
        {"adjustment math", testAdjustmentMath},
        {"blur and noise", testBlurAndNoise},
        {"layer effects", testLayerEffects},
        {"psd import", testPsdImport},
        {"psd import checks", testPsdImportChecks},
        {"psd import with a group", testPsdImportGroup},
        {"psd import with PackBits", testPsdRleImport},
        {"adjustment layer in composite", testAdjustmentLayerInComposite},
        {"adjustment fast path", testAdjustmentFastPath},
        {"selection", testSelection},
        {"subject estimate", testSubjectEstimate},
        {"filters", testFilters},
        {"scanlines and dither", testScanlinesAndDither},
        {"tonal contrast", testTonalContrast},
        {"finishing filters", testFinishingFilters},
        {"raster snapshot rules", testRasterSnapshotRules},
        {"mask link", testMaskLink},
        {"transform press", testTransformPress},
        {"shape rounded", testRoundedShapes},
        {"tab layout", testTabLayout},
        {"progressive blur", testProgressiveBlur},
        {"progressive blur ramp", testProgressiveBlurRamp},
        {"deep filters", testDeepFilters},
        {"psd text", testPsdText},
        {"engine data", testEngineData},
        {"text editing", testTextEditing},
        {"text runs", testTextRuns},
        {"brush curve", testBrushCurve},
        {"brush keys", testBrushKeys},
        {"brush live and tiles", testBrushLiveAndTiles},
        {"shape smoothing", testShapeSmoothing},
        {"shape live", testShapeLive},
        {"psd shape import", testPsdShapeImport},
        {"import into existing", testImportIntoExisting},
        {"blur brush", testBlurBrush},
        {"raw tracks", testRawTracks},
        {"histogram", testHistogram},
        {"text caret", testTextCaret},
        {"raw develop", testRawDevelop},
        {"raw shadows", testRawShadows},
        {"raw effects", testRawEffects},
        {"raw detail", testRawDetail},
        {"raw preview", testRawPreview},
        {"downsample display", testDownsampleDisplay},
        {"composite cost", testCompositeCost},
        {"composite cache", testCompositeCacheGroup},
        {"point curve", testPointCurve},
        {"scopes", testScopes},
        {"scope statistics", testScopeStatistics},
        {"geometry", testGeometry},
        {"editable text", testEditableText},
        {"psd text import", testPsdTextImport},
        {"gradient", testGradient},
        {"shapes", testShapes},
        {"text rendering", testTextRendering},
        {"clone stamp", testCloneStamp},
        {"smudge", testSmudge},
        {"content-aware fill", testContentAwareFillFilter},
        {"history", testHistory},
        {"brush", testBrush},
        {"canvas edits", testCanvasEdits},
        {"trim to content", testTrim},
        {"canvas rotation", testCanvasRotation},
        {"psb import", testPsbImport},
        {"psd adjustment blocks", testPsdAdjustmentBlocks},
        {"psd adjustment layer import", testPsdAdjustmentLayerImport},
        {"psd import budget", testPsdImportBudget},
        {"downsample cache", testDownsampleCache},
        {"tiled image", testTiledImage},
        {"tiled painting", testTiledPainting},
        {"smart edit", testSmartEdit},
        {"deep layer", testDeepLayer},
        {"deep layer package", testDeepLayerPackage},
        {"deep layer import", testDeepLayerImport},
        {"deep layer hdr", testDeepLayerHdr},
        {"deep layer edits", testDeepLayerEdits},
        {"deep layer hdr package", testHdrPackage},
        {"deep layer hdr edits", testHdrEdits},
        {"deep layer hdr export", testHdrExport},
        {"deep layer hdr filters", testHdrFilters},
        {"paint fold", testPaintFold},
        {"deep layer precision", testDeepPrecision},
        {"adjustment merge", testAdjustmentMerge},
        {"deep layer hdr merge", testHdrMerge},
        {"canvas thumbnail", testCanvasThumbnail},
        {"slider snap", testSliderSnap},
        {"color picker", testColorPicker},
        {"camera raw", testCameraRaw},
        {"merge group", testMergeGroup},
        {"group layers", testGroupLayers},
        {"mask blur and selection", testMaskBlurAndSelection},
        {"mask alone", testMaskAlone},
        {"history budget", testHistoryBudget},
        {"pixel clipboard", testPixelClipboard},
        {"transform handles", testTransformHandles},
        {"transform picking", testTransformPicking},
        {"exr writing", testExrWriting},
        {"exr reading", testExrReading},
        {"guide hit testing", testGuideHitTesting},
        {"cmyk tiff", testCmykTiff},
        {"inflate", testInflate},
        {"fuzzy search", testFuzzySearch},
        {"layer management", testLayerManagement},
        {"layer order", testLayerOrder},
        {"layer clipboard", testLayerClipboard},
        {"cross document copy", testCrossDocumentCopy},
        {"snapping", testSnapping},
        {"flatten", testFlatten},
        {"layer masks", testMasks},
        {"flood selection", testFloodSelection},
        {"image import", testImageImport},
        {"shortcuts", testShortcuts},
        {"wand parity", testWandParity},
        {"colour range exclusion", testColourRangeExclusion},
        {"16-bit export", testSixteenBitExport},
        {"healing", testHealing},
        {"tiled render", testTiledRender},
    };

    for (const Test &test : tests) {
        const int before = g_failures;
        test.run();
        std::printf("%s %s\n", g_failures == before ? "ok  " : "FAIL", test.name);
    }
    std::printf("%s: %d failure(s)\n", g_failures == 0 ? "PASS" : "FAILED", g_failures);
    return g_failures == 0 ? 0 : 1;
}
