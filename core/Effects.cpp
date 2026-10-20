#include "Effects.h"

#include "PixelFilters.h"
#include "Surface.h"

#include <QJsonValue>
#include <QPainter>
#include <QVector>

#include <algorithm>
#include <cmath>

namespace comp {
namespace {

constexpr double kPi = 3.14159265358979323846;

QString key(const char *name) { return QString::fromLatin1(name); }

double readNumber(const QJsonObject &object, const char *name, double fallback)
{
    const QJsonValue value = object.value(key(name));
    return value.isDouble() ? value.toDouble() : fallback;
}

bool readBool(const QJsonObject &object, const char *name, bool fallback)
{
    const QJsonValue value = object.value(key(name));
    return value.isBool() ? value.toBool() : fallback;
}

QColor readColor(const QJsonObject &object, const QColor &fallback)
{
    const bool hasRed = object.value(key("red")).isDouble();
    if (!hasRed)
        return fallback;
    const double red = readNumber(object, "red", fallback.redF() * 255.0);
    const double green = readNumber(object, "green", fallback.greenF() * 255.0);
    const double blue = readNumber(object, "blue", fallback.blueF() * 255.0);
    // The manifest stores 0…1; older or hand-written files may hold 0…255.
    const auto channel = [](double value) {
        const double scaled = value <= 1.0 ? value * 255.0 : value;
        return int(std::clamp(std::lround(scaled), 0L, 255L));
    };
    return QColor(channel(red), channel(green), channel(blue));
}

QJsonObject writeColor(const QColor &color)
{
    QJsonObject object;
    object.insert(key("red"), color.redF());
    object.insert(key("green"), color.greenF());
    object.insert(key("blue"), color.blueF());
    return object;
}

QImage whiteFromGray(const QImage &gray)
{
    // RGBA byte order: the blur reads and writes bytes, so the format has to be the one whose
    // bytes are already in that order.
    QImage result(gray.size(), QImage::Format_RGBA8888_Premultiplied);
    const QImage source = gray.format() == QImage::Format_Grayscale8
        ? gray
        : gray.convertToFormat(QImage::Format_Grayscale8);
    for (int y = 0; y < source.height(); ++y) {
        const uchar *line = source.constScanLine(y);
        uchar *out = result.scanLine(y);
        for (int x = 0; x < source.width(); ++x) {
            const uchar value = line[x];
            out[x * 4 + 0] = value;
            out[x * 4 + 1] = value;
            out[x * 4 + 2] = value;
            out[x * 4 + 3] = value;
        }
    }
    return result;
}

QImage blurredGray(const QImage &gray, double sigma)
{
    if (sigma <= 0.05)
        return gray;
    QImage white = whiteFromGray(gray);
    gaussianBlur(white, sigma);
    return coverageFromAlpha(white);
}

QImage shiftedGray(const QImage &gray, int dx, int dy)
{
    QImage result(gray.size(), QImage::Format_Grayscale8);
    result.fill(0);
    const int width = gray.width(), height = gray.height();
    const int fromLeft = std::max(0, -dx), toLeft = std::min(width, width - dx);
    if (toLeft <= fromLeft)
        return result;
    for (int y = std::max(0, -dy); y < std::min(height, height - dy); ++y) {
        const uchar *source = gray.constScanLine(y) + fromLeft;
        uchar *target = result.scanLine(y + dy) + fromLeft + dx;
        std::copy(source, source + (toLeft - fromLeft), target);
    }
    return result;
}

/// One image minus another, on grayscale coverage.
QImage subtractGray(const QImage &first, const QImage &second)
{
    QImage result(first.size(), QImage::Format_Grayscale8);
    for (int y = 0; y < first.height(); ++y) {
        const uchar *a = first.constScanLine(y);
        const uchar *b = second.constScanLine(y);
        uchar *out = result.scanLine(y);
        for (int x = 0; x < first.width(); ++x)
            out[x] = uchar(std::max(0, int(a[x]) - int(b[x])));
    }
    return result;
}

QImage multiplyGray(const QImage &first, const QImage &second)
{
    QImage result(first.size(), QImage::Format_Grayscale8);
    for (int y = 0; y < first.height(); ++y) {
        const uchar *a = first.constScanLine(y);
        const uchar *b = second.constScanLine(y);
        uchar *out = result.scanLine(y);
        for (int x = 0; x < first.width(); ++x)
            out[x] = uchar((a[x] * b[x] + 127) / 255);
    }
    return result;
}

QImage invertedGray(const QImage &gray)
{
    QImage result(gray.size(), QImage::Format_Grayscale8);
    for (int y = 0; y < gray.height(); ++y) {
        const uchar *line = gray.constScanLine(y);
        uchar *out = result.scanLine(y);
        for (int x = 0; x < gray.width(); ++x)
            out[x] = uchar(255 - line[x]);
    }
    return result;
}

/// A color at `opacity` wherever `coverage` is, premultiplied: what a filled effect contributes.
QImage colorWithCoverage(const QColor &color, const QImage &coverage, double opacity)
{
    QImage result(coverage.size(), QImage::Format_ARGB32_Premultiplied);
    const int red = color.red(), green = color.green(), blue = color.blue();
    const double clampedOpacity = std::clamp(opacity, 0.0, 1.0);
    for (int y = 0; y < coverage.height(); ++y) {
        const uchar *mask = coverage.constScanLine(y);
        auto *out = reinterpret_cast<QRgb *>(result.scanLine(y));
        for (int x = 0; x < coverage.width(); ++x) {
            const int alpha = int(mask[x] * clampedOpacity + 0.5);
            out[x] = qRgba((red * alpha + 127) / 255, (green * alpha + 127) / 255,
                           (blue * alpha + 127) / 255, alpha);
        }
    }
    return result;
}

/// The largest (or smallest) value within `reach` each way, by two sliding-window passes, so a
/// wide stroke costs what a thin one does.
QVector<float> extreme(const QVector<float> &source, int width, int height, int reach, bool smallest)
{
    if (width <= 0 || height <= 0 || source.size() != width * height)
        return {};
    const int radius = std::max(0, reach);
    QVector<float> pass(width * height, 0.0f), result(width * height, 0.0f);
    QVector<int> queue(std::max(width, height), 0);

    const auto sweep = [&](const float *input, float *output, int lines, int count, int lineStep,
                           int elementStep) {
        for (int line = 0; line < lines; ++line) {
            const int base = line * lineStep;
            int head = 0, tail = 0, next = 0;
            for (int center = 0; center < count; ++center) {
                while (next <= std::min(count - 1, center + radius)) {
                    const float value = input[base + next * elementStep];
                    while (tail > head) {
                        const float previous = input[base + queue[tail - 1] * elementStep];
                        if (smallest ? previous < value : previous > value)
                            break;
                        --tail;
                    }
                    queue[tail] = next;
                    ++tail;
                    ++next;
                }
                while (head < tail && queue[head] < center - radius)
                    ++head;
                const bool outside = center < radius || center + radius >= count;
                const float value = input[base + queue[head] * elementStep];
                output[base + center * elementStep] = (smallest && outside) ? 0.0f : value;
            }
        }
    };

    sweep(source.constData(), pass.data(), height, width, width, 1);
    sweep(pass.constData(), result.data(), width, height, 1, width);
    return result;
}

QVector<float> grayValues(const QImage &gray)
{
    QVector<float> values(gray.width() * gray.height());
    for (int y = 0; y < gray.height(); ++y) {
        const uchar *line = gray.constScanLine(y);
        for (int x = 0; x < gray.width(); ++x)
            values[y * gray.width() + x] = line[x] / 255.0f;
    }
    return values;
}

QImage imageOfGray(const QVector<float> &values, int width, int height)
{
    QImage gray(width, height, QImage::Format_Grayscale8);
    for (int y = 0; y < height; ++y) {
        uchar *line = gray.scanLine(y);
        for (int x = 0; x < width; ++x)
            line[x] = uchar(std::clamp(values[y * width + x] * 255.0f + 0.5f, 0.0f, 255.0f));
    }
    return gray;
}

} // namespace

QPointF ShadowEffect::offset() const
{
    const double radians = angle * kPi / 180.0;
    return QPointF(-std::cos(radians) * distance, std::sin(radians) * distance);
}

QPointF InnerShadowEffect::offset() const
{
    const double radians = angle * kPi / 180.0;
    return QPointF(-std::cos(radians) * distance, std::sin(radians) * distance);
}

bool LayerEffects::isEmpty() const
{
    return !stroke && !shadow && !colorOverlay && !innerShadow && !outerGlow && !innerGlow;
}

bool LayerEffects::hasVisible() const
{
    const auto visible = [](const auto &effect) { return effect && effect->enabled; };
    return visible(stroke) || visible(shadow) || visible(colorOverlay) || visible(innerShadow)
        || visible(outerGlow) || visible(innerGlow);
}

double LayerEffects::margin() const
{
    if (!hasVisible())
        return 0;
    double room = 0;
    if (stroke && stroke->enabled && !stroke->inside)
        room = std::max(room, stroke->size);
    if (shadow && shadow->enabled)
        room = std::max(room, shadow->distance + shadow->blur * 3);
    if (outerGlow && outerGlow->enabled)
        room = std::max(room, outerGlow->size * 3);
    return std::ceil(room) + 2;
}

std::optional<LayerEffects> effectsFromJson(const QJsonObject &json)
{
    if (json.isEmpty())
        return std::nullopt;
    LayerEffects effects;

    if (json.value(key("stroke")).isObject()) {
        const QJsonObject entry = json.value(key("stroke")).toObject();
        StrokeEffect stroke;
        stroke.enabled = readBool(entry, "enabled", true);
        stroke.size = readNumber(entry, "size", 4);
        stroke.color = readColor(entry, QColor(0, 0, 0));
        stroke.opacity = readNumber(entry, "opacity", 1);
        stroke.inside = readBool(entry, "inside", false);
        effects.stroke = stroke;
    }
    if (json.value(key("shadow")).isObject()) {
        const QJsonObject entry = json.value(key("shadow")).toObject();
        ShadowEffect shadow;
        shadow.enabled = readBool(entry, "enabled", true);
        shadow.angle = readNumber(entry, "angle", 90);
        shadow.distance = readNumber(entry, "distance", 20);
        shadow.blur = readNumber(entry, "blur", 20);
        shadow.color = readColor(entry, QColor(0, 0, 0));
        shadow.opacity = readNumber(entry, "opacity", 0.5);
        effects.shadow = shadow;
    }
    if (json.value(key("colorOverlay")).isObject()) {
        const QJsonObject entry = json.value(key("colorOverlay")).toObject();
        ColorOverlayEffect overlay;
        overlay.enabled = readBool(entry, "enabled", true);
        overlay.color = readColor(entry, QColor(0, 0, 0));
        overlay.opacity = readNumber(entry, "opacity", 1);
        effects.colorOverlay = overlay;
    }
    if (json.value(key("innerShadow")).isObject()) {
        const QJsonObject entry = json.value(key("innerShadow")).toObject();
        InnerShadowEffect shadow;
        shadow.enabled = readBool(entry, "enabled", true);
        shadow.angle = readNumber(entry, "angle", 90);
        shadow.distance = readNumber(entry, "distance", 10);
        shadow.blur = readNumber(entry, "blur", 10);
        shadow.color = readColor(entry, QColor(0, 0, 0));
        shadow.opacity = readNumber(entry, "opacity", 0.5);
        effects.innerShadow = shadow;
    }
    if (json.value(key("outerGlow")).isObject()) {
        const QJsonObject entry = json.value(key("outerGlow")).toObject();
        OuterGlowEffect glow;
        glow.enabled = readBool(entry, "enabled", true);
        glow.size = readNumber(entry, "size", 20);
        glow.color = readColor(entry, QColor(255, 255, 255));
        glow.opacity = readNumber(entry, "opacity", 0.75);
        effects.outerGlow = glow;
    }
    if (json.value(key("innerGlow")).isObject()) {
        const QJsonObject entry = json.value(key("innerGlow")).toObject();
        InnerGlowEffect glow;
        glow.enabled = readBool(entry, "enabled", true);
        glow.size = readNumber(entry, "size", 10);
        glow.color = readColor(entry, QColor(255, 255, 255));
        glow.opacity = readNumber(entry, "opacity", 0.75);
        effects.innerGlow = glow;
    }
    if (effects.isEmpty())
        return std::nullopt;
    return effects;
}

QJsonObject effectsToJson(const LayerEffects &effects, const QJsonObject &raw)
{
    QJsonObject json = raw;
    if (effects.stroke) {
        QJsonObject entry = raw.value(key("stroke")).toObject();
        entry.insert(key("enabled"), effects.stroke->enabled);
        entry.insert(key("size"), effects.stroke->size);
        entry.insert(key("opacity"), effects.stroke->opacity);
        entry.insert(key("inside"), effects.stroke->inside);
        const QJsonObject color = writeColor(effects.stroke->color);
        for (auto it = color.begin(); it != color.end(); ++it)
            entry.insert(it.key(), it.value());
        json.insert(key("stroke"), entry);
    }
    return json;
}

QImage renderEffects(const QImage &painted, const LayerEffects &effects)
{
    if (!effects.hasVisible())
        return painted;
    const QImage state = painted.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const int width = state.width(), height = state.height();
    const QImage shape = coverageFromAlpha(state);

    QImage surface = makePremultipliedImage(state.size());
    QPainter painter(&surface);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);

