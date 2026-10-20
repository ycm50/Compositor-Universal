#pragma once
//
// A layer's pixels as a base image plus replacement tiles, the way a live stroke is kept: painting
// a dab replaces a small rectangle, so recording the rectangles costs a fraction of copying the
// whole layer for every dab.
//
// The rule the original tests hold this to is that a tiled layer looks exactly like the same
// pixels drawn as one image, while the stroke is live and after it is committed. `composite()` is
// therefore defined as "draw the base, then draw each patch in order", and `flatten()` folds the
// patches in without changing a single pixel.

#include <QImage>
#include <QRect>
#include <QVector>

namespace comp {

/// One replaced rectangle: `rect` in the image's own pixels, `pixels` exactly that size, holding
/// the finished content of that rectangle (base plus the stroke), not something to blend in.
struct TilePatch {
    QRect rect;
    QImage pixels; // premultiplied, the size of `rect`
};

class TiledImage {
public:
    TiledImage() = default;
    explicit TiledImage(const QImage &base);

    bool isEmpty() const { return m_base.isNull(); }
    QSize size() const { return m_base.size(); }
    const QImage &base() const { return m_base; }
    const QVector<TilePatch> &patches() const { return m_patches; }

    /// Replaces `rect` with `pixels` (clipped to the image). Nothing is recorded for an empty rect.
    void addPatch(const QRect &rect, const QImage &pixels);

    /// The base with every patch drawn over it, in order. Premultiplied, like the base.
    QImage composite() const;

    /// Folds the patches into the base and drops them; the composite does not change.
    void flatten();

    /// Drops everything, the way clearing a layer does.
    void clear();

private:
    QImage m_base;
    QVector<TilePatch> m_patches;
};

} // namespace comp
