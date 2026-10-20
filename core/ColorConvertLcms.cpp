/// Colour management through lcms2. The build picks this file when the library is found and
/// `ColorConvertPlain.cpp` otherwise, so no shared file needs a platform or feature macro: the two
/// files implement the same two functions and only one of them is compiled.

#include "ColorConvert.h"

#include <lcms2.h>

#include <cstring>

namespace comp {

bool hasColorProfileSupport()
{
    return true;
}

bool convertToSrgb(QImage &image, const QByteArray &profile)
{
    if (image.isNull() || profile.isEmpty())
        return false;
    // The transform below runs over RGBA8888 scan lines; anything else is converted first, and the
    // result replaces the picture only once it is complete, so a failure changes nothing.
    if (image.format() != QImage::Format_RGBA8888)
        return false;

    cmsHPROFILE source = cmsOpenProfileFromMem(profile.constData(), cmsUInt32Number(profile.size()));
    if (!source)
        return false;
    // A CMYK profile describes four plates, and this reader has already flattened those to RGB, so
    // running it over RGB data would describe the wrong thing.
    if (cmsGetColorSpace(source) != cmsSigRgbData) {
        cmsCloseProfile(source);
        return false;
    }
    cmsHPROFILE target = cmsCreate_sRGBProfile();
    if (!target) {
        cmsCloseProfile(source);
        return false;
    }
    cmsHTRANSFORM transform =
        cmsCreateTransform(source, TYPE_RGBA_8, target, TYPE_RGBA_8, INTENT_PERCEPTUAL, 0);
    cmsCloseProfile(source);
    cmsCloseProfile(target);
    if (!transform)
        return false;

    for (int y = 0; y < image.height(); ++y) {
        uchar *line = image.scanLine(y);
        cmsDoTransform(transform, line, line, cmsUInt32Number(image.width()));
    }
    cmsDeleteTransform(transform);
    return true;
}

} // namespace comp
