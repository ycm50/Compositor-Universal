#pragma once
//
// The RGB point curve: control points a person drags, and the tone curve they mean.
//
// Camera Raw's curve is monotone and has fixed ends: dragging a point never makes the curve go back on
// itself, and black stays black. The interpolation here is the monotone cubic one (Fritsch and
// Carlson), which is what keeps that promise — a plain cubic would overshoot between widely spaced
// points and put a kink in a gradient.

#include <QColor>
#include <QImage>
#include <QPointF>
#include <QVector>

#include <array>

namespace comp {

/// A curve's 256-entry lookup, in 0…255 steps.
using CurveTable = std::array<quint8, 256>;

/// The table a list of control points stands for, in a 0…1 domain with a 0…1 range. Points are sorted
/// by x and clamped into the square; an empty or single-point list is the identity. The ends are
/// pinned, so the curve always starts at black and finishes at white.
CurveTable curveTable(const QVector<QPointF> &points);

/// Applies a curve table to straight RGBA8888 pixels, leaving alpha alone.
void applyCurve(QImage &pixels, const CurveTable &table);

/// The presets the original offers beside a dragged curve.
enum class CurvePreset { Linear, MediumContrast, StrongContrast };

/// The control points a preset stands for.
QVector<QPointF> curvePresetPoints(CurvePreset preset);

} // namespace comp
