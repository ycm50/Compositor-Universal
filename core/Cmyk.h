#pragma once
//
// Writing a CMYK TIFF by hand, because Qt's TIFF writer only does RGB.
//
// The conversion is the plain one print shops expect from an RGB source: black is what all three
// channels share, and the remaining ink is what each channel has beyond it. No ICC profile is
// attached, which is stated in the UI: this is a device CMYK file, not a color-managed proof.

#include <QImage>
#include <QString>

namespace comp {

/// Writes `straight` as an uncompressed CMYK TIFF, 8 bits a channel, one strip.
bool writeCmykTiff(const QImage &straight, const QString &path, QString *reason = nullptr);

} // namespace comp
