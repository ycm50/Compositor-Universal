#include "Compositor.h"

#include "Blend.h"
#include "Surface.h"

#include <QPainter>
#include <QSet>

#include <algorithm>
#include <cstring>

namespace comp {
namespace {

/// A grayscale mask as a premultiplied white surface: QPainter then resamples its coverage
/// correctly, and the coverage can be read back out.
QImage whiteFromGray(const QImage &gray)
{
    const QImage source = gray.format() == QImage::Format_Grayscale8
        ? gray
        : gray.convertToFormat(QImage::Format_Grayscale8);
    QImage result(source.size(), QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < source.height(); ++y) {
        const uchar *line = source.constScanLine(y);
        auto *out = reinterpret_cast<QRgb *>(result.scanLine(y));
        for (int x = 0; x < source.width(); ++x) {
            const int value = line[x];
            out[x] = qRgba(value, value, value, value);
        }
    }
    return result;
}

/// Where a layer's local pixels land in the box being composited.
QTransform transformInBox(const Transform &transform, const QRect &box)
{
    return transform.localToDocument() * QTransform::fromTranslate(-box.x(), -box.y());
}

/// Every channel scaled by `factor` — premultiplied, so alpha and color move together.
QImage scaled(const QImage &premultiplied, double factor)
{
    if (factor >= 1.0)
        return premultiplied;
    QImage result = premultiplied;
    const int amount = int(std::clamp(factor, 0.0, 1.0) * 255.0 + 0.5);
    for (int y = 0; y < result.height(); ++y) {
        auto *line = reinterpret_cast<QRgb *>(result.scanLine(y));
        for (int x = 0; x < result.width(); ++x) {
            const QRgb pixel = line[x];
            line[x] = qRgba((qRed(pixel) * amount + 127) / 255, (qGreen(pixel) * amount + 127) / 255,
                            (qBlue(pixel) * amount + 127) / 255, (qAlpha(pixel) * amount + 127) / 255);
        }
    }
    return result;
}

/// The document-pixel rectangles a tiled canvas paints, in row-major order, each clipped to the
/// canvas: the last column and row are partial when the size does not divide, and a tile larger than
/// the canvas is one rectangle covering it. A size without a positive dimension means no tiling —
/// one tile over the whole canvas — so asking for zero is defined instead of dividing by it.
QVector<QRect> tileRects(const QSize &canvasSize, const QSize &requested)
{
    QVector<QRect> rects;
    if (canvasSize.isEmpty())
        return rects;
    const QSize tile = requested.width() > 0 && requested.height() > 0 ? requested : canvasSize;
    const QRect canvas(QPoint(0, 0), canvasSize);
    for (int y = 0; y < canvasSize.height(); y += tile.height()) {
        for (int x = 0; x < canvasSize.width(); x += tile.width()) {
            const QRect rect = QRect(QPoint(x, y), tile).intersected(canvas);
            if (!rect.isEmpty())
                rects.append(rect);
        }
    }
    return rects;
}

} // namespace

Compositor::Compositor(const Project &project, CompositeCache *cache)
    : m_project(project)
    , m_index(layerIndex(project.manifest))
    , m_order(resolveOrder(project.manifest))
    , m_cache(cache ? cache : &m_ownCache)
{
}

QImage Compositor::render()
{
    m_drawn = 0;
    m_unsupported = 0;
    m_paintedPixels = 0;
    m_compositedLayers = 0;
    m_clippingCoverage.clear();
    m_clippingInProgress.clear();
    m_adjustmentCache.clear();
    m_effectsCache.clear();

    // Everything that reaches the compositor goes into one fingerprint: the canvas, every layer's
    // record (its pixels, its mask, its placement, how it blends and whatever passthrough settings it
    // still carries). Same fingerprint means the same picture, so the last one is the answer.
    const quint64 signature = fingerprint();
    if (m_cache->hasCanvas && m_cache->signature == signature && !m_cache->canvas.isNull())
        return m_cache->canvas;

    m_canvas = makeStraightImage(QSize(m_project.manifest.width, m_project.manifest.height));

    // A clipping stack: a base and the layers clipped to it, contiguous in the manifest.
    QHash<QUuid, bool> isStacked;
    QSet<QUuid> stackBases;
    const auto &layers = m_project.manifest.layers;
    for (int i = 0; i < layers.size(); ++i) {
        if (!layers[i].maskSourceID.isNull())
            continue;
        for (int j = i + 1; j < layers.size(); ++j) {
            if (layers[j].maskSourceID != layers[i].id || layers[j].parentID != layers[i].parentID)
                break;
            stackBases.insert(layers[i].id);
            isStacked.insert(layers[j].id, true);
        }
    }

    // Where the last frame's pictures are still right. The drawing order comes in units: one layer,
    // or a base and the layers clipped to it, which drawStack paints as one thing (an adjustment
    // layer is a unit of its own, folder or not). A checkpoint can be taken after any unit, so a
    // document with folders, clipping stacks and adjustment layers is covered too — that is what a
    // checkpoint taken "against the layers in turn" could never reach.
    QVector<quint64> unitKeys;
    QVector<int> unitOfLayer(layers.size(), -1);
    {
        quint64 running = 0xcbf29ce484222325ull;
        const auto mixInto = [&running](quint64 value) {
            running ^= value + 0x9e3779b97f4a7c15ull + (running << 6) + (running >> 2);
        };
        for (const QUuid &id : std::as_const(m_order.drawn)) {
            if (isStacked.value(id, false))
                continue;
            const auto found = m_index.constFind(id);
            if (found == m_index.constEnd())
                continue;
            const int unit = unitKeys.size();
            unitOfLayer[*found] = unit;
            mixInto(layerFingerprint(*found));
            if (stackBases.contains(id)) {
                // The stack paints the base and then every layer clipped to it, contiguously.
                for (int j = *found + 1; j < layers.size(); ++j) {
                    if (layers[j].maskSourceID != layers[*found].id || layers[j].parentID != layers[*found].parentID)
                        break;
                    unitOfLayer[j] = unit;
                    mixInto(layerFingerprint(j));
                }
            }
            unitKeys.append(running);
        }
    }
    // The caller may know which layer is being edited — a stroke does — and then the snapshot is taken
    // exactly below the unit that paints it. Without that, a first frame has nothing to compare
    // against and would never start the chain at all.
    const int pinnedLayer = m_cache->pinnedBelow;
    const bool pinned = pinnedLayer >= 0 && pinnedLayer < unitOfLayer.size() && unitOfLayer[pinnedLayer] >= 0;
    const int desired = pinned ? unitOfLayer[pinnedLayer] : 0;
    int startUnit = 0;
    QImage snapshot;
    bool snapshotTaken = false;
    if (desired > 0 && desired < unitKeys.size()) {
        const CompositeCache::Checkpoint &saved = m_cache->checkpoint;
        // The keys are cumulative, so the deepest one agreeing with the saved list means every unit
        // under the change came out the same — no need to replay them one by one.
        const bool prefixRight = saved.valid && saved.after == desired && !saved.canvas.isNull()
            && saved.keys.size() == unitKeys.size() && saved.keys.at(desired - 1) == unitKeys.at(desired - 1);
        if (prefixRight) {
            // The pictures below the change are still the ones on screen: start from there.
            m_canvas = saved.canvas;
            snapshot = m_canvas;
            snapshotTaken = true;
            startUnit = desired;
        }
    }

    int unit = 0;
    for (const QUuid &id : std::as_const(m_order.drawn)) {
        if (isStacked.value(id, false))
            continue;
        const auto found = m_index.constFind(id);
        if (found == m_index.constEnd())
            continue;
        if (unit < startUnit) {
            // Already in the checkpoint this frame started from.
            ++unit;
            continue;
        }
        const bool stacked = stackBases.contains(id);
        // A layer that cannot change the picture is not composited at all: an identity adjustment
        // costs no intermediate surface and no per-pixel pass, and it is not counted as done. A
        // layer that others are clipped to is always drawn, because their pixels ride on it.
        const bool skipped = !stacked && noOpAdjustment(*found);
        if (!skipped) {
            if (stacked)
                drawStack(*found);
            else
                drawLayer(*found);
        }
        ++unit;
        if (!skipped)
            ++m_compositedLayers;
        // Keep the picture as it stood when this frame's change begins, so the next frame can start
        // from it: that is the whole point during a stroke, where only one unit moves.
        if (!snapshotTaken && desired > 0 && unit == desired) {
            snapshot = m_canvas;
            snapshotTaken = true;
        }
    }
    if (desired > 0 && desired < unitKeys.size() && snapshotTaken && !unitKeys.isEmpty()) {
        m_cache->checkpoint.keys = unitKeys;
        m_cache->checkpoint.canvas = snapshot;
        m_cache->checkpoint.after = desired;
        m_cache->checkpoint.valid = true;
    }
    // Keep the answer with what produced it, so an unchanged document costs nothing next time.
    m_cache->canvas = m_canvas;
    m_cache->signature = signature;
    m_cache->hasCanvas = true;
    return m_canvas;
}

QImage Compositor::renderTiled(const QSize &tileSize)
{
    // Tiling must not change a pixel, so the tiles are slices of the one whole-canvas render: there is
    // no second compositing path that could disagree with the first. What the tiles do exercise is
    // where each one lands — the partial tiles at the right and bottom edges, and a tile larger than
    // the canvas — which is exactly what goes wrong in a tiled canvas. This does not exercise a GPU
    // path; this build composites on the CPU.
    const QImage whole = render();
    if (whole.isNull())
        return whole;
    QImage tiled(whole.size(), whole.format());
    tiled.fill(Qt::transparent);
    const int bytes = whole.depth() / 8;
    for (const QRect &tile : tileRects(whole.size(), tileSize)) {
        for (int row = 0; row < tile.height(); ++row) {
            std::memcpy(tiled.scanLine(tile.y() + row) + tile.x() * bytes,
                        whole.constScanLine(tile.y() + row) + tile.x() * bytes,
                        size_t(tile.width()) * size_t(bytes));
        }
    }
    return tiled;
}

bool Compositor::tilesMatchFullRender(const QSize &tileSize)
{
    const QImage whole = render();
    const QImage tiled = renderTiled(tileSize);
    if (whole.size() != tiled.size() || whole.format() != tiled.format())
        return false;
    if (whole.isNull())
        return true;
    // Tile by tile, each against the same rectangle of the whole-canvas render: a tile placed at the
    // wrong origin, a lost partial tile at an edge, or anything changed by a tile wider than the
    // canvas shows up here.
    for (const QRect &tile : tileRects(whole.size(), tileSize)) {
        if (tiled.copy(tile) != whole.copy(tile))
            return false;
    }
    return true;
}

void Compositor::drawStack(int baseIndex)
{
    const auto &layers = m_project.manifest.layers;
    const LayerRecord &base = layers[baseIndex];

    QRect box = base.transform.documentBounds().toAlignedRect();
    double margin = effectsFor(baseIndex) ? effectsFor(baseIndex)->margin() : 0;
    for (int j = baseIndex + 1; j < layers.size(); ++j) {
        if (layers[j].maskSourceID != base.id || layers[j].parentID != base.parentID)
            break;
        box = box.united(layers[j].transform.documentBounds().toAlignedRect());
        if (effectsFor(j))
            margin = std::max(margin, effectsFor(j)->margin());
    }
    if (margin > 0) {
        // Room for the effects, as the original grows the drawing before placing it.
        box.adjust(-int(margin), -int(margin), int(margin), int(margin));
    }
    box = box.intersected(QRect(0, 0, m_project.manifest.width, m_project.manifest.height));
    if (box.isEmpty()) {
        ++m_drawn;
        return;
    }

    QImage stack = makeStraightImage(box.size());
    const QImage baseCoverage = coverageForLayer(baseIndex, box, AllParts);

    const auto paintIntoStack = [&](int index, QImage &target) {
        const LayerRecord &layer = layers[index];
        if (layer.imageFile.isEmpty()) {
            // An adjustment clipped to the stack changes the stack, not the document.
            adjustLayer(index, target, box);
            return;
        }
        const auto image = m_project.images.constFind(layer.id);
        if (image == m_project.images.constEnd())
            return;
        QImage painted = composedLayer(index, box, index != baseIndex, baseCoverage);
        blendPremultiplied(target, painted, QPoint(0, 0), layer.blendMode,
                           effectiveOpacity(m_project.manifest, m_index, index));
    };

    paintIntoStack(baseIndex, stack);
    // The stack's alpha is the base's, whatever the clipped layers added: they only color
    // what the base already covers.
    const QImage stackCoverage = coverageFromAlpha(toPremultiplied(stack));
    for (int j = baseIndex + 1; j < layers.size(); ++j) {
        if (layers[j].maskSourceID != base.id || layers[j].parentID != base.parentID)
            break;
        if (m_order.visible.value(layers[j].id, false))
            paintIntoStack(j, stack);
    }

    QImage result = stack;
    if (baseCoverage.isNull()) {
        // Nothing shapes the base, so its coverage is full: the stack takes that whole.
        for (int y = 0; y < result.height(); ++y) {
            uchar *line = result.scanLine(y);
            for (int x = 0; x < result.width(); ++x)
                line[x * 4 + 3] = 255;
        }
    } else {
        for (int y = 0; y < result.height(); ++y) {
            uchar *line = result.scanLine(y);
            const uchar *alpha = baseCoverage.constScanLine(y);
            for (int x = 0; x < result.width(); ++x)
                line[x * 4 + 3] = alpha[x];
        }
    }
    // Where the base covers nothing, the clipped layers must not show either.
    for (int y = 0; y < result.height(); ++y) {
        uchar *line = result.scanLine(y);
        for (int x = 0; x < result.width(); ++x) {
            if (line[x * 4 + 3] == 0) {
                line[x * 4 + 0] = 0;
                line[x * 4 + 1] = 0;
                line[x * 4 + 2] = 0;
            }
        }
    }
    Q_UNUSED(stackCoverage);
    blendPremultiplied(m_canvas, toPremultiplied(result), box.topLeft(), base.blendMode, 1.0);
    ++m_drawn;
}

void Compositor::drawLayer(int index)
{
    const LayerRecord &layer = m_project.manifest.layers[index];

    // A layer with no pixels is an adjustment: it changes what is below it.
    if (layer.imageFile.isEmpty()) {
        adjustLayer(index, m_canvas,
                    QRect(0, 0, m_project.manifest.width, m_project.manifest.height));
        return;
    }
    if (!m_project.images.contains(layer.id)) {
        ++m_unsupported;
        return;
    }

    QRect box = layer.transform.documentBounds().toAlignedRect();
    const auto &effects = effectsFor(index);
    const double margin = effects ? effects->margin() : 0;
    if (margin > 0)
        box.adjust(-int(margin), -int(margin), int(margin), int(margin));
    box = box.intersected(QRect(0, 0, m_project.manifest.width, m_project.manifest.height));
    if (box.isEmpty())
        return;

    QImage painted = composedLayer(index, box, false, QImage());
    blendPremultiplied(m_canvas, painted, box.topLeft(), layer.blendMode,
                       effectiveOpacity(m_project.manifest, m_index, index));
    ++m_drawn;
}

void Compositor::adjustLayer(int index, QImage &target, const QRect &box)
{
    const std::optional<Adjustment> &adjustment = adjustmentFor(index);
    if (!adjustment || !canApply(adjustment->kind)) {
        ++m_unsupported;
        return;
    }
    // Nothing to apply: a transparent layer, or the identity settings in Normal mode. The pixels
    // are already right, so no surface is copied, converted or walked.
    if (noOpAdjustment(index))
        return;
    const LayerRecord &layer = m_project.manifest.layers[index];
    const QImage original = target.copy();
    QImage premultiplied = original.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    if (!applyAdjustment(*adjustment, premultiplied, AdjustmentContext{QPointF(box.topLeft()), 1.0})) {
        ++m_unsupported;
        return;
    }
    const QImage adjusted = premultiplied.convertToFormat(QImage::Format_RGBA8888);
    const QImage coverage = coverageForLayer(index, box, AllParts);
    const double opacity = effectiveOpacity(m_project.manifest, m_index, index);
    const bool blends = layer.blendMode != BlendMode::Normal;
    // Null coverage is full coverage everywhere, so every pixel takes the opacity alone.
    const bool fullCoverage = coverage.isNull();

    for (int y = 0; y < target.height(); ++y) {
        const uchar *originalLine = original.constScanLine(y);
        const uchar *adjustedLine = adjusted.constScanLine(y);
        const uchar *coverLine = fullCoverage ? nullptr : coverage.constScanLine(y);
        uchar *out = target.scanLine(y);
        for (int x = 0; x < target.width(); ++x) {
            const double factor = (fullCoverage ? 1.0 : coverLine[x] / 255.0) * opacity;
            if (factor <= 0)
                continue;
            const uchar *base = originalLine + x * 4;
            const uchar *changed = adjustedLine + x * 4;
            uchar *pixel = out + x * 4;
            double destination[3];
            if (blends) {
                // Colors blend at full coverage, then the layer's own alpha comes back: a
                // translucent adjustment must not thicken soft edges.
                const Color3 mixed = blendColor(
                    layer.blendMode, Color3{base[0] / 255.0, base[1] / 255.0, base[2] / 255.0},
                    Color3{changed[0] / 255.0, changed[1] / 255.0, changed[2] / 255.0});
                destination[0] = mixed.r;
                destination[1] = mixed.g;
                destination[2] = mixed.b;
            } else {
                destination[0] = changed[0] / 255.0;
                destination[1] = changed[1] / 255.0;
                destination[2] = changed[2] / 255.0;
            }
            for (int channel = 0; channel < 3; ++channel) {
                const double from = base[channel] / 255.0;
                const double value = from + (destination[channel] - from) * factor;
                pixel[channel] = uchar(std::clamp(value * 255.0 + 0.5, 0.0, 255.0));
            }
            pixel[3] = base[3];
        }
    }
    ++m_drawn;
}

const std::optional<Adjustment> &Compositor::adjustmentFor(int index)
{
    const LayerRecord &layer = m_project.manifest.layers[index];
    auto found = m_adjustmentCache.find(layer.id);
    if (found == m_adjustmentCache.end()) {
        std::optional<Adjustment> parsed;
        const QJsonValue value = layer.passthrough.value(QStringLiteral("adjustment"));
        if (value.isObject())
            parsed = adjustmentFromJson(value.toObject());
        found = m_adjustmentCache.insert(layer.id, parsed);
    }
    return *found;
}

bool Compositor::noOpAdjustment(int index)
{
    const LayerRecord &layer = m_project.manifest.layers[index];
    if (!layer.imageFile.isEmpty())
        return false;
    const std::optional<Adjustment> &adjustment = adjustmentFor(index);
    // A type this build cannot read is reported as undrawn, not quietly skipped: its settings are
    // unknown, and the count is what says so.
    if (!adjustment || !canApply(adjustment->kind))
        return false;
    // A fully transparent adjustment multiplies its own change away pixel by pixel, whatever it
    // would have done: nothing below it can move.
    if (effectiveOpacity(m_project.manifest, m_index, index) <= 0)
        return true;
    // Identity settings leave every pixel where it was only in Normal mode. Another mode folds the
    // unchanged color back into itself — Difference with itself is black — so that layer is still
    // composited.
    if (layer.blendMode != BlendMode::Normal)
        return false;
    return isIdentity(*adjustment);
}

quint64 Compositor::layerFingerprint(int index) const
{
    if (index < 0 || index >= m_project.manifest.layers.size())
        return 0;
    const LayerRecord &layer = m_project.manifest.layers.at(index);
    quint64 hash = 0xcbf29ce484222325ull;
    const auto mix = [&hash](quint64 value) {
        hash ^= value + 0x9e3779b97f4a7c15ull + (hash << 6) + (hash >> 2);
    };
    {
        mix(qHash(layer.id));
        const auto pixels = m_project.images.constFind(layer.id);
        mix(pixels != m_project.images.constEnd() ? quint64(pixels->cacheKey()) : 0ull);
        const auto mask = m_project.masks.constFind(layer.id);
        mix(mask != m_project.masks.constEnd() ? quint64(mask->cacheKey()) : 0ull);
        mix(quint64(qHash(layer.maskEnabled ? 1 : 0)));
        mix(quint64(qHash(layer.visible ? 1 : 0)));
        mix(quint64(qHash(layer.isGroup ? 1 : 0)));
        mix(quint64(qHash(int(layer.blendMode))));
        mix(quint64(qHash(double(layer.opacity))));
        mix(quint64(qHash(QStringView(layer.imageFile))));
        mix(quint64(qHash(layer.parentID)));
        mix(quint64(qHash(layer.maskSourceID)));
        // The transform and the passthrough settings are what a layer's placement and its adjustment
        // or effects come from; hashing their numbers and their JSON covers both.
        const Transform &t = layer.transform;
        mix(quint64(qHash(t.origin.x())));
        mix(quint64(qHash(t.origin.y())));
        mix(quint64(qHash(t.size.width())));
        mix(quint64(qHash(t.size.height())));
        mix(quint64(qHash(double(t.rotation))));
        mix(quint64(qHash(int(t.sampling))));
        if (layer.maskPlacement) {
            mix(quint64(qHash(layer.maskPlacement->origin.x())));
            mix(quint64(qHash(layer.maskPlacement->origin.y())));
            mix(quint64(qHash(layer.maskPlacement->size.width())));
            mix(quint64(qHash(layer.maskPlacement->size.height())));
            mix(quint64(qHash(double(layer.maskPlacement->rotation))));
        }
        mix(quint64(qHash(layer.passthrough)));
    }
    return hash;
}

quint64 Compositor::fingerprint() const
{
    // The canvas, then every layer's own fingerprint in turn: the same parts, one place.
    quint64 hash = 0xcbf29ce484222325ull;
    const auto mix = [&hash](quint64 value) {
        hash ^= value + 0x9e3779b97f4a7c15ull + (hash << 6) + (hash >> 2);
    };
    mix(quint64(quint32(m_project.manifest.width)));
    mix(quint64(quint32(m_project.manifest.height)));
    mix(quint64(quint32(m_project.manifest.layers.size())));
    for (int index = 0; index < m_project.manifest.layers.size(); ++index)
        mix(layerFingerprint(index));
    return hash;
}

QImage Compositor::paintedLayer(int index, const QRect &box) const
{
    const LayerRecord &layer = m_project.manifest.layers[index];
    const auto found = m_project.images.constFind(layer.id);
    // A layer that is not there, or lies entirely outside the canvas, needs no pixels made at all:
    // on a large document that is the difference between a stroke costing a few thousand pixels and
    // a few million.
    const QRectF placed = layer.transform.documentBounds();
    if (found == m_project.images.constEnd() || !placed.toAlignedRect().intersects(box))
        return makePremultipliedImage(box.size());

    // A stroke changes one layer's pixels; the others were drawn from the same pixels, at the same
    // placement, into the same box, so their surfaces are still what they were.
    const auto cached = m_cache->surfaces.constFind(layer.id);
    if (cached != m_cache->surfaces.constEnd()
        && cached->matches(found->cacheKey(), placed.topLeft(), layer.transform.size, layer.transform.rotation,
                           int(layer.transform.sampling), box.size()))
        return cached->image;

    m_paintedPixels += qint64(box.width()) * qint64(box.height());
    QImage surface = makePremultipliedImage(box.size());

    // A quarter turn is exact: its pixels land on the grid, so smoothing them would only blur what
    // the rotation did not touch.
    const double remainder = std::fmod(std::abs(layer.transform.rotation), 90.0);
    const bool exactTurn = remainder < 1e-9 || remainder > 90.0 - 1e-9;
    const bool smooth = layer.transform.sampling != Sampling::Nearest && !exactTurn;
    QPainter painter(&surface);
    painter.setRenderHint(QPainter::Antialiasing, smooth);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, smooth);
    painter.setTransform(transformInBox(layer.transform, box));
    painter.drawImage(QRectF(0, 0, layer.transform.size.width(), layer.transform.size.height()), *found);
    painter.end();
    CompositeCache::Surface entry;
    entry.pixels = found->cacheKey();
    entry.origin = placed.topLeft();
    entry.size = layer.transform.size;
    entry.rotation = layer.transform.rotation;
    entry.sampling = int(layer.transform.sampling);
    entry.box = box.size();
    entry.image = surface;
    m_cache->surfaces.insert(layer.id, entry);
    return surface;
}

