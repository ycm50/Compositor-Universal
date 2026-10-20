#include "Tiles.h"

#include <QPainter>

namespace comp {
namespace {

QImage asPremultiplied(const QImage &image)
{
    if (image.isNull())
        return image;
    if (image.format() == QImage::Format_RGBA8888_Premultiplied)
        return image;
    return image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
}

} // namespace

TiledImage::TiledImage(const QImage &base)
    : m_base(asPremultiplied(base))
{
}

void TiledImage::addPatch(const QRect &rect, const QImage &pixels)
{
    if (m_base.isNull() || pixels.isNull())
        return;
    const QRect clipped = rect.intersected(m_base.rect());
    if (clipped.isEmpty())
        return;
    QImage patch = asPremultiplied(pixels);
    if (patch.size() != clipped.size()) {
        // A patch that does not line up is taken from where it was cut, not stretched.
        patch = patch.copy(QRect(QPoint(0, 0), clipped.size()));
    }
    if (patch.isNull() || patch.size() != clipped.size())
        return;
    m_patches.append(TilePatch{clipped, patch});
}

QImage TiledImage::composite() const
{
    if (m_base.isNull() || m_patches.isEmpty())
        return m_base;
    QImage result = m_base.copy();
    QPainter painter(&result);
    // A patch is the finished content of its rectangle, so it replaces what was there rather than
    // blending with it: that is what lets an erasing dab carry its holes.
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    for (const TilePatch &patch : m_patches)
        painter.drawImage(patch.rect.topLeft(), patch.pixels);
    painter.end();
    return result;
}

void TiledImage::flatten()
{
    if (m_patches.isEmpty())
        return;
    m_base = composite();
    m_patches.clear();
}

void TiledImage::clear()
{
    m_base = QImage();
    m_patches.clear();
}

} // namespace comp
