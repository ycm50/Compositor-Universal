#include "Sliders.h"

#include <algorithm>
#include <cmath>

namespace comp {

double sliderValueAtTrackClick(double clickX, double trackLeft, double trackWidth, double knobWidth,
                               double minimum, double maximum)
{
    // The knob's centre runs from half a knob in to half a knob from the end, so the travel is what
    // is left of the track: that is the same span the slider's own jump uses.
    const double travel = trackWidth - knobWidth;
    if (trackWidth <= 0 || travel <= 0 || maximum <= minimum)
        return minimum;
    const double fraction = std::clamp((clickX - trackLeft - knobWidth / 2.0) / travel, 0.0, 1.0);
    return minimum + fraction * (maximum - minimum);
}

double zoomForSliderFraction(double fraction)
{
    const double t = std::clamp(fraction, 0.0, 1.0);
    return kNavigatorMinZoom * std::pow(kNavigatorMaxZoom / kNavigatorMinZoom, t);
}

double sliderFractionForZoom(double zoom)
{
    if (zoom <= kNavigatorMinZoom)
        return 0.0;
    if (zoom >= kNavigatorMaxZoom)
        return 1.0;
    return std::log(zoom / kNavigatorMinZoom) / std::log(kNavigatorMaxZoom / kNavigatorMinZoom);
}

QVector<QColor> trackColors(TrackKind kind, double luminance)
{
    switch (kind) {
    case TrackKind::Temperature:
        // Cool blue on the left, warm yellow on the right, the way a temperature slider reads.
        return { QColor(60, 90, 200), QColor(230, 190, 90) };
    case TrackKind::Tint:
        return { QColor(90, 190, 110), QColor(190, 110, 170) };
    case TrackKind::Chroma:
        return { QColor(150, 150, 150), QColor(220, 60, 60) };
    case TrackKind::Luminance: {
        // The colour it balances toward, at the hue it is given.
        const double hue = std::clamp(luminance, 0.0, 360.0);
        return { QColor(150, 150, 150), QColor::fromHsvF(hue / 360.0, 0.85, 0.9) };
    }
    case TrackKind::CyanRed:
        return { QColor(60, 190, 220), QColor(220, 60, 60) };
    case TrackKind::MagentaGreen:
        return { QColor(190, 60, 190), QColor(60, 190, 80) };
    case TrackKind::YellowBlue:
        return { QColor(230, 220, 70), QColor(60, 90, 220) };
    case TrackKind::Plain:
        break;
    }
    return {};
}

bool isOnKnob(const QRectF &knob, const QPointF &point, double slack)
{
    return knob.adjusted(-slack, -slack, slack, slack).contains(point);
}
} // namespace comp