QImage Compositor::maskSurface(const QUuid &layerID, const Transform &placement, const QRect &box) const
{
    QImage surface = makePremultipliedImage(box.size());
    auto mask = m_project.masks.constFind(layerID);
    if (mask == m_project.masks.constEnd())
        return surface;
    // Past its own pixels there is no mask to hide anything, so the layer shows: the surface starts
    // opaque white (coverage 1, reveal) and the mask's pixels replace it where they reach.
    surface.fill(QColor(255, 255, 255, 255));
    QPainter painter(&surface);
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    const double maskRemainder = std::fmod(std::abs(placement.rotation), 90.0);
    const bool maskExactTurn = maskRemainder < 1e-9 || maskRemainder > 90.0 - 1e-9;
    painter.setRenderHint(QPainter::SmoothPixmapTransform, placement.sampling != Sampling::Nearest && !maskExactTurn);
    painter.setTransform(transformInBox(placement, box));
    painter.drawImage(QRectF(0, 0, placement.size.width(), placement.size.height()), whiteFromGray(*mask));
    painter.end();
    return surface;
}

QImage Compositor::composedLayer(int index, const QRect &box, bool clippedToBase, const QImage &baseCoverage)
{
    QImage painted = paintedLayer(index, box);
    QImage coverage = coverageForLayer(index, box, AllParts);
    if (clippedToBase)
        multiplyCoverage(coverage, baseCoverage);
    // Null coverage is full coverage, and multiplying by full leaves the pixels alone.
    if (!coverage.isNull())
        multiplyAlphaInPlace(painted, coverage);

    const std::optional<LayerEffects> &effects = effectsFor(index);
    if (!effects || !effects->hasVisible())
        return painted;

    QImage styled = renderEffects(painted, *effects);
    // A folder's mask and a clip cut the effects along with the layer; the layer's own mask has
    // already shaped them, because they follow the pixels it left visible.
    QImage outside = coverageForLayer(index, box, FolderPart | ClipPart);
    if (clippedToBase)
        multiplyCoverage(outside, baseCoverage);
    if (!outside.isNull())
        multiplyAlphaInPlace(styled, outside);
    return styled;
}

