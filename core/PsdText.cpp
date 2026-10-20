#include "PsdText.h"

#include "EngineData.h"
#include "PsdDescriptor.h"

#include <QByteArray>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace comp {
namespace {

/// A side longer than this cannot be a text layer's own bitmap, so a paragraph box that large is
/// left as the pixels the file already holds.
constexpr double kMaxTextSide = 16384.0;

bool readU16(const QByteArray &bytes, int &offset, quint16 *out)
{
    if (offset + 2 > bytes.size())
        return false;
    *out = quint16(quint8(bytes.at(offset))) << 8 | quint8(bytes.at(offset + 1));
    offset += 2;
    return true;
}

bool readF64(const QByteArray &bytes, int &offset, double *out)
{
    if (offset + 8 > bytes.size())
        return false;
    quint64 bits = 0;
    for (int index = 0; index < 8; ++index)
        bits = (bits << 8) | quint8(bytes.at(offset + index));
    double value = 0;
    std::memcpy(&value, &bits, sizeof(value));
    *out = value;
    offset += 8;
    return true;
}

/// The transform's scale, corner and whether it flips: shear and uneven scale mean the text cannot
/// be kept as editable text, so those are refused rather than approximated.
struct Placement {
    double pixelScale = 1;
    double rotation = 0;
    bool flipY = false;
    QPointF translation;
};

std::optional<Placement> placementOf(double xx, double xy, double yx, double yy, double tx, double ty)
{
    const double scaleX = std::hypot(xx, yx);
    if (!(scaleX > 1e-6))
        return std::nullopt;
    const double cosR = xx / scaleX;
    const double sinR = yx / scaleX;
    // The second axis, read in the frame the first one defines.
    const double localX = cosR * xy + sinR * yy;
    const double localY = -sinR * xy + cosR * yy;
    const double scaleY = std::abs(localY);
    if (!(scaleY > 1e-6))
        return std::nullopt;
    // Shear leaves the second axis off square, and uneven scale stretches one way: both change how
    // the text is laid out, so neither comes in as editable text.
    if (std::abs(localX) > 1e-6 * std::max(1.0, scaleY))
        return std::nullopt;
    const double largest = std::max(scaleX, scaleY);
    const double smallest = std::min(scaleX, scaleY);
    if (largest > smallest * (1.0 + 1e-6))
        return std::nullopt;

    Placement placement;
    placement.pixelScale = largest;
    placement.rotation = std::atan2(yx, xx) * 180.0 / M_PI;
    placement.flipY = localY < 0;
    placement.translation = QPointF(tx, ty);
    return placement;
}

/// Everything about a run this build would draw differently, so a difference anywhere in it is worth
/// reporting when only the first run's style is kept.
struct RunSignature {
    double font = 0;
    double size = 0;
    double tracking = 0;
    double leading = 0;
    bool autoLeading = true;
    double horizontalScale = 1;
    double verticalScale = 1;
    bool bold = false;
    bool italic = false;
    double red = 0;
    double green = 0;
    double blue = 0;

