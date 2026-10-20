#pragma once
//
// Reading a Photoshop shape layer: its vector mask (`vmsk`/`vsms`), the shape it originated as
// (`vogk`) and its fill and stroke (`SoCo`/`vstk`).
//
// What comes back is what a live shape layer can hold: the kind, the fill color and, for a rounded
// rectangle, its corner radius. A stroke is reported rather than drawn, and a shape whose size would
// be unreasonable comes back unsupported instead of as a layer nobody can draw.

#include "Shapes.h"
#include "Types.h"

#include <QByteArray>
#include <QHash>
#include <QImage>
#include <QPainterPath>
#include <QRectF>
#include <QSize>
#include <QStringList>

#include <optional>

namespace comp {

/// A shape layer the file holds, ready to become a live shape: its style, where it sits and what had
/// to be left out of it.
struct PsdLiveShape {
    ShapeStyle style;
    QRectF bounds;
    QStringList notes;
};

/// True when a layer's additional information carries a vector mask, which is what makes it a shape.
bool hasPsdVectorMask(const QHash<QByteArray, QByteArray> &extra);

/// Reads a shape layer's extras as a live shape, or nothing when they are not one this build can
/// keep. `remainingPixels` is what the import has left to spend on layer pixels.
std::optional<PsdLiveShape> psdLiveShape(const QHash<QByteArray, QByteArray> &extra, QSize canvas,
                                         qint64 remainingPixels);

/// The path a Photoshop vector mask holds: records of anchors with their incoming and outgoing
/// tangents, in 8.24 fractions of the canvas. Empty when there is no path in it.
QPainterPath psdVectorPath(const QByteArray &mask, QSize canvas);

/// A shape drawn from its path rather than kept live: the pixels its fill and stroke make, where they
/// sit, and what was left out.
struct PsdRasterShape {
    QImage pixels; // straight RGBA8888
    QRectF bounds;
    QStringList notes;
};

/// Draws the shape a vector mask outlines with the fill and stroke its extras give, for a shape that
/// cannot be a live one (an arbitrary path). Nothing when there is no path, nothing to draw it with,
/// or a size the import cannot afford.
std::optional<PsdRasterShape> psdRasterShape(const QHash<QByteArray, QByteArray> &extra, QSize canvas,
                                             qint64 remainingPixels);

} // namespace comp
