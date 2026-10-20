#pragma once
//
// Reading and writing a small OpenEXR file: uncompressed, half-float, R/G/B/A.
//
// Deliberately self-contained rather than linking OpenEXR — the algorithm layer is allowed Qt Gui
// and the standard library only, and every platform then reads and writes the same bytes.
//
// The writer stores what it is given. `writeExr` takes an 8-bit straight image and stores its values
// as sRGB-encoded halves (what the canvas shows); `writeExrHalf` takes half floats already and keeps
// them, which is what an HDR layer needs. The reader returns half floats as they are, so a file with
// values past white comes back as highlights rather than being clipped.

#include <QImage>
#include <QString>

#include <optional>

namespace comp {

/// True when a file starts with the EXR magic.
bool looksLikeExr(const QString &path);

/// An EXR read back: half-float RGBA in the file's own numbers, which may run past white.
struct ExrImage {
    QImage pixels;              ///< `Format_RGBA16FPx4_Premultiplied`
    bool hasHighlights = false; ///< some channel went past white
};

/// Reads an uncompressed half- or float-channel EXR. Nil when the file cannot be read, with the
/// reason in `reason` when it is given.
std::optional<ExrImage> readExr(const QString &path, QString *reason = nullptr);

/// Writes `straight` (8-bit RGBA) as an uncompressed half-float EXR. The 8-bit values are taken
/// as sRGB-encoded and stored as-is (no color transform), so the file holds the same numbers the
/// canvas shows.
bool writeExr(const QImage &straight, const QString &path, QString *reason = nullptr);

/// Writes half-float RGBA (`Format_RGBA16FPx4_Premultiplied`) as it is: the pixels keep their values,
/// highlights included. This is how an HDR layer is stored.
bool writeExrHalf(const QImage &halfFloats, const QString &path, QString *reason = nullptr);

} // namespace comp