    // Behind the layer: the shadow, the outer glow, and an outside stroke.
    if (effects.shadow && effects.shadow->enabled && effects.shadow->opacity > 0) {
        const QPointF offset = effects.shadow->offset();
        const QImage moved = shiftedGray(shape, int(std::lround(offset.x())), int(std::lround(offset.y())));
        const QImage soft = blurredGray(moved, effects.shadow->blur / 2);
        painter.drawImage(0, 0, colorWithCoverage(effects.shadow->color, soft, effects.shadow->opacity));
    }
    if (effects.outerGlow && effects.outerGlow->enabled && effects.outerGlow->opacity > 0) {
        const QImage soft = blurredGray(shape, effects.outerGlow->size / 2);
        const QImage outside = multiplyGray(soft, invertedGray(shape));
        painter.drawImage(0, 0, colorWithCoverage(effects.outerGlow->color, outside, effects.outerGlow->opacity));
    }
    const auto strokeRing = [&](const StrokeEffect &stroke) {
        const int reach = std::max(1, int(std::lround(stroke.size)));
        const QVector<float> values = extreme(grayValues(shape), width, height, reach, stroke.inside);
        const QImage grown = imageOfGray(values, width, height);
        return stroke.inside ? subtractGray(shape, grown) : subtractGray(grown, shape);
    };
    if (effects.stroke && effects.stroke->enabled && !effects.stroke->inside && effects.stroke->size > 0
        && effects.stroke->opacity > 0) {
        painter.drawImage(0, 0, colorWithCoverage(effects.stroke->color, strokeRing(*effects.stroke),
                                                  effects.stroke->opacity));
    }

