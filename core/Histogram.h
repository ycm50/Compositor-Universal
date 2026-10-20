#pragma once
//
// The histogram a scopes panel and a levels readout are drawn from: how many pixels of the picture
// fall in each of the 256 steps of each channel, and of the luminance over them.

#include <QImage>

#include <array>

namespace comp {

struct Histogram {
    std::array<quint32, 256> red{};
    std::array<quint32, 256> green{};
    std::array<quint32, 256> blue{};
    std::array<quint32, 256> luminance{};
    /// How many pixels were counted, which is what the bars are scaled by.
    quint32 total = 0;
};

/// Counts the picture's pixels by channel and luminance. Where `mask` (8-bit gray, the same size) is
/// partial the pixel counts for that much of itself, so a selection's histogram is of the selection.
Histogram histogramOf(const QImage &image, const QImage *mask = nullptr);

} // namespace comp
