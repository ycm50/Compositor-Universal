#include "Downsample.h"

#include <algorithm>
#include <cmath>

namespace comp {

int DownsampleCache::levelFor(double factor)
{
    if (!(factor > 0.0) || factor >= 0.5)
        return 0;
    return std::min(kMaxLevel, int(std::floor(std::log2(1.0 / factor))));
}

QImage DownsampleCache::halve(const QImage &image)
{
    if (image.isNull())
        return image;
    const QImage source = image.format() == QImage::Format_RGBA8888_Premultiplied
        ? image
        : image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    const int width = (source.width() + 1) / 2;
    const int height = (source.height() + 1) / 2;
    QImage result(width, height, QImage::Format_RGBA8888_Premultiplied);
    for (int y = 0; y < height; ++y) {
        uchar *out = result.scanLine(y);
        const int top = y * 2;
        const int bottom = std::min(top + 1, source.height() - 1);
        const uchar *first = source.constScanLine(top);
        const uchar *second = source.constScanLine(bottom);
        for (int x = 0; x < width; ++x) {
            const int left = x * 2;
            const int right = std::min(left + 1, source.width() - 1);
            for (int channel = 0; channel < 4; ++channel) {
                // A 2x2 average of premultiplied values; the sum of four 8-bit values fits an int.
                const int total = int(first[left * 4 + channel]) + int(first[right * 4 + channel])
                    + int(second[left * 4 + channel]) + int(second[right * 4 + channel]);
                out[x * 4 + channel] = uchar((total + 2) / 4);
            }
        }
    }
    return result;
}

QImage DownsampleCache::imageAt(const QImage &image, int level)
{
    if (image.isNull() || level < 1)
        return image;
    const qint64 key = qint64(image.cacheKey());
    ++m_clock;

    QVector<QImage> levels;
    // The key is QImage::cacheKey(), which only stays the same while the pixels do, so a repaint of
    // the image reuses the chain and an edit starts a new one.
    if (const auto found = m_entries.constFind(key); found != m_entries.constEnd())
        levels = found->levels;

    while (levels.size() < level) {
        const QImage &previous = levels.isEmpty() ? image : levels.last();
        if (previous.width() <= 1 && previous.height() <= 1)
            break;
        QImage next = halve(previous);
        if (next.isNull() || (next.width() == previous.width() && next.height() == previous.height()))
            break;
        levels.append(next);
    }
    if (levels.isEmpty())
        return image;

    Entry entry;
    entry.levels = levels;
    entry.lastUse = m_clock;
    m_entries.insert(key, entry);

    // Drop the least recently used copies until the rest fit the budget.
    qint64 total = 0;
    for (auto it = m_entries.constBegin(); it != m_entries.constEnd(); ++it) {
        for (const QImage &halved : it->levels)
            total += qint64(halved.width()) * halved.height();
    }
    while (total > m_budget && m_entries.size() > 1) {
        qint64 oldestKey = -1;
        quint64 oldestUse = ~quint64(0);
        for (auto it = m_entries.constBegin(); it != m_entries.constEnd(); ++it) {
            if (it.key() == key)
                continue;
            if (it->lastUse < oldestUse) {
                oldestUse = it->lastUse;
                oldestKey = it.key();
            }
        }
        if (oldestKey < 0)
            break;
        for (const QImage &halved : m_entries.value(oldestKey).levels)
            total -= qint64(halved.width()) * halved.height();
        m_entries.remove(oldestKey);
    }

    return levels.at(std::min(level, int(levels.size())) - 1);
}

QImage DownsampleCache::image(const QImage &image, double factor)
{
    return imageAt(image, levelFor(factor));
}

void DownsampleCache::setPixelBudget(qint64 pixels)
{
    m_budget = std::max<qint64>(1, pixels);
}

qint64 DownsampleCache::keptPixels() const
{
    qint64 total = 0;
    for (auto it = m_entries.constBegin(); it != m_entries.constEnd(); ++it) {
        for (const QImage &halved : it->levels)
            total += qint64(halved.width()) * halved.height();
    }
    return total;
}

void DownsampleCache::clear()
{
    m_entries.clear();
}

} // namespace comp