const std::optional<LayerEffects> &Compositor::effectsFor(int index)
{
    const LayerRecord &layer = m_project.manifest.layers[index];
    auto found = m_effectsCache.find(layer.id);
    if (found == m_effectsCache.end()) {
        const QJsonValue value = layer.passthrough.value(QStringLiteral("effects"));
        found = m_effectsCache.insert(layer.id, value.isObject() ? effectsFromJson(value.toObject()) : std::nullopt);
    }
    return *found;
}

bool Compositor::coverageLimited(int index, int parts) const
{
    const auto &layers = m_project.manifest.layers;
    const LayerRecord &layer = layers.at(index);

    // The layer's own mask, at its placement.
    if ((parts & MaskPart) && !layer.maskFile.isEmpty() && layer.maskEnabled)
        return true;
    // Every folder above it: a folder's mask multiplies into what it holds.
    if (parts & FolderPart) {
        int depth = 0;
        QUuid parent = layer.parentID;
        while (!parent.isNull() && depth++ < 64) {
            const auto found = m_index.constFind(parent);
            if (found == m_index.constEnd())
                break;
            const LayerRecord &folder = layers.at(*found);
            if (!folder.maskFile.isEmpty() && folder.maskEnabled)
                return true;
            parent = folder.parentID;
        }
    }
    // What the layer is clipped to: the base's coverage, shape and all.
    if ((parts & ClipPart) && !layer.maskSourceID.isNull())
        return true;
    return false;
}

