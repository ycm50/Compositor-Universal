#pragma once

#include <QByteArray>
#include <QImage>

namespace comp {

/// Whether this build converts colors through an ICC profile. That needs lcms2 at build time, so it
/// differs between builds; the answer is fixed when the program is built rather than at run time.
bool hasColorProfileSupport();

/// Converts `image` in place from the given embedded ICC profile to sRGB. Colour management is
/// worth doing because a PSD usually carries the profile its colors were picked in, and reading its
/// numbers as sRGB shifts every color when that profile is not sRGB.
///
/// Returns false and leaves the picture exactly as it was when there is no profile, when this build
/// has no profile support, when the profile cannot be read, or when it is not a profile of RGB data
/// (a CMYK profile describes plates, which are converted to RGB by the reader before this runs).
bool convertToSrgb(QImage &image, const QByteArray &profile);

} // namespace comp
