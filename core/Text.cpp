#include "Text.h"

#include "Layers.h"

#include <QFontMetricsF>
#include <QPainter>
#include <QTextLayout>

#include <algorithm>

namespace comp {
namespace {

/// One character's overrides, relative to the layer's own style.
struct RunStyle {
    std::optional<QColor> color;
    std::optional<QString> fontFamily;
    std::optional<double> pointSize;

    bool operator==(const RunStyle &other) const
    {
        return color == other.color && fontFamily == other.fontFamily && pointSize == other.pointSize;
    }
    bool isPlain() const { return !color && !fontFamily && !pointSize; }
};

/// What each character of the string carries, expanded from the record's runs.
QVector<RunStyle> overridesFor(const TextLayerRecord &record)
{
    QVector<RunStyle> overrides(record.text.size());
    for (const TextRun &run : record.runs) {
        const int start = std::clamp(run.start, 0, int(record.text.size()));
        const int end = std::clamp(run.start + run.length, start, int(record.text.size()));
        for (int index = start; index < end; ++index) {
            if (run.color)
                overrides[index].color = run.color;
            if (run.fontFamily)
                overrides[index].fontFamily = run.fontFamily;
            if (run.pointSize)
                overrides[index].pointSize = run.pointSize;
        }
    }
    return overrides;
}

/// Groups per-character overrides back into runs, dropping the plain stretches.
void runsFromOverrides(TextLayerRecord &record, const QVector<RunStyle> &overrides)
{
    record.runs.clear();
    int index = 0;
    while (index < overrides.size()) {
        const RunStyle &style = overrides.at(index);
        int end = index + 1;
        while (end < overrides.size() && overrides.at(end) == style)
            ++end;
        if (!style.isPlain()) {
            TextRun run;
            run.start = index;
            run.length = end - index;
            run.color = style.color;
            run.fontFamily = style.fontFamily;
            run.pointSize = style.pointSize;
            record.runs.push_back(run);
        }
        index = end;
    }
}

/// One character's drawing settings: the layer's own, overridden where a run covers it.
TextSettings characterSettings(const TextSettings &base, int index)
{
    TextSettings settings = base;
    for (const TextRun &run : base.runs) {
        if (index < run.start || index >= run.start + run.length)
            continue;
        if (run.color)
            settings.color = *run.color;
        if (run.fontFamily)
            settings.font.setFamily(*run.fontFamily);
        if (run.pointSize)
            settings.font.setPointSizeF(std::max(1.0, *run.pointSize));
        break;
    }
    return settings;
}

/// One line's width, which is what the alignment shifts. A run may change the font under it, so this
/// sums per character with whichever font each character carries.
double lineWidth(const TextSettings &settings, const QString &line, const QFontMetricsF *metrics, int lineStart)
{
    if (settings.runs.isEmpty())
        return metrics->horizontalAdvance(line) + settings.letterSpacing * std::max(0, int(line.size()) - 1);
    double width = 0;
    for (int index = 0; index < line.size(); ++index) {
        const TextSettings character = characterSettings(settings, lineStart + index);
        const QFontMetricsF characterMetrics(character.font);
        width += character.font == settings.font ? metrics->horizontalAdvance(line.at(index))
                                                 : characterMetrics.horizontalAdvance(line.at(index));
        width += settings.letterSpacing;
    }
    if (line.size() > 0)
        width -= settings.letterSpacing;
    return width;
}

/// The width the widest line needs, with letter spacing counted in.
double widestLine(const TextSettings &settings, const QStringList &lines, QFontMetricsF *metrics)
{
    int lineStart = 0;
    double widest = 0;
    for (const QString &line : lines) {
        widest = std::max(widest, lineWidth(settings, line, metrics, lineStart));
        lineStart += line.size() + 1; // the newline the split took out
    }
    return widest;
}

} // namespace

QImage renderText(const TextSettings &settings, QSize limit, double layoutWidth)
{
    if (settings.text.isEmpty())
        return {};
    QStringList lines = settings.text.split(QLatin1Char('\n'));
    QFontMetricsF metrics(settings.font);
    const double spacing = std::max(0.1, settings.lineSpacing);
    const double widest = widestLine(settings, lines, &metrics);
    // A margin, so antialiased edges and descenders are not clipped.
    const int margin = int(std::ceil(metrics.lineSpacing() * 0.5)) + 2;
    // A paragraph box is as wide as the box; a point text hugs its widest line. Alignment is inside
    // that width, so the width has to exist for it to be seen.
    const double inside = layoutWidth > 0 ? layoutWidth : widest;
    const int width = std::min(limit.width(), int(std::ceil(inside)) + margin * 2);

    // Each line is as tall as its tallest character: a run may be larger than the layer's own style,
    // and its glyphs must not be cut off.
    QVector<double> lineHeights(lines.size());
    QVector<double> lineAscents(lines.size());
    double totalHeight = 0;
    int position = 0;
    for (int index = 0; index < lines.size(); ++index) {
        const QString &line = lines.at(index);
        double tallest = metrics.height();
        double ascent = metrics.ascent();
        for (int column = 0; column < line.size(); ++column) {
            const TextSettings character =
                settings.runs.isEmpty() ? settings : characterSettings(settings, position + column);
            const QFontMetricsF characterMetrics(character.font);
            tallest = std::max(tallest, characterMetrics.height());
            ascent = std::max(ascent, characterMetrics.ascent());
        }
        lineHeights[index] = tallest * spacing;
        lineAscents[index] = ascent;
        totalHeight += lineHeights[index];
        position += line.size() + 1;
    }
    const int height = std::min(limit.height(), int(std::ceil(totalHeight)) + margin * 2);
    if (width <= 0 || height <= 0)
        return {};

    QImage image(width, height, QImage::Format_RGBA8888);
    image.fill(Qt::transparent);
    {
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing, settings.antialias);
        painter.setRenderHint(QPainter::TextAntialiasing, settings.antialias);
        painter.setPen(settings.color);
        painter.setFont(settings.font);
        // Line by line, so letter spacing, line spacing, alignment and per-character styles are ours
        // to control.
        int lineStart = 0;
        double lineTop = 0;
        for (int index = 0; index < lines.size(); ++index) {
            const QString &line = lines.at(index);
            // Each line sits on its own baseline, under whatever is tallest in it.
            const double baseline = margin + lineTop + lineAscents.at(index);
            lineTop += lineHeights.at(index);
            // How much room the line has beyond its own width, and where it starts within it.
            const double room = std::max(0.0, inside - lineWidth(settings, line, &metrics, lineStart));
            double x = margin;
            if (settings.alignment == TextAlign::Center)
                x += room / 2.0;
            else if (settings.alignment == TextAlign::Right)
                x += room;
            // The whole line in one go when nothing changes under it.
            if (settings.runs.isEmpty() && settings.letterSpacing == 0) {
                painter.drawText(QPointF(x, baseline), line);
                lineStart += line.size() + 1;
                continue;
            }
            for (int column = 0; column < line.size(); ++column) {
                const QChar character = line.at(column);
                const TextSettings drawn = settings.runs.isEmpty() ? settings
                                                                  : characterSettings(settings, lineStart + column);
                painter.setPen(drawn.color);
                painter.setFont(drawn.font);
                painter.drawText(QPointF(x, baseline), QString(character));
                const QFontMetricsF characterMetrics(drawn.font);
                x += characterMetrics.horizontalAdvance(character) + settings.letterSpacing;
            }
            lineStart += line.size() + 1;
        }
        painter.end();
    }
    return image;
}

