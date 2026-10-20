#include "Types.h"

#include <algorithm>
#include <QRectF>

namespace comp {
namespace {

constexpr double kPi = 3.14159265358979323846;

struct BlendModeName {
    BlendMode mode;
    const char *name;
};

// Order and spelling come from the original app's LayerBlendMode enum.
constexpr BlendModeName kBlendModeNames[] = {
    {BlendMode::Normal, "Normal"},
    {BlendMode::Darken, "Darken"},
    {BlendMode::Multiply, "Multiply"},
    {BlendMode::ColorBurn, "Color Burn"},
    {BlendMode::LinearBurn, "Linear Burn"},
    {BlendMode::Lighten, "Lighten"},
    {BlendMode::Screen, "Screen"},
    {BlendMode::ColorDodge, "Color Dodge"},
    {BlendMode::LinearDodge, "Linear Dodge (Add)"},
    {BlendMode::Overlay, "Overlay"},
    {BlendMode::SoftLight, "Soft Light"},
    {BlendMode::HardLight, "Hard Light"},
    {BlendMode::VividLight, "Vivid Light"},
    {BlendMode::LinearLight, "Linear Light"},
    {BlendMode::PinLight, "Pin Light"},
    {BlendMode::HardMix, "Hard Mix"},
    {BlendMode::Difference, "Difference"},
    {BlendMode::Exclusion, "Exclusion"},
    {BlendMode::Subtract, "Subtract"},
    {BlendMode::Divide, "Divide"},
    {BlendMode::Hue, "Hue"},
    {BlendMode::Saturation, "Saturation"},
    {BlendMode::Color, "Color"},
    {BlendMode::Luminosity, "Luminosity"},
};

} // namespace

QString blendModeName(BlendMode mode)
{
    for (const auto &entry : kBlendModeNames) {
        if (entry.mode == mode)
            return QString::fromLatin1(entry.name);
    }
    return QStringLiteral("Normal");
}

std::optional<BlendMode> blendModeFromName(QStringView name)
{
    for (const auto &entry : kBlendModeNames) {
        if (name == QLatin1StringView(entry.name))
            return entry.mode;
    }
    return std::nullopt;
}

const std::vector<std::vector<BlendMode>> &blendModeGroups()
{
    static const std::vector<std::vector<BlendMode>> groups = {
        {BlendMode::Normal},
        {BlendMode::Darken, BlendMode::Multiply, BlendMode::ColorBurn, BlendMode::LinearBurn},
        {BlendMode::Lighten, BlendMode::Screen, BlendMode::ColorDodge, BlendMode::LinearDodge},
        {BlendMode::Overlay, BlendMode::SoftLight, BlendMode::HardLight, BlendMode::VividLight,
         BlendMode::LinearLight, BlendMode::PinLight, BlendMode::HardMix},
        {BlendMode::Difference, BlendMode::Exclusion, BlendMode::Subtract, BlendMode::Divide},
        {BlendMode::Hue, BlendMode::Saturation, BlendMode::Color, BlendMode::Luminosity},
    };
    return groups;
}

bool isSeparable(BlendMode mode)
{
    switch (mode) {
    case BlendMode::Hue:
    case BlendMode::Saturation:
    case BlendMode::Color:
    case BlendMode::Luminosity:
        return false;
    default:
        return true;
    }
}

QString shapeKindName(ShapeKind kind)
{
    switch (kind) {
    case ShapeKind::RoundedRectangle:
        return QStringLiteral("rounded");
    case ShapeKind::Ellipse:
        return QStringLiteral("ellipse");
    case ShapeKind::Line:
        return QStringLiteral("line");
    case ShapeKind::Rectangle:
        break;
    }
    return QStringLiteral("rectangle");
}

std::optional<ShapeKind> shapeKindFromName(QStringView name)
{
    if (name == QLatin1String("rectangle"))
        return ShapeKind::Rectangle;
    if (name == QLatin1String("rounded"))
        return ShapeKind::RoundedRectangle;
    if (name == QLatin1String("ellipse"))
        return ShapeKind::Ellipse;
    if (name == QLatin1String("line"))
        return ShapeKind::Line;
    return std::nullopt;
}
QString textAlignName(TextAlign align)
{
    switch (align) {
    case TextAlign::Center:
        return QStringLiteral("center");
    case TextAlign::Right:
        return QStringLiteral("right");
    case TextAlign::Left:
        break;
    }
    return QStringLiteral("left");
}

std::optional<TextAlign> textAlignFromName(QStringView name)
{
    if (name == QLatin1String("left"))
        return TextAlign::Left;
    if (name == QLatin1String("center"))
        return TextAlign::Center;
    if (name == QLatin1String("right"))
        return TextAlign::Right;
    return std::nullopt;
}
QString samplingName(Sampling sampling)
{
    switch (sampling) {
    case Sampling::Nearest: return QStringLiteral("Nearest");
    case Sampling::Smooth: return QStringLiteral("Smooth");
    case Sampling::High: return QStringLiteral("High quality");
    }
    return QStringLiteral("High quality");
}

std::optional<Sampling> samplingFromName(QStringView name)
{
    if (name == QLatin1StringView("Nearest"))
        return Sampling::Nearest;
    if (name == QLatin1StringView("Smooth"))
        return Sampling::Smooth;
    if (name == QLatin1StringView("High quality"))
        return Sampling::High;
    return std::nullopt;
}

double Transform::radians() const
{
    return std::fmod(rotation, 360.0) * kPi / 180.0;
}

bool Transform::isValid() const
{
    const double values[] = {origin.x(), origin.y(), size.width(), size.height(), rotation};
    for (double value : values) {
        if (!std::isfinite(value))
            return false;
    }
    // The original allows up to 300,000 a side and a million from the origin.
    return size.width() >= 1 && size.width() <= 300'000 && size.height() >= 1 && size.height() <= 300'000
        && std::abs(origin.x()) <= 1'000'000 && std::abs(origin.y()) <= 1'000'000;
}

QTransform Transform::localToDocument() const
{
    QTransform matrix;
    matrix.translate(center().x(), center().y());
    matrix.rotate(rotation);
    matrix.scale(flipX ? -1 : 1, flipY ? -1 : 1);
    matrix.translate(-size.width() / 2, -size.height() / 2);
    return matrix;
}

bool Transform::contains(const QPointF &documentPoint) const
{
    if (size.width() <= 0 || size.height() <= 0)
        return false;
    bool invertible = false;
    const QTransform inverse = localToDocument().inverted(&invertible);
    if (!invertible)
        return false;
    // The point is inside when its place in the layer's own pixels is inside the pixel rectangle.
    const QPointF local = inverse.map(documentPoint);
    return local.x() >= 0.0 && local.y() >= 0.0 && local.x() <= size.width() && local.y() <= size.height();
}
std::array<QPointF, 4> Transform::corners() const
{
    const QTransform matrix = localToDocument();
    return {matrix.map(QPointF(0, 0)), matrix.map(QPointF(size.width(), 0)),
            matrix.map(QPointF(size.width(), size.height())), matrix.map(QPointF(0, size.height()))};
}

QRectF Transform::documentBounds() const
{
    const auto points = corners();
    double left = points[0].x(), right = points[0].x();
    double top = points[0].y(), bottom = points[0].y();
    for (const QPointF &point : points) {
        left = std::min(left, point.x());
        right = std::max(right, point.x());
        top = std::min(top, point.y());
        bottom = std::max(bottom, point.y());
    }
    return QRectF(QPointF(left, top), QPointF(right, bottom));
}

} // namespace comp
