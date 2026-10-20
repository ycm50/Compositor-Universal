#pragma once
//
// The scopes a develop sheet draws: a waveform of the picture's levels column by column, and a vector
// scope of its hue against saturation.
//
// Both are counts, not pictures: what is drawn is the panel's business, and keeping the maths here
// means it can be asserted without a window. A pixel counts by its coverage, so a half-covered edge
// contributes half, and a clear pixel contributes nothing — the same rule the histogram uses.

#include <QImage>
#include <QVector>

#include <array>

namespace comp {

/// A waveform: for each of `columns` slices of the picture, how many pixels sit at each of the 256
/// levels of each channel. Counts are laid out slice by slice, level 0 first.
struct WaveformScope {
    int columns = 0;
    QVector<quint32> red, green, blue;
    quint32 total = 0;
    /// The count at a slice and level, or zero when either is out of range.
    quint32 at(const QVector<quint32> &channel, int column, int level) const;
};

/// The waveform of `image`, `columns` slices across. `mask` (8-bit gray, same size) weights the
/// pixels where a selection is partial.
WaveformScope waveformScope(const QImage &image, int columns, const QImage *mask = nullptr);

/// One slice of the waveform as a scope panel reads it: the 256 level counts of each channel in the
/// slice, the count the slice holds, and the mean level of each channel in 0..255.
struct WaveformColumn {
    std::array<quint32, 256> red{}, green{}, blue{};
    double redMean = 0, greenMean = 0, blueMean = 0;
    quint32 total = 0;
};

/// The waveform of `image` split into `columns` slices, one struct per slice. This is the same
/// counting `waveformScope` does, sorted by slice and carrying the means a readout prints, so a
/// caller that asks about columns rather than bins does not have to walk the flat vectors.
struct WaveformColumns {
    int columns = 0;
    QVector<WaveformColumn> slices;
    quint32 total = 0;
};

/// The waveform columns of `image`, `columns` slices across. Nothing in, nothing out: a null image or
/// a `columns` below one gives a result with `columns == 0`.
WaveformColumns waveformColumns(const QImage &image, int columns);

/// The numbers a levels readout prints, all of them computable from the picture alone:
/// per-channel pixel counts in each of the 256 levels, the mean level of each channel in 0..255, and
/// how many pixels are clipped at either end. A pixel is near white when any channel reaches
/// `clipThreshold` (and near black when any channel falls to its mirror, 1 - `clipThreshold`); that
/// is the rule `clippingWarning` marks, so the counts agree with what it draws. A pixel is counted
/// once, whichever channel clipped it.
struct HistogramSummary {
    std::array<quint32, 256> red{}, green{}, blue{};
    double redMean = 0, greenMean = 0, blueMean = 0;
    quint32 nearWhite = 0, nearBlack = 0;
    quint32 total = 0;
};

/// The histogram summary of `image`. Clear pixels are not part of the picture.
HistogramSummary histogramSummary(const QImage &image, double clipThreshold = 0.98);

/// A vector scope: hue around the circle and saturation out from the centre, binned into a
/// `size` by `size` square. Counts are row by row from the top.
struct VectorScope {
    int size = 0;
    QVector<quint32> cells;
    quint32 total = 0;
    /// The count at a cell, or zero when out of range.
    quint32 at(int x, int y) const;
};

/// The vector scope of `image`, `size` bins across; `mask` weights it as the waveform's does.
VectorScope vectorScope(const QImage &image, int size, const QImage *mask = nullptr);

/// One sample of the vector scope's cloud, in signed BT.601 chroma over 0..1 levels:
///
///     U = Cb = 0.5 B - 0.168736 R - 0.331264 G
///     V = Cr = 0.5 R - 0.418688 G - 0.081312 B
///
/// Gray gives U = V = 0, a full red gives (U, V) = (-0.1687, 0.5) and a full blue (0.5, -0.1687), so
/// the components run from -0.5 to 0.5 and the sign of each says which side of the wheel a hue is
/// on. `coverage` is how much of the pixel the sample stands for, 0..1.
struct VectorScopePoint {
    double u = 0;
    double v = 0;
    double coverage = 0;
};

/// The cloud of `image` as at most `maxSamples` points, taken at an even stride across the picture
/// so a small sample still describes all of it. `total` is how many pixels the picture holds, so a
/// caller can tell a full cloud from a thinned one.
struct VectorScopeCloud {
    QVector<VectorScopePoint> points;
    quint32 total = 0;
};

/// The vector scope cloud of `image`, sampled at most `maxSamples` times. A `maxSamples` below one,
/// or a null image, gives an empty cloud.
VectorScopeCloud vectorScopeCloud(const QImage &image, int maxSamples);

/// The picture with the levels a warning is for marked: a pixel with any channel at or above
/// `threshold` turns the warning color (near white), one at or below `1 - threshold` gets the other
/// (near black). Coverage is kept, so the marks follow the picture's own shape. This is what Camera
/// Raw's clipping warning does, and what tells a person whether a slider has pushed tones out of range.
QImage clippingWarning(const QImage &image, double threshold = 0.98);

} // namespace comp
