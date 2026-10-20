#include "RawPreview.h"

#include <algorithm>

namespace comp {
namespace {

/// `image` reduced so its long side is at most `maxDimension`, keeping its aspect.
QImage fitted(const QImage &image, int maxDimension)
{
    const int longSide = std::max(image.width(), image.height());
    if (maxDimension <= 0 || longSide <= maxDimension)
        return image;
    const double factor = double(maxDimension) / double(longSide);
    return image.scaled(std::max(1, int(std::lround(image.width() * factor))),
                        std::max(1, int(std::lround(image.height() * factor))), Qt::KeepAspectRatio,
                        Qt::SmoothTransformation);
}

} // namespace

void RawPreview::clear()
{
    m_path.clear();
    m_base = QImage();
    m_small = QImage();
    m_smallDimension = 0;
    m_baseDimension = 0;
    m_scale = 1.0;
}

QImage RawPreview::render(const QString &path, const RawDevelopSettings &settings, int maxDimension, QString *error)
{
    const QImage *source = nullptr;
    double scale = m_scale;
    if (path != m_path || m_base.isNull() || maxDimension > m_baseDimension) {
        // Decode without any of the develop sliders: their work is the grade below. The camera's own
        // reading is all the decode needs, and it is where `developRaw` starts.
        const auto decoded = developRaw(path, RawDevelopSettings(), false, error);
        if (!decoded)
            return QImage();
        ++m_decodes;
        const QImage base = fitted(*decoded, maxDimension);
        // The scale the effects and the detail read their radii at, so a smaller preview keeps the
        // reach the full-size render would have.
        m_scale = decoded->width() > 0 ? double(base.width()) / double(decoded->width()) : 1.0;
        m_base = base;
        m_path = path;
        m_baseDimension = maxDimension;
        m_small = QImage();
        m_smallDimension = 0;
        source = &m_base;
    } else if (maxDimension > 0 && maxDimension < m_baseDimension) {
        // A smaller preview than the copy at hand: keep one scaled copy for the next such ask.
        if (m_small.isNull() || m_smallDimension != maxDimension) {
            m_small = fitted(m_base, maxDimension);
            m_smallDimension = maxDimension;
        }
        source = &m_small;
        if (m_base.width() > 0)
            scale = m_scale * (double(m_small.width()) / double(m_base.width()));
    } else {
        source = &m_base;
    }
    RawDevelopSettings graded = settings;
    graded.effects.scale = scale;
    graded.detail.scale = scale;
    return applyRawDevelop(*source, graded);
}

} // namespace comp
