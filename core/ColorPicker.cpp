#include "ColorPicker.h"

#include <array>
#include <cmath>

#include <QVector>

namespace comp {

namespace {

int hexDigit(QChar character)
{
    const char16_t code = character.unicode();
    if (code >= u'0' && code <= u'9')
        return int(code - u'0');
    if (code >= u'a' && code <= u'f')
        return int(code - u'a') + 10;
    if (code >= u'A' && code <= u'F')
        return int(code - u'A') + 10;
    return -1;
}

} // namespace

std::optional<PaletteColor> PaletteColor::fromHex(const QString &text)
{
    QString body = text.trimmed();
    if (body.startsWith(QLatin1Char('#')))
        body = body.mid(1);
    if (body.size() != 3 && body.size() != 6)
        return std::nullopt;

    QVector<int> digits;
    digits.reserve(body.size());
    for (const QChar character : body) {
        const int value = hexDigit(character);
        if (value < 0)
            return std::nullopt;
        digits.push_back(value);
    }

    // The shorthand doubles each digit: "0f0" is "00ff00".
    std::array<int, 3> channels{ 0, 0, 0 };
    if (digits.size() == 3) {
        for (int i = 0; i < 3; ++i)
            channels[i] = digits[i] * 16 + digits[i];
    } else {
        for (int i = 0; i < 3; ++i)
            channels[i] = digits[i * 2] * 16 + digits[i * 2 + 1];
    }

    PaletteColor color;
    color.red = channels[0] / 255.0;
    color.green = channels[1] / 255.0;
    color.blue = channels[2] / 255.0;
    color.alpha = 1.0;
    return color;
}

QString PaletteColor::hex() const
{
    const auto byte = [](double value) {
        const double scaled = std::clamp(value, 0.0, 1.0) * 255.0;
        return int(std::lround(scaled));
    };
    return QStringLiteral("%1%2%3")
        .arg(byte(red), 2, 16, QLatin1Char('0'))
        .arg(byte(green), 2, 16, QLatin1Char('0'))
        .arg(byte(blue), 2, 16, QLatin1Char('0'))
        .toUpper();
}

PaletteColor PaletteColor::quantized() const
{
    const auto byte = [](double value) {
        return std::clamp(std::lround(std::clamp(value, 0.0, 1.0) * 255.0), 0L, 255L) / 255.0;
    };
    PaletteColor out;
    out.red = byte(red);
    out.green = byte(green);
    out.blue = byte(blue);
    out.alpha = byte(alpha);
    return out;
}

void PickerHSB::setRGB(const PaletteColor &color)
{
    const double maximum = std::max({ color.red, color.green, color.blue });
    const double minimum = std::min({ color.red, color.green, color.blue });
    const double delta = maximum - minimum;

    if (maximum <= 0.0) {
        // Black: neither hue nor saturation can be read off it, so both are kept and a steer back
        // out of black returns where the picker was.
        brightness = 0.0;
        return;
    }
    if (delta > 0.0) {
        const double sixth = 1.0 / 6.0;
        if (maximum == color.red)
            hue = std::fmod((color.green - color.blue) / delta * sixth + 1.0, 1.0);
        else if (maximum == color.green)
            hue = ((color.blue - color.red) / delta + 2.0) * sixth;
        else
            hue = ((color.red - color.green) / delta + 4.0) * sixth;
        hue = std::clamp(hue, 0.0, 1.0);
    }
    saturation = delta / maximum;
    brightness = maximum;
}

PaletteColor PickerHSB::rgb() const
{
    const double h = std::clamp(hue, 0.0, 1.0) * 6.0;
    const double s = std::clamp(saturation, 0.0, 1.0);
    const double v = std::clamp(brightness, 0.0, 1.0);
    const int sector = int(std::floor(h)) % 6;
    const double fraction = h - std::floor(h);
    const double p = v * (1.0 - s);
    const double q = v * (1.0 - s * fraction);
    const double t = v * (1.0 - s * (1.0 - fraction));

    PaletteColor color;
    color.alpha = 1.0;
    switch (sector) {
    case 0: color.red = v; color.green = t; color.blue = p; break;
    case 1: color.red = q; color.green = v; color.blue = p; break;
    case 2: color.red = p; color.green = v; color.blue = t; break;
    case 3: color.red = p; color.green = q; color.blue = v; break;
    case 4: color.red = t; color.green = p; color.blue = v; break;
    default: color.red = v; color.green = p; color.blue = q; break;
    }
    return color;
}

std::optional<PaletteColor> sampleComposite(const QImage &composite, const QPointF &canvasPoint)
{
    if (composite.isNull())
        return std::nullopt;
    // The point is where it looks: one point in is one pixel, so it is taken at its floor.
    const int x = int(std::floor(canvasPoint.x()));
    const int y = int(std::floor(canvasPoint.y()));
    if (x < 0 || y < 0 || x >= composite.width() || y >= composite.height())
        return std::nullopt;
    const QColor color = composite.pixelColor(x, y);
    PaletteColor sampled;
    sampled.red = color.redF();
    sampled.green = color.greenF();
    sampled.blue = color.blueF();
    sampled.alpha = color.alphaF();
    return sampled;
}

} // namespace comp
