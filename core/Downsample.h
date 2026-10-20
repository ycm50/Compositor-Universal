#pragma once
//
// Sharp reductions of layer images: a chain of halved copies, so a draw only ever asks the painter
// for the last reduction of at most 2x instead of shrinking an image 8x in one step.
//
// The original builds this chain with vImage's Lanczos filter. This build averages each 2x2 block
// instead: no ringing to clamp, and the alignment the tiling relies on is exact — level k pixel i
// covers source pixels i*2^k ..< (i+1)*2^k, for every k.

#include <QHash>
#include <QImage>

namespace comp {

class DownsampleCache {
public:
    /// Past this many halvings the painter does the rest itself.
    static constexpr int kMaxLevel = 6;

    /// Halvings to draw from when an image lands `factor` output pixels per image pixel: the most
    /// that still leave the copy at least that large, zero from half size up.
    static int levelFor(double factor);

    /// Exactly half the size, rounded up. Odd last row or column averages what is there.
    static QImage halve(const QImage &image);

    /// `image` reduced by `level` halvings, and how many were applied (fewer if the image is tiny).
    QImage imageAt(const QImage &image, int level);

    /// What to draw when `image` lands `factor` output pixels per image pixel.
    QImage image(const QImage &image, double factor);

    /// Pixels of halved copies kept; the least recently used are dropped past this.
    void setPixelBudget(qint64 pixels);
    qint64 keptPixels() const;
    void clear();

private:
    struct Entry {
        QVector<QImage> levels;
        quint64 lastUse = 0;
    };

    QHash<qint64, Entry> m_entries;
    quint64 m_clock = 0;
    qint64 m_budget = qint64(512) * 1'000'000;
};

} // namespace comp
