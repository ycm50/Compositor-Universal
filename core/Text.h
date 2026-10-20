#pragma once
//
// The Type tool: text drawn into pixels.
//
// A text layer here is a raster layer holding the drawn glyphs — the same picture the original's
// text layer shows, without its editable string. It is drawn with Qt's own text engine, so it is
// not pixel-identical to the macOS build's (which uses Core Text).

#include "CompPackage.h"
#include "Project.h"

#include <QColor>
#include <QFont>
#include <QImage>
#include <QPointF>
#include <QSize>
#include <QString>

namespace comp {

struct TextSettings {
    QString text;
    QFont font;
    QColor color = Qt::white;
    double lineSpacing = 1.0;  // multiple of the font's line height
    double letterSpacing = 0;  // extra pixels between glyphs
    bool antialias = true;
    /// Where the lines sit in the width they are laid out in.
    TextAlign alignment = TextAlign::Left;
    /// Styled stretches of the string, which override the layer's own style where they sit.
    QVector<TextRun> runs;
};

/// The text as a straight-RGBA image, sized to what it needs (never larger than `limit`, which
/// keeps a runaway string from asking for a canvas-sized bitmap).
/// `layoutWidth` is the width the lines are aligned inside: a paragraph box's width, or 0 for as
/// wide as the widest line needs.
QImage renderText(const TextSettings &settings, QSize limit = QSize(30000, 30000), double layoutWidth = 0);

/// The drawing settings a text layer's record stands for, which is what the Type tool edits.
TextSettings textSettingsFor(const TextLayerRecord &record);

/// The same drawing, from a text layer's own record: a paragraph box wraps the text to its width,
/// and a point text is laid out on one line.
QImage renderTextLayer(const TextLayerRecord &record);

/// Draws a text layer again from its record, which is what editing one does: the pixels become the
/// new string and the transform takes the new drawing's size, keeping where the layer sits. False
/// when the layer is not text. The caller keeps the history.
bool refreshTextLayer(Project &project, QUuid layerID);

/// Where the caret goes when the layer's own grid is clicked at `point`: the character boundary
/// nearest along the line the point falls on. Zero before the first character, the length after the
/// last.
int textCaretIndexFor(const TextLayerRecord &record, const QPointF &point);

/// Where a caret at `index` sits in the layer's own grid: what the canvas draws the caret at.
QPointF textCaretPointFor(const TextLayerRecord &record, int index);

/// The character a caret at `index` sits before, which is what backspace removes.
QString characterBeforeCaret(const TextLayerRecord &record, int index);

/// Inserts `text` at `index` and gives back where the caret lands. A styled stretch the caret is
/// inside grows with the text; the ones after it move along with the text they describe.
int insertTextAt(TextLayerRecord &record, int index, const QString &text);

/// Removes the character before the caret and gives back where it lands, keeping the styled
/// stretches describing the right letters.
int deleteCharacterBeforeCaret(TextLayerRecord &record, int index);

/// Styles the characters in `[start, start + length)` with whatever `style` sets, leaving the rest of
/// each character's style as it was, and rebuilds the record's runs so they stay grouped and ordered.
void applyTextRun(TextLayerRecord &record, int start, int length, const TextRun &style);

/// The runs a record holds, canonical: in order, non-overlapping, no adjacent equal stretches.
QVector<TextRun> normalizedRuns(const TextLayerRecord &record);

} // namespace comp