TextSettings textSettingsFor(const TextLayerRecord &record)
{
    TextSettings settings;
    settings.text = record.text;
    QFont font = settings.font;
    if (!record.fontFamily.isEmpty())
        font.setFamily(record.fontFamily);
    font.setPointSizeF(std::max(1.0, record.pointSize));
    settings.font = font;
    settings.color = record.color;
    settings.lineSpacing = record.lineSpacing;
    settings.letterSpacing = record.letterSpacing;
    settings.antialias = record.antialias;
    settings.alignment = record.alignment;
    settings.runs = record.runs;
    return settings;
}

QImage renderTextLayer(const TextLayerRecord &record)
{
    const TextSettings settings = textSettingsFor(record);
    // A paragraph text wraps to its box and aligns inside it; a point text is one line, as wide as
    // drawing allows, aligned inside its own width.
    if (record.frame && record.frame->width() >= 1 && record.frame->height() >= 1) {
        const double boxWidth = record.frame->width();
        return renderText(settings,
                          QSize(std::max(1, int(std::lround(boxWidth))),
                                std::max(1, int(std::lround(record.frame->height())))),
                          boxWidth);
    }
    return renderText(settings);
}

bool refreshTextLayer(Project &project, QUuid layerID)
{
    const int at = layerIndex(project.manifest).value(layerID, -1);
    if (at < 0)
        return false;
    LayerRecord &layer = project.manifest.layers[at];
    if (!layer.text)
        return false;
    const QImage drawn = renderTextLayer(*layer.text);
    if (drawn.isNull())
        return false;
    layer.imageFile = uuidString(layer.id) + QStringLiteral(".png");
    layer.transform.size = QSizeF(std::max(1, drawn.width()), std::max(1, drawn.height()));
    project.images.insert(layer.id, drawn);
    return true;
}