    bool operator==(const RunSignature &other) const
    {
        return std::abs(font - other.font) < 0.001 && std::abs(size - other.size) < 0.01
            && std::abs(tracking - other.tracking) < 0.001 && std::abs(leading - other.leading) < 0.001
            && autoLeading == other.autoLeading && std::abs(horizontalScale - other.horizontalScale) < 0.001
            && std::abs(verticalScale - other.verticalScale) < 0.001 && bold == other.bold && italic == other.italic
            && std::abs(red - other.red) < 1e-6 && std::abs(green - other.green) < 1e-6
            && std::abs(blue - other.blue) < 1e-6;
    }
};

RunSignature signatureOf(const EngineValue *data)
{
    RunSignature signature;
    if (!data)
        return signature;
    signature.font = data->numberAt({ "Font" }).value_or(0);
    signature.size = data->numberAt({ "FontSize" }).value_or(0);
    signature.tracking = data->numberAt({ "Tracking" }).value_or(0);
    signature.leading = data->numberAt({ "Leading" }).value_or(0);
    signature.autoLeading = data->booleanAt({ "AutoLeading" }).value_or(true);
    signature.horizontalScale = data->numberAt({ "HorizontalScale" }).value_or(1);
    signature.verticalScale = data->numberAt({ "VerticalScale" }).value_or(1);
    signature.bold = data->booleanAt({ "FauxBold" }).value_or(false);
    signature.italic = data->booleanAt({ "FauxItalic" }).value_or(false);
    if (const EngineValue *fill = data->walk({ "FillColor", "Values" })) {
        const QVector<EngineValue> &channels = fill->elements();
        if (channels.size() >= 3) {
            signature.red = channels.at(0).number();
            signature.green = channels.at(1).number();
            signature.blue = channels.at(2).number();
        }
    }
    return signature;
}

/// The style the engine dictionary holds: the font, size, color, tracking and leading of the first
/// run, plus what had to be left behind.
void applyEngineStyle(PsdTextSource &text, const EngineValue &engine, double pixelScale, QStringList &notes)
{
    const EngineValue *runs = engine.arrayAt({ "EngineDict", "StyleRun", "RunArray" });
    const EngineValue *first = runs && !runs->elements().isEmpty() ? &runs->elements().first() : &engine;
    const EngineValue *sheet = first->walk({ "StyleSheet", "StyleSheetData" });
    if (!sheet)
        sheet = first;

    if (const auto points = sheet->numberAt({ "FontSize" }); points && *points > 0)
        text.fontSize = std::min(2000.0, std::max(1.0, *points * pixelScale));

    if (const EngineValue *fonts = engine.arrayAt({ "ResourceDict", "FontSet" })) {
        const int index = int(std::lround(sheet->numberAt({ "Font" }).value_or(0)));
        if (index >= 0 && index < fonts->elements().size()) {
            if (const auto name = fonts->elements().at(index).stringAt({ "Name" }); name && !name->isEmpty())
                text.fontName = *name;
        }
    }

    if (const EngineValue *fill = sheet->walk({ "FillColor", "Values" })) {
        QVector<double> channels;
        for (const EngineValue &channel : fill->elements()) {
            if (channel.isNumber())
                channels.push_back(channel.number());
        }
        if (channels.size() >= 3) {
            // The channels are 0…1, or 0…255 in some files.
            const double scale =
                channels.at(0) > 1.0 || channels.at(1) > 1.0 || channels.at(2) > 1.0 ? 255.0 : 1.0;
            text.color = QColor::fromRgbF(std::clamp(channels.at(0) / scale, 0.0, 1.0),
                                          std::clamp(channels.at(1) / scale, 0.0, 1.0),
                                          std::clamp(channels.at(2) / scale, 0.0, 1.0));
        }
    }

    // Tracking is in thousandths of an em, so at this size it comes to that many pixels.
    const double tracking = sheet->numberAt({ "Tracking" }).value_or(0);
    text.tracking = std::clamp(tracking * text.fontSize / 1000.0, -100.0, 1000.0);

    const bool autoLeading = sheet->booleanAt({ "AutoLeading" }).value_or(true);
    const double leading = sheet->numberAt({ "Leading" }).value_or(0);
    if (!autoLeading && leading > 0)
        text.leading = std::min(5000.0, leading * pixelScale);

    if (sheet->booleanAt({ "FauxBold" }).value_or(false) || sheet->booleanAt({ "FauxItalic" }).value_or(false))
        notes.append(QStringLiteral("Faux bold or faux italic was omitted."));

    // Only the first run's style is kept; say so when any of the others differs in anything this
    // build would have drawn differently — its font, size, tracking, leading, scale, slant or color.
    if (runs && runs->elements().size() > 1) {
        const RunSignature head = signatureOf(sheet);
        for (int index = 1; index < runs->elements().size(); ++index) {
            const EngineValue *other = runs->elements().at(index).walk({ "StyleSheet", "StyleSheetData" });
            if (!other)
                other = &runs->elements().at(index);
            if (!(signatureOf(other) == head)) {
                notes.append(QStringLiteral("Only the first text style was kept."));
                break;
            }
        }
    }

    // The paragraph run carries the alignment: 0 left, 1 right, 2 center, anything else is a
    // justification this model does not have, which comes in as left.
    const EngineValue *paragraphs = engine.arrayAt({ "EngineDict", "ParagraphRun", "RunArray" });
    const EngineValue *paragraph =
        paragraphs && !paragraphs->elements().isEmpty() ? &paragraphs->elements().first() : &engine;
    const int justification =
        int(std::lround(paragraph->numberAt({ "ParagraphSheet", "Properties", "Justification" }).value_or(0)));
    switch (justification) {
    case 1:
        text.alignment = TextAlign::Right;
        break;
    case 2:
        text.alignment = TextAlign::Center;
        break;
    case 0:
        text.alignment = TextAlign::Left;
        break;
    default:
        text.alignment = TextAlign::Left;
        notes.append(QStringLiteral("Full justification was imported as left alignment."));
        break;
    }
}

} // namespace