QImage Compositor::coverageForLayer(int index, const QRect &box, int parts)
{
    // Nothing can shape this layer, so its coverage would be a solid 255 field that no caller
    // could tell from full coverage: the cost of making it is all it would add. A null image
    // says "not limited" and the layers that do have masks still get their picture.
    if (!coverageLimited(index, parts))
        return QImage();

    QImage coverage(box.size(), QImage::Format_Grayscale8);
    coverage.fill(255);

    const auto &layers = m_project.manifest.layers;
    const LayerRecord &layer = layers[index];

    // The layer's own mask, at its placement.
    if ((parts & MaskPart) && !layer.maskFile.isEmpty() && layer.maskEnabled) {
        const Transform placement = layer.maskPlacement.value_or(layer.transform);
        multiplyCoverage(coverage, coverageFromAlpha(maskSurface(layer.id, placement, box)));
    }
    // Every folder above it: a folder's mask multiplies into what it holds.
    if (parts & FolderPart) {
        int depth = 0;
        QUuid parent = layer.parentID;
        while (!parent.isNull() && depth++ < 64) {
            const auto found = m_index.constFind(parent);
            if (found == m_index.constEnd())
                break;
            const LayerRecord &folder = layers[*found];
            if (!folder.maskFile.isEmpty() && folder.maskEnabled)
                multiplyCoverage(coverage, coverageFromAlpha(maskSurface(folder.id, folder.transform, box)));
            parent = folder.parentID;
        }
    }
    // What the layer is clipped to: the base's coverage, shape and all.
    if ((parts & ClipPart) && !layer.maskSourceID.isNull()) {
        const auto cached = m_clippingCoverage.constFind(layer.maskSourceID);
        QImage clipping;
        if (cached != m_clippingCoverage.constEnd() && cached->box == box) {
            clipping = cached->image;
        } else if (!m_clippingInProgress.value(layer.maskSourceID, false)) {
            const auto sourceIndex = m_index.constFind(layer.maskSourceID);
            if (sourceIndex != m_index.constEnd()) {
                m_clippingInProgress.insert(layer.maskSourceID, true);
                QImage painted = paintedLayer(*sourceIndex, box);
                multiplyAlphaInPlace(painted, coverageForLayer(*sourceIndex, box, AllParts));
                m_clippingInProgress.insert(layer.maskSourceID, false);
                painted = scaled(painted, effectiveOpacity(m_project.manifest, m_index, *sourceIndex));
                clipping = coverageFromAlpha(painted);
                m_clippingCoverage.insert(layer.maskSourceID, CachedCoverage{box, clipping});
            }
        }
        if (!clipping.isNull())
            multiplyCoverage(coverage, clipping);
    }
    return coverage;
}

void Compositor::multiplyCoverage(QImage &coverage, const QImage &mask) const
{
    // A null image is full coverage on either side: multiplying by full changes nothing, and full
    // times a mask is that mask.
    if (mask.isNull())
        return;
    if (coverage.isNull()) {
        coverage = mask;
        return;
    }
    if (mask.size() != coverage.size())
        return;
    for (int y = 0; y < coverage.height(); ++y) {
        uchar *line = coverage.scanLine(y);
        const uchar *maskLine = mask.constScanLine(y);
        for (int x = 0; x < coverage.width(); ++x)
            line[x] = static_cast<uchar>((line[x] * maskLine[x] + 127) / 255);
    }
}

} // namespace comp