void applyTextRun(TextLayerRecord &record, int start, int length, const TextRun &style)
{
    const int size = record.text.size();
    start = std::clamp(start, 0, int(size));
    length = std::clamp(length, 0, int(size) - start);
    if (length <= 0)
        return;
    QVector<RunStyle> overrides = overridesFor(record);
    for (int index = start; index < start + length; ++index) {
        // A style that names nothing usable leaves the character as it was.
        if (style.color && style.color->isValid())
            overrides[index].color = style.color;
        if (style.fontFamily && !style.fontFamily->isEmpty())
            overrides[index].fontFamily = style.fontFamily;
        if (style.pointSize && *style.pointSize >= 1.0)
            overrides[index].pointSize = style.pointSize;
    }
    runsFromOverrides(record, overrides);
}

QVector<TextRun> normalizedRuns(const TextLayerRecord &record)
{
    TextLayerRecord copy = record;
    runsFromOverrides(copy, overridesFor(record));
    return copy.runs;
}

int textCaretIndexFor(const TextLayerRecord &record, const QPointF &point)
{
    const TextSettings settings = textSettingsFor(record);
    const QFontMetricsF metrics(settings.font);
    const double lineHeight = metrics.height() * std::max(0.1, settings.lineSpacing);
    const QStringList lines = record.text.split(QLatin1Char('\n'));
    // The line the point is on, from where it sits vertically.
    int line = int(std::floor(point.y() / std::max(1.0, lineHeight)));
    line = std::clamp(line, 0, std::max(0, int(lines.size()) - 1));
    int index = 0;
    for (int before = 0; before < line; ++before)
        index += lines.at(before).size() + 1;
    // Along that line: the boundary nearest the point's x, measured with each character's own font.
    const QString &text = lines.at(line);
    double x = 0;
    for (int column = 0; column < text.size(); ++column) {
        const TextSettings character = characterSettings(settings, index + column);
        const QFontMetricsF characterMetrics(character.font);
        const double width = characterMetrics.horizontalAdvance(text.at(column)) + settings.letterSpacing;
        if (point.x() < x + width / 2.0)
            return index + column;
        x += width;
    }
    return index + text.size();
}

QPointF textCaretPointFor(const TextLayerRecord &record, int index)
{
    const TextSettings settings = textSettingsFor(record);
    const QFontMetricsF metrics(settings.font);
    const double lineHeight = metrics.height() * std::max(0.1, settings.lineSpacing);
    const int at = std::clamp(index, 0, int(record.text.size()));
    const int newline = record.text.lastIndexOf(QLatin1Char('\n'), at - 1);
    const QString line = record.text.mid(newline + 1, at - (newline + 1));
    const int lineStart = at - line.size();
    int lineNumber = 0;
    for (int position = 0; position < lineStart; ++position) {
        if (record.text.at(position) == QLatin1Char('\n'))
            ++lineNumber;
    }
    double x = 0;
    for (int column = 0; column < line.size(); ++column) {
        const TextSettings character = characterSettings(settings, lineStart + column);
        const QFontMetricsF characterMetrics(character.font);
        x += characterMetrics.horizontalAdvance(line.at(column)) + settings.letterSpacing;
    }
    return QPointF(x, lineNumber * lineHeight);
}

QString characterBeforeCaret(const TextLayerRecord &record, int index)
{
    if (index <= 0 || index > record.text.size())
        return QString();
    return QString(record.text.at(index - 1));
}

int insertTextAt(TextLayerRecord &record, int index, const QString &text)
{
    const int at = std::clamp(index, 0, int(record.text.size()));
    if (text.isEmpty())
        return at;
    QVector<RunStyle> overrides = overridesFor(record);
    // The style the caret is in carries into what is typed there.
    const RunStyle carried = at > 0 && at <= overrides.size() ? overrides.at(at - 1) : RunStyle();
    record.text.insert(at, text);
    QVector<RunStyle> grown;
    grown.reserve(overrides.size() + text.size());
    for (int position = 0; position < at; ++position)
        grown.push_back(overrides.at(position));
    for (int added = 0; added < text.size(); ++added)
        grown.push_back(carried);
    for (int position = at; position < overrides.size(); ++position)
        grown.push_back(overrides.at(position));
    runsFromOverrides(record, grown);
    return at + text.size();
}

int deleteCharacterBeforeCaret(TextLayerRecord &record, int index)
{
    const int at = std::clamp(index, 0, int(record.text.size()));
    if (at <= 0)
        return at;
    QVector<RunStyle> overrides = overridesFor(record);
    record.text.remove(at - 1, 1);
    overrides.remove(at - 1);
    runsFromOverrides(record, overrides);
    return at - 1;
}

} // namespace comp
