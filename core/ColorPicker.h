#pragma once
//
// Picking a color: the hex a person types, the HSB a person steers, and the pixel they sample.
//
// The original keeps a small palette color (0 to 1 channels) that knows how to parse and print hex,
// a picker that holds HSB so a grey does not lose the hue it was steered with, and a sample of the
// composited document. All three are arithmetic, so they live here and the dock in the window
// drives them.

#include <QImage>
#include <QPointF>
#include <QString>

#include <algorithm>
#include <optional>

namespace comp {

/// One color, channels 0 to 1, as the original's PaletteColor keeps them.
struct PaletteColor {
    double red = 0.0;
    double green = 0.0;
    double blue = 0.0;
    double alpha = 1.0;

    /// "#RRGGBB" or the shorthand "#RGB", with or without the hash and around whitespace; uppercase
    /// out. Nil when it is not a color at all.
    static std::optional<PaletteColor> fromHex(const QString &text);
    QString hex() const;

    /// The channels rounded to the 8-bit values an image holds.
    PaletteColor quantized() const;

    bool operator==(const PaletteColor &other) const
    {
        return std::abs(red - other.red) < 1e-9 && std::abs(green - other.green) < 1e-9
            && std::abs(blue - other.blue) < 1e-9 && std::abs(alpha - other.alpha) < 1e-9;
    }
};

/// A picker's HSB. Hue stays put when the color goes grey or black, so steering back out of grey
/// returns to the color that was there rather than to red.
struct PickerHSB {
    double hue = 0.0;        ///< 0 to 1, around the wheel
    double saturation = 0.0; ///< 0 to 1
    double brightness = 0.0; ///< 0 to 1

    PickerHSB() = default;
    explicit PickerHSB(const PaletteColor &color) { setRGB(color); }

    /// Adopts `color`. A color with no hue of its own (grey or black) leaves the hue alone; only
    /// black, where saturation is undefined too, leaves that alone as well.
    void setRGB(const PaletteColor &color);
    PaletteColor rgb() const;
};

/// The composited document's color at a point in canvas coordinates (top-left origin). Nil when the
/// point is outside the document. Alpha is carried through rather than flattened.
std::optional<PaletteColor> sampleComposite(const QImage &composite, const QPointF &canvasPoint);

} // namespace comp
