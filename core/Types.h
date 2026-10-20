#pragma once
//
// The value types the whole editor shares: the blend modes Photoshop ships (in its own
// order), how a layer is sampled when scaled, and where a layer sits on the document.
//
// These mirror ProjectLayerRecord and LayerTransform in the Swift original, including the
// JSON spellings, so a manifest written by either build reads the same in the other.

#include <QColor>
#include <QPointF>
#include <QSizeF>
#include <QString>
#include <QStringView>
#include <QTransform>

#include <array>
#include <cmath>
#include <optional>
#include <vector>

namespace comp {

/// Photoshop's blend modes, in the order its menu lists them. The string each one is
/// saved under is the same one the Swift build writes.
enum class BlendMode : int {
    Normal = 0,
    Darken, Multiply, ColorBurn, LinearBurn,
    Lighten, Screen, ColorDodge, LinearDodge,
    Overlay, SoftLight, HardLight, VividLight, LinearLight, PinLight, HardMix,
    Difference, Exclusion, Subtract, Divide,
    Hue, Saturation, Color, Luminosity,
};

inline constexpr int kBlendModeCount = 24;

/// The saved name, as Photoshop and the original manifest spell it.
QString blendModeName(BlendMode mode);

/// The mode a saved name stands for; nothing for a name this build does not know.
std::optional<BlendMode> blendModeFromName(QStringView name);

/// The menu's grouping: a divider between each of these runs.
const std::vector<std::vector<BlendMode>> &blendModeGroups();

/// Whether the mode mixes the channels of one pixel only. Hue, Saturation, Color and
/// Luminosity look at all three channels together and take the non-separable path.
bool isSeparable(BlendMode mode);

/// How a layer's pixels are resampled when its transform scales them.
/// The shapes the Shape tool draws.
/// `Line` runs from the box's top left corner to its bottom right one, and is always stroked: a
/// filled line would have nothing to see.
enum class ShapeKind { Rectangle, RoundedRectangle, Ellipse, Line };

/// What a live shape layer draws, kept so the shape can be drawn again at a new size: its radius is
/// in document pixels, whatever size the layer is scaled to, so a corner keeps its radius instead of
/// stretching.
struct ShapeStyle {
    ShapeKind kind = ShapeKind::Rectangle;
    QColor color{ 0, 0, 0 };
    double cornerRadius = 0;
    bool smoothing = false;

    bool operator==(const ShapeStyle &other) const
    {
        return kind == other.kind && color == other.color && cornerRadius == other.cornerRadius
            && smoothing == other.smoothing;
    }
};
/// How a text layer's lines sit in the space they are laid out in.
enum class TextAlign : int { Left = 0, Center, Right };

QString shapeKindName(ShapeKind kind);
std::optional<ShapeKind> shapeKindFromName(QStringView name);

QString textAlignName(TextAlign align);
std::optional<TextAlign> textAlignFromName(QStringView name);

enum class Sampling : int { Nearest = 0, Smooth, High };

QString samplingName(Sampling sampling);
std::optional<Sampling> samplingFromName(QStringView name);

/// Unrotated bounds in document pixels; rotation is clockwise around their center.
struct Transform {
    QPointF origin{0, 0};
    QSizeF size{1, 1};
    double rotation = 0;
    bool flipX = false;
    bool flipY = false;
    Sampling sampling = Sampling::High;

    QPointF center() const { return origin + QPointF(size.width() / 2, size.height() / 2); }
    double radians() const;
    bool isValid() const;

    /// The unit square's corners, in document space, clockwise from the top-left.
    std::array<QPointF, 4> corners() const;

    /// Maps the layer's own pixels — (0,0) to (width,height), y down like the document —
    /// into document space, applying rotation and flips about the center.
    QTransform localToDocument() const;

    /// This transform's rectangle in document space, axis-aligned.
    QRectF documentBounds() const;

    /// True when a document-space point falls inside the rectangle, rotation and flips included.
    bool contains(const QPointF &documentPoint) const;
};

} // namespace comp
