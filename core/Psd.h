#pragma once
//
// Photoshop .psd and .psb import, from Adobe's Photoshop File Formats Specification: the 8BPS
// header, image resources, layer and mask information, and PackBits-compressed channels.
//
// Layers, folders, visibility, opacity, blend modes, clipping masks and raster masks come
// through as the same records a .comp holds. What this build does not interpret yet — vector
// shapes, editable text, Photoshop's own adjustment records, smart objects, 16/32-bit layers,
// CMYK without an ICC profile — is reported in `notes` rather than silently dropped.

#include "CompPackage.h"

#include <QString>
#include <QStringList>

#include <optional>

namespace comp {

/// True when the file starts with the 8BPS magic.
bool looksLikePsd(const QString &path);

/// Reads a PSD into a project. `notes` collects what could not be brought over.
///
/// `pixelBudget` is how many layer pixels the caller can afford (a positive count; -1 for as many as
/// the format allows). A document whose layers overhang the canvas is cropped to it when that is
/// what brings it inside the budget, with a note for each layer that had pixels taken away; a
/// document that still does not fit is refused rather than half-imported.
std::optional<Project> importPsd(const QString &path, QString *error, QStringList *notes = nullptr,
                                 qint64 pixelBudget = -1);

/// Converts a Photoshop blend key ("mul ", "hMix"…) to this build's mode.
std::optional<BlendMode> blendModeFromPsdKey(const QByteArray &key);

} // namespace comp