std::optional<PsdTextSource> parsePhotoshopText(const QByteArray &tysh)
{
    int offset = 0;
    quint16 version = 0;
    if (!readU16(tysh, offset, &version) || version != 1)
        return std::nullopt;
    double matrix[6] = { 0, 0, 0, 0, 0, 0 };
    for (double &value : matrix) {
        if (!readF64(tysh, offset, &value))
            return std::nullopt;
    }
    quint16 textVersion = 0;
    if (!readU16(tysh, offset, &textVersion))
        return std::nullopt;
    const auto placement = placementOf(matrix[0], matrix[1], matrix[2], matrix[3], matrix[4], matrix[5]);
    if (!placement)
        return std::nullopt;

    PhotoDescriptor text;
    if (!readDescriptor(tysh, offset, true, &text))
        return std::nullopt;

    // Vertical text lays itself out in a way this model does not have.
    if (const auto orientation = text.enumeration(QStringLiteral("Ornt"));
        orientation && *orientation == QLatin1String("Vrtc"))
        return std::nullopt;
    const auto content = text.string(QStringLiteral("Txt "));
    if (!content)
        return std::nullopt;

    PsdTextSource source;
    source.anchor = placement->translation;
    source.rotation = placement->rotation;
    source.flipY = placement->flipY;
    source.pixelScale = placement->pixelScale;
    source.text = QString(*content);
    // Photoshop writes carriage returns, and sometimes Windows ones: both are a single line break.
    source.text.replace(QLatin1String("\r\n"), QLatin1String("\n"));
    source.text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    // A carriage return at the end of the string is not a line of its own.
    while (source.text.endsWith(QLatin1Char('\n')))
        source.text.chop(1);
    source.fontSize = std::min(2000.0, std::max(1.0, 12.0 * placement->pixelScale));

    // A paragraph box is the text's bounds when they are meaningfully larger than the glyphs; a box
    // too large to draw is not text this build can keep, so the layer stays the pixels it has.
    const auto bounds = text.rect(QStringLiteral("bounds"));
    const auto glyphs = text.rect(QStringLiteral("boundingBox"));
    if (bounds && bounds->width() > 0 && bounds->height() > 0) {
        const bool boxed = !glyphs || bounds->width() > glyphs->width() + 1.0
            || bounds->height() > glyphs->height() + 1.0;
        if (boxed) {
            if (bounds->width() > kMaxTextSide || bounds->height() > kMaxTextSide)
                return std::nullopt;
            source.frame = bounds;
        }
    }

    // The engine dictionary holds the run's own styling: the font, size, color, tracking, leading and
    // alignment. Without it the fallback above stands.
    if (const auto engineData = text.data(QStringLiteral("EngineData"))) {
        if (const auto engine = parseEngineData(*engineData))
            applyEngineStyle(source, *engine, placement->pixelScale, source.notes);
    }

    // A warp descriptor follows the text descriptor when the text is warped. The warp itself is not
    // drawn, so the text stays editable and says what was left out.
    if (offset + 2 <= tysh.size()) {
        int probe = offset;
        quint16 warpVersion = 0;
        if (readU16(tysh, probe, &warpVersion) && warpVersion >= 1)
            source.notes.append(QStringLiteral("The text is warped, which is not drawn here; it stays editable."));
    }
    return source;
}

bool isPhotoshopTextBlock(const QString &key)
{
    return key == QLatin1String("TySh") || key == QLatin1String("tySh") || key == QLatin1String("txt2");
}

} // namespace comp
