#pragma once
//
// A .comp project on disk: a folder holding manifest.json and an images/ directory of
// <layer UUID>.png (plus <layer UUID>.mask.png for masks, <layer UUID>.deep.png for 16-bit
// pixels, and .exr for HDR layers).
//
// Saving stages a complete package beside the old one and swaps it in, as the original
// does, so an interrupted save never leaves a half-written project behind.

#include "Project.h"

#include <QHash>
#include <QImage>
#include <QString>

#include <optional>

namespace comp {

struct Project {
    /// The drawing each live shape layer came from, so a shape edited another way stops being live.
    /// Not saved: a project loads with its shapes live, as the original does.
    QHash<QUuid, quint64> shapeHashes;
    Manifest manifest;
    /// Layer pixels, straight alpha, as PNG stores them.
    QHash<QUuid, QImage> images;
    /// Mask coverage, 8-bit gray: white reveals, black hides.
    QHash<QUuid, QImage> masks;
    /// 16-bit pixels for the layers that keep them (`Format_RGBA64_Premultiplied`), written beside
    /// the 8-bit copy as <UUID>.deep.png. `images` stays the dithered 8-bit version the tools use.
    QHash<QUuid, QImage> deep;
    /// Half-float pixels for HDR layers (`Format_RGBA16FPx4_Premultiplied`), which may run past
    /// white. As in the original, the layer's own asset is the EXR (<UUID>.exr, format version 13+),
    /// and the 8-bit copy in `images` is what the tools draw on.
    QHash<QUuid, QImage> hdr;
    QString path;
};

std::optional<Project> loadProject(const QString &path, QString *error);

bool saveProject(const Project &project, const QString &path, QString *error);

/// Loads one layer image from a file the user picked (JPEG, PNG, TIFF, WebP…), straight
/// alpha. Nil when the file could not be read.
std::optional<QImage> loadImageFile(const QString &path, QString *error);

/// The image formats this build can read, for file dialogs.
QStringList readableImagePatterns();

} // namespace comp
