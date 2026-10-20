#pragma once
//
// Reading a Photoshop 6 type layer: the `TySh` block the type tool writes, which holds a 2×3
// transform, a text descriptor and a warp descriptor.
//
// What comes back is what the editor's text model can hold: the string, the first run's style
// (family, size, color, tracking, leading), the alignment and a placement. The engine dictionary's
// further runs are reported rather than modeled. Anything the model cannot represent — vertical text,
// shear, uneven scale, a paragraph frame that would be too large — comes back unsupported rather than
// as text that would not match.

#include "Types.h"

#include <QColor>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QStringList>

#include <optional>

namespace comp {

struct PsdTextSource {
    QString text;
    QString fontName;
    QColor color{ Qt::black };
    double fontSize = 12;
    double tracking = 0;
    double leading = 0;
    /// A paragraph box, when the type layer has one, in document points.
    std::optional<QRectF> frame;
    /// Where the text's own anchor lands in the document.
    QPointF anchor;
    double rotation = 0;
    bool flipY = false;
    /// Points to document units, from the transform's scale.
    double pixelScale = 1;
    /// How the lines sit, from the engine's paragraph run: left when that is not read.
    TextAlign alignment = TextAlign::Left;
    QStringList notes;
};

/// Reads a `TySh` block, or nothing when it is not one this build can keep editable.
std::optional<PsdTextSource> parsePhotoshopText(const QByteArray &tysh);

/// True when a block of additional layer information is a type layer's.
bool isPhotoshopTextBlock(const QString &key);

} // namespace comp
