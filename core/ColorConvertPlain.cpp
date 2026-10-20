/// The build without lcms2: an embedded profile is left alone rather than guessed at. Reading its
/// numbers as sRGB is what the reader does anyway, and saying so is better than inventing a curve.

#include "ColorConvert.h"

namespace comp {

bool hasColorProfileSupport()
{
    return false;
}

bool convertToSrgb(QImage &image, const QByteArray &profile)
{
    (void)image;
    (void)profile;
    return false;
}

} // namespace comp