    // The layer itself, recolored where an overlay or an inner effect reaches.
    QImage layer = state;
    {
        QPainter layerPainter(&layer);
        layerPainter.setCompositionMode(QPainter::CompositionMode_SourceAtop);
        if (effects.colorOverlay && effects.colorOverlay->enabled && effects.colorOverlay->opacity > 0) {
            QColor color = effects.colorOverlay->color;
            color.setAlphaF(float(std::clamp(effects.colorOverlay->opacity, 0.0, 1.0)));
            layerPainter.fillRect(layer.rect(), color);
        }
        if (effects.innerGlow && effects.innerGlow->enabled && effects.innerGlow->opacity > 0) {
            const QImage soft = blurredGray(shape, effects.innerGlow->size / 2);
            layerPainter.drawImage(0, 0, colorWithCoverage(effects.innerGlow->color, invertedGray(soft),
                                                           effects.innerGlow->opacity));
        }
        if (effects.innerShadow && effects.innerShadow->enabled && effects.innerShadow->opacity > 0) {
            const QPointF offset = effects.innerShadow->offset();
            const QImage moved = shiftedGray(shape, int(std::lround(offset.x())), int(std::lround(offset.y())));
            const QImage soft = blurredGray(moved, effects.innerShadow->blur / 2);
            layerPainter.drawImage(0, 0, colorWithCoverage(effects.innerShadow->color, invertedGray(soft),
                                                           effects.innerShadow->opacity));
        }
    }
    painter.drawImage(0, 0, layer);

    if (effects.stroke && effects.stroke->enabled && effects.stroke->inside && effects.stroke->size > 0
        && effects.stroke->opacity > 0) {
        painter.drawImage(0, 0, colorWithCoverage(effects.stroke->color, strokeRing(*effects.stroke),
                                                  effects.stroke->opacity));
    }
    painter.end();
    return surface;
}

} // namespace comp
