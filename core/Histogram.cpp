#include "Histogram.h"

#include <algorithm>
#include <cmath>

namespace comp {

Histogram histogramOf(const QImage &image, const QImage *mask)
{
    Histogram histogram;
    if (image.isNull())
        return histogram;
    const QImage source = image.format() == QImage::Format_RGBA8888
        ? image
        : image.convertToFormat(QImage::Format_RGBA8888);

    // The weights are fractions where a mask is partial, so they are summed as fractions and rounded
    // once at the end rather than at every pixel.
    std::array<double, 256> red{}, green{}, blue{}, luminance{};
    for (int y = 0; y < source.height(); ++y) {
        const uchar *line = source.constScanLine(y);
        const uchar *maskLine = mask && !mask->isNull() && y < mask->height() ? mask->constScanLine(y) : nullptr;
        for (int x = 0; x < source.width(); ++x) {
            const uchar *pixel = line + x * 4;
            if (pixel[3] == 0)
                continue;
            double weight = 1.0;
            if (maskLine && x < mask->width())
                weight = maskLine[x] / 255.0;
            if (weight <= 0)
                continue;
            // The luminance the eye reads, which is what a scopes readout shows behind the channels.
            const double luma = 0.2126 * pixel[0] + 0.7152 * pixel[1] + 0.0722 * pixel[2];
            const int lumaBin = std::clamp(int(std::lround(luma)), 0, 255);
            red[size_t(pixel[0])] += weight;
            green[size_t(pixel[1])] += weight;
            blue[size_t(pixel[2])] += weight;
            luminance[size_t(lumaBin)] += weight;
            ++histogram.total;
        }
    }
    for (size_t bin = 0; bin < 256; ++bin) {
        histogram.red[bin] = quint32(std::lround(red[bin]));
        histogram.green[bin] = quint32(std::lround(green[bin]));
        histogram.blue[bin] = quint32(std::lround(blue[bin]));
        histogram.luminance[bin] = quint32(std::lround(luminance[bin]));
    }
    return histogram;
}

} // namespace comp
