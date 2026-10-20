#include "PsdVector.h"

#include <QPainter>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace comp {
namespace {

/// A side longer than this cannot be a layer's own bitmap.
constexpr double kMaxSide = 30000.0;

/// Where a key's bytes start, searched from `start`.
int keyOffset(const QByteArray &data, const QByteArray &key, int start = 0)
{
    if (start < 0 || start >= data.size())
        return -1;
    const int at = data.indexOf(key, start);
    return at;
}

bool hasType(const QByteArray &data, int at, int keyLength, const char *type)
{
    const int typeAt = at + keyLength;
    if (at < 0 || typeAt + 4 > data.size())
        return false;
    return data.mid(typeAt, 4) == QByteArray(type, 4);
}

/// A double written after its key's `doub` type marker.
std::optional<double> doubleValue(const QByteArray &data, const QByteArray &key, int start = 0)
{
    const int at = keyOffset(data, key, start);
    if (at < 0 || !hasType(data, at, key.size(), "doub"))
        return std::nullopt;
    const int valueAt = at + key.size() + 4;
    if (valueAt + 8 > data.size())
        return std::nullopt;
    quint64 bits = 0;
    for (int index = 0; index < 8; ++index)
        bits = (bits << 8) | quint8(data.at(valueAt + index));
    double value = 0;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

/// A `bool`, which is its key's type marker plus one byte.
std::optional<bool> boolValue(const QByteArray &data, const QByteArray &key)
{
    const int at = keyOffset(data, key);
    if (at < 0 || !hasType(data, at, key.size(), "bool"))
        return std::nullopt;
    const int valueAt = at + key.size() + 4;
    if (valueAt >= data.size())
        return std::nullopt;
    return data.at(valueAt) != 0;
}

/// A `long`, which is its key's type marker plus four big-endian bytes.
std::optional<qint32> int32Value(const QByteArray &data, const QByteArray &key)
{
    const int at = keyOffset(data, key);
    if (at < 0 || !hasType(data, at, key.size(), "long"))
        return std::nullopt;
    const int valueAt = at + key.size() + 4;
    if (valueAt + 4 > data.size())
        return std::nullopt;
    qint32 value = 0;
    for (int index = 0; index < 4; ++index)
        value = (value << 8) | quint8(data.at(valueAt + index));
    return value;
}

/// A unit-valued number: the key, then `UntF`, then the unit and the double.
std::optional<double> unitValue(const QByteArray &data, const QByteArray &key, int start = 0)
{
    const int at = keyOffset(data, key, start);
    if (at < 0)
        return std::nullopt;
    const int unitAt = keyOffset(data, QByteArray("UntF"), at);
    if (unitAt < 0)
        return std::nullopt;
    const int valueAt = unitAt + 8;
    if (valueAt + 8 > data.size())
        return std::nullopt;
    quint64 bits = 0;
    for (int index = 0; index < 8; ++index)
        bits = (bits << 8) | quint8(data.at(valueAt + index));
    double value = 0;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

qint32 i32(const QByteArray &bytes, int at)
{
    if (at < 0 || at + 4 > bytes.size())
        return 0;
    qint32 value = 0;
    for (int index = 0; index < 4; ++index)
        value = (value << 8) | quint8(bytes.at(at + index));
    return value;
}

qint16 i16(const QByteArray &bytes, int at)
{
    if (at < 0 || at + 2 > bytes.size())
        return 0;
    return qint16(quint16(quint8(bytes.at(at))) << 8 | quint8(bytes.at(at + 1)));
}

/// A fixed-point 8.24 point, as fractions of the canvas.
QPointF point(const QByteArray &bytes, int at, QSize canvas)
{
    const double y = double(i32(bytes, at)) / double(0x1000000);
    const double x = double(i32(bytes, at + 4)) / double(0x1000000);
    return QPointF(x * canvas.width(), y * canvas.height());
}

/// The fill color a shape's `SoCo` holds, in the 0…255 or 0…1 way it happens to be written.
std::optional<QColor> fillColor(const QByteArray &data)
{
    const auto red = doubleValue(data, QByteArray("Rd  "));
    const auto green = doubleValue(data, QByteArray("Grn "));
    const auto blue = doubleValue(data, QByteArray("Bl  "));
    if (!red || !green || !blue)
        return std::nullopt;
    const auto channel = [](double value) {
        return value > 1.0 ? std::clamp(value, 0.0, 255.0) / 255.0 : std::clamp(value, 0.0, 1.0);
    };
    return QColor::fromRgbF(channel(*red), channel(*green), channel(*blue));
}

/// The shape a layer originated as: which kind, where, and a rounded rectangle's radius.
struct Origination {
    ShapeKind kind = ShapeKind::Rectangle;
    QRectF bounds;
    double cornerRadius = 0;
    QStringList notes;
};

/// Photoshop `vogk`: 1 and 2 are rectangles (2 is rounded) and 5 is an ellipse.
std::optional<Origination> originationFrom(const QByteArray &data)
{
    const auto type = int32Value(data, QByteArray("keyOriginType"));
    if (!type)
        return std::nullopt;
    ShapeKind kind = ShapeKind::Rectangle;
    switch (*type) {
    case 1:
    case 2:
        kind = ShapeKind::Rectangle;
        break;
    case 5:
        kind = ShapeKind::Ellipse;
        break;
    default:
        return std::nullopt;
    }
    const int from = keyOffset(data, QByteArray("keyOriginShapeBBox"));
    if (from < 0)
        return std::nullopt;
    const auto left = unitValue(data, QByteArray("Left"), from);
    const auto top = unitValue(data, QByteArray("Top "), from);
    const auto right = unitValue(data, QByteArray("Rght"), from);
    const auto bottom = unitValue(data, QByteArray("Btom"), from);
    if (!left || !top || !right || !bottom)
        return std::nullopt;
    const QRectF bounds(*left, *top, *right - *left, *bottom - *top);
    if (!(bounds.width() >= 1.0) || !(bounds.height() >= 1.0))
        return std::nullopt;
    if (!std::isfinite(bounds.left()) || !std::isfinite(bounds.top()) || !std::isfinite(bounds.width())
        || !std::isfinite(bounds.height()))
        return std::nullopt;

    Origination origin;
    origin.kind = kind;
    origin.bounds = bounds;
    if (kind == ShapeKind::Rectangle) {
        const int radiiAt = keyOffset(data, QByteArray("keyOriginRRectRadii"));
        if (radiiAt >= 0) {
            const char *keys[4] = { "topLeft", "topRight", "bottomRight", "bottomLeft" };
            QVector<double> radii;
            for (const char *key : keys) {
                if (const auto radius = unitValue(data, QByteArray(key), radiiAt))
                    radii.push_back(*radius);
            }
            if (radii.size() == 4) {
                const double low = *std::min_element(radii.constBegin(), radii.constEnd());
                const double high = *std::max_element(radii.constBegin(), radii.constEnd());
                // Corners that differ are a shape this build has no single radius for.
                if (high - low > 0.5)
                    return std::nullopt;
                origin.cornerRadius = high;
            }
        }
    }
    return origin;
}

/// A vector mask of four sharp anchors is a rectangle even without an origination record.
std::optional<Origination> sharpRectFrom(const QByteArray &data, QSize canvas)
{
    int offset = 8;
    int remaining = 0;
    QVector<QPointF> anchors;
    bool sharp = true;
    while (offset + 26 <= data.size()) {
        const qint16 type = i16(data, offset);
        const QByteArray body = data.mid(offset + 2, 24);
        offset += 26;
        if (type == 0 || type == 3) {
            if (!anchors.isEmpty())
                return std::nullopt;
            remaining = i16(body, 0);
            continue;
        }
        if (type == 1 || type == 2 || type == 4 || type == 5) {
            if (remaining <= 0 || body.size() < 24)
                continue;
            --remaining;
            const QPointF incoming = point(body, 0, canvas);
            const QPointF anchor = point(body, 8, canvas);
            const QPointF outgoing = point(body, 16, canvas);
            if (std::hypot(incoming.x() - anchor.x(), incoming.y() - anchor.y()) > 0.5
                || std::hypot(outgoing.x() - anchor.x(), outgoing.y() - anchor.y()) > 0.5)
                sharp = false;
            anchors.push_back(anchor);
        }
    }
    if (!sharp || anchors.size() != 4)
        return std::nullopt;
    QRectF box;
    for (int index = 0; index < anchors.size(); ++index)
        box = index == 0 ? QRectF(anchors.at(index), QSizeF(0, 0)) : box.united(QRectF(anchors.at(index), QSizeF(0, 0)));
    box = box.normalized();
    if (!(box.width() >= 1.0) || !(box.height() >= 1.0))
        return std::nullopt;
    Origination origin;
    origin.kind = ShapeKind::Rectangle;
    origin.bounds = box;
    return origin;
}

} // namespace

QPainterPath psdVectorPath(const QByteArray &mask, QSize canvas)
{
    QPainterPath path;
    if (mask.size() < 8 || canvas.width() <= 0 || canvas.height() <= 0)
        return path;
    path.setFillRule(Qt::WindingFill);
    int offset = 8;
    int remaining = 0;
    bool closed = true;
    bool first = true;
    QPointF previousOut;
    while (offset + 26 <= mask.size()) {
        const qint16 type = i16(mask, offset);
        const QByteArray body = mask.mid(offset + 2, 24);
        offset += 26;
        if (type == 0 || type == 3) {
            if (!first && closed)
                path.closeSubpath();
            remaining = i16(body, 0);
            closed = type == 0;
            first = true;
            continue;
        }
        if (type == 1 || type == 2 || type == 4 || type == 5) {
            if (remaining <= 0 || body.size() < 24)
                continue;
            --remaining;
            const QPointF incoming = point(body, 0, canvas);
            const QPointF anchor = point(body, 8, canvas);
            const QPointF outgoing = point(body, 16, canvas);
            if (first) {
                path.moveTo(anchor);
                first = false;
            } else {
                path.cubicTo(previousOut, incoming, anchor);
            }
            previousOut = outgoing;
        }
    }
    if (!first && closed)
        path.closeSubpath();
    return path;
}

std::optional<PsdRasterShape> psdRasterShape(const QHash<QByteArray, QByteArray> &extra, QSize canvas,
                                             qint64 remainingPixels)
{
    const auto mask = extra.contains(QByteArray("vmsk")) ? extra.constFind(QByteArray("vmsk"))
                                                         : extra.constFind(QByteArray("vsms"));
    if (mask == extra.constEnd())
        return std::nullopt;
    const QPainterPath path = psdVectorPath(mask.value(), canvas);
    if (path.isEmpty())
        return std::nullopt;

    const auto fillData = extra.constFind(QByteArray("SoCo"));
    const auto strokeData = extra.constFind(QByteArray("vstk"));
    const std::optional<QColor> fill = fillData == extra.constEnd() ? std::nullopt : fillColor(fillData.value());
    const std::optional<QColor> stroke = strokeData == extra.constEnd() ? std::nullopt : fillColor(strokeData.value());
    const bool fillEnabled = strokeData != extra.constEnd()
        ? boolValue(strokeData.value(), QByteArray("fillEnabled")).value_or(false)
        : fillData != extra.constEnd();
    const bool strokeEnabled = strokeData != extra.constEnd()
        ? boolValue(strokeData.value(), QByteArray("strokeEnabled")).value_or(false)
        : false;
    if ((!fillEnabled || !fill) && (!strokeEnabled || !stroke))
        return std::nullopt;

    double strokeWidth = 1;
    if (strokeData != extra.constEnd())
        strokeWidth = unitValue(strokeData.value(), QByteArray("strokeStyleLineWidth")).value_or(1.0);
    if (!std::isfinite(strokeWidth))
        return std::nullopt;
    if (strokeEnabled && (strokeWidth < 0 || strokeWidth > kMaxSide))
        return std::nullopt;

    QRectF bounds = path.boundingRect();
    if (strokeEnabled) {
        const double grow = std::ceil(strokeWidth / 2.0 + 1.0);
        bounds = bounds.adjusted(-grow, -grow, grow, grow);
    }
    if (!std::isfinite(bounds.left()) || !std::isfinite(bounds.top()) || !std::isfinite(bounds.width())
        || !std::isfinite(bounds.height()))
        return std::nullopt;
    if (std::max(bounds.width(), bounds.height()) > kMaxSide)
        return std::nullopt;
    if (bounds.width() * bounds.height() > double(std::max<qint64>(0, remainingPixels)))
        return std::nullopt;

    const QRect box = bounds.toAlignedRect();
    if (box.width() < 1 || box.height() < 1)
        return std::nullopt;
    QImage pixels(box.size(), QImage::Format_RGBA8888);
    pixels.fill(Qt::transparent);
    {
        QPainter painter(&pixels);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.translate(-QPointF(box.topLeft()));
        QPainterPath scaled = path;
        if (fillEnabled && fill) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(*fill);
            painter.drawPath(scaled);
        }
        if (strokeEnabled && stroke) {
            QPen pen(*stroke, strokeWidth);
            pen.setJoinStyle(Qt::MiterJoin);
            pen.setCapStyle(Qt::FlatCap);
            pen.setMiterLimit(10);
            painter.setPen(pen);
            painter.setBrush(Qt::NoBrush);
            painter.drawPath(scaled);
        }
        painter.end();
    }
    PsdRasterShape shape;
    shape.pixels = pixels;
    shape.bounds = QRectF(box);
    return shape;
}
bool hasPsdVectorMask(const QHash<QByteArray, QByteArray> &extra)
{
    return extra.contains(QByteArray("vmsk")) || extra.contains(QByteArray("vsms"));
}

std::optional<PsdLiveShape> psdLiveShape(const QHash<QByteArray, QByteArray> &extra, QSize canvas,
                                         qint64 remainingPixels)
{
    const auto stroke = extra.constFind(QByteArray("vstk"));
    const auto fill = extra.constFind(QByteArray("SoCo"));
    const bool fillEnabled = stroke != extra.constEnd() ? boolValue(stroke.value(), QByteArray("fillEnabled")).value_or(false)
                                                        : fill != extra.constEnd();
    const bool strokeEnabled = stroke != extra.constEnd()
        ? boolValue(stroke.value(), QByteArray("strokeEnabled")).value_or(false)
        : false;
    if (!fillEnabled || fill == extra.constEnd())
        return std::nullopt;
    const auto color = fillColor(fill.value());
    if (!color)
        return std::nullopt;

    std::optional<Origination> origin;
    if (const auto record = extra.constFind(QByteArray("vogk")); record != extra.constEnd())
        origin = originationFrom(record.value());
    if (!origin) {
        const auto mask = extra.constFind(QByteArray("vmsk")) != extra.constEnd() ? extra.constFind(QByteArray("vmsk"))
                                                                                  : extra.constFind(QByteArray("vsms"));
        if (mask != extra.constEnd())
            origin = sharpRectFrom(mask.value(), canvas);
    }
    if (!origin)
        return std::nullopt;

    // A stroke this build does not draw, and one that is not a size at all.
    QStringList notes;
    if (strokeEnabled) {
        const double width = stroke != extra.constEnd()
            ? unitValue(stroke.value(), QByteArray("strokeStyleLineWidth")).value_or(1.0)
            : 1.0;
        if (!std::isfinite(width) || width < 0 || width > kMaxSide)
            return std::nullopt;
        notes.append(QStringLiteral("The Photoshop stroke is not supported on shape layers and was omitted."));
    }

    QRectF bounds = origin->bounds;
    if (!std::isfinite(bounds.left()) || !std::isfinite(bounds.top()))
        return std::nullopt;
    const double side = std::max(bounds.width(), bounds.height());
    if (!std::isfinite(side) || side > kMaxSide)
        return std::nullopt;
    if (bounds.width() * bounds.height() > double(remainingPixels))
        return std::nullopt;

    PsdLiveShape live;
    live.style.kind = origin->kind;
    live.style.color = *color;
    live.style.cornerRadius = origin->cornerRadius;
    live.bounds = bounds;
    live.notes = notes;
    live.notes.append(origin->notes);
    return live;
}

} // namespace comp
