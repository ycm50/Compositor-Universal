#pragma once
//
// Where a click on a slider's track puts the knob, and how the navigator's zoom slider maps.
//
// The original hooks AppKit so that a press on the track sets the value whose knob is centred under
// the pointer before the slider starts tracking: the knob lands where it was clicked instead of
// gliding there. The arithmetic is the same on every platform, so it lives here and the window
// installs a style that asks for it.

#include <QColor>
#include <QPointF>
#include <QRectF>
#include <QVector>

namespace comp {

/// The value a linear slider takes when its track is clicked at `clickX`: the fraction of the
/// travel (the track minus the knob) the click lies along, clamped to the ends.
double sliderValueAtTrackClick(double clickX, double trackLeft, double trackWidth, double knobWidth,
                               double minimum, double maximum);

/// The ends of the navigator's zoom slider: one percent to eight hundred, geometrically spaced so
/// the middle of the slider is the geometric mean rather than four hundred percent.
constexpr double kNavigatorMinZoom = 0.01;
constexpr double kNavigatorMaxZoom = 8.0;

/// The zoom a slider `fraction` (0 to 1) stands for, and the fraction a zoom sits at.
double zoomForSliderFraction(double fraction);
double sliderFractionForZoom(double zoom);

/// The colours a slider's track runs through, left to right: what the RAW panel and the colour
/// balance sliders show behind their knobs. `Plain` has none, and a luminance track takes the colour
/// it is balancing toward.
enum class TrackKind { Plain, Temperature, Tint, Chroma, Luminance, CyanRed, MagentaGreen, YellowBlue };

QVector<QColor> trackColors(TrackKind kind, double luminance = 120);

/// True when a press at `point` is on the knob rather than on the track behind it: a double click
/// there resets the slider, and on the track it must not.
bool isOnKnob(const QRectF &knob, const QPointF &point, double slack = 0);

} // namespace comp
