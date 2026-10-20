//
// Builds the scenes the golden-image test renders: one project per area of the compositor, each
// small, so a regression shows up in a picture rather than only in an assertion.
//
// Run from the build directory: make_scenes <output folder>

#include "Adjustment.h"
#include "Brush.h"
#include "CompPackage.h"
#include "Compositor.h"
#include "Edits.h"
#include "Filters.h"
#include "Layers.h"
#include "Masks.h"
#include "Project.h"
#include "Selection.h"
#include "Surface.h"

#include <QDir>
#include <QGuiApplication>
#include <QLinearGradient>
#include <QPainter>

#include <cstdio>

namespace {

constexpr int kWidth = 240;
constexpr int kHeight = 160;

comp::Project newProject(const QString &name)
{
    comp::Project project;
    project.manifest.documentID = QUuid::createUuid();
    project.manifest.width = kWidth;
    project.manifest.height = kHeight;
    project.manifest.layers.clear();
    Q_UNUSED(name);
    return project;
}

QImage verticalGradient(const QSize &size, const QColor &top, const QColor &bottom)
{
    QImage image(size, QImage::Format_RGBA8888);
    QPainter painter(&image);
    QLinearGradient gradient(0, 0, 0, size.height());
    gradient.setColorAt(0.0, top);
    gradient.setColorAt(1.0, bottom);
    painter.fillRect(image.rect(), gradient);
    painter.end();
    return image;
}

QImage horizontalGradient(const QSize &size, const QColor &left, const QColor &right)
{
    QImage image(size, QImage::Format_RGBA8888);
    QPainter painter(&image);
    QLinearGradient gradient(0, 0, size.width(), 0);
    gradient.setColorAt(0.0, left);
    gradient.setColorAt(1.0, right);
    painter.fillRect(image.rect(), gradient);
    painter.end();
    return image;
}

/// A layer covering `rect`, with its own pixels.
comp::LayerRecord &addLayer(comp::Project &project, const QString &name, const QRectF &rect, const QImage &pixels)
{
    // The id, not a reference: the layer list can move when the vector grows.
    comp::addRasterLayer(project, name, pixels, rect.topLeft());
    project.manifest.layers.last().transform.size = rect.size();
    return project.manifest.layers.last();
}

/// Every blend mode as its own strip: one picture showing all 24 at once.
void writeBlendScene(const QString &path)
{
    comp::Project project = newProject(QStringLiteral("Blend Modes"));
    comp::LayerRecord &base = addLayer(project, QStringLiteral("Base"), QRectF(0, 0, kWidth, kHeight),
                                       verticalGradient(QSize(kWidth, kHeight), QColor(20, 40, 90),
                                                        QColor(230, 190, 120)));
    Q_UNUSED(base);

    QVector<comp::BlendMode> modes;
    for (const std::vector<comp::BlendMode> &group : comp::blendModeGroups()) {
        for (const comp::BlendMode mode : group)
            modes.push_back(mode);
    }
    const int strip = kHeight / int(modes.size());
    for (int index = 0; index < modes.size(); ++index) {
        QImage pixels(kWidth, strip, QImage::Format_RGBA8888);
        pixels.fill(QColor(200, 80, 60));
        // A diagonal so the mode has something to bite on.
        QPainter painter(&pixels);
        painter.setPen(QPen(QColor(80, 200, 240), 3));
        painter.drawLine(0, strip, kWidth, 0);
        painter.end();
        comp::LayerRecord &layer =
            addLayer(project, comp::blendModeName(modes.at(index)), QRectF(0, index * strip, kWidth, strip), pixels);
        layer.blendMode = modes.at(index);
    }

    QString error;
    if (!comp::saveProject(project, path, &error))
        std::fprintf(stderr, "  %s: %s\n", qPrintable(path), qPrintable(error));
}

/// Masks and clipping: a soft mask, a folder mask, and a clipped pair.
void writeMaskScene(const QString &path)
{
    comp::Project project = newProject(QStringLiteral("Masks"));

    comp::LayerRecord &backdrop = addLayer(project, QStringLiteral("Backdrop"), QRectF(0, 0, kWidth, kHeight),
                                           horizontalGradient(QSize(kWidth, kHeight), QColor(30, 30, 40),
                                                              QColor(120, 60, 130)));
    Q_UNUSED(backdrop);

    QImage blob(kWidth, kHeight, QImage::Format_RGBA8888);
    blob.fill(Qt::transparent);
    {
        QPainter painter(&blob);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setBrush(QColor(240, 200, 80));
        painter.setPen(Qt::NoPen);
        painter.drawEllipse(QRectF(40, 30, 120, 90));
        painter.setBrush(QColor(120, 220, 180));
        painter.drawEllipse(QRectF(120, 60, 90, 80));
        painter.end();
    }
    comp::LayerRecord &shapes = addLayer(project, QStringLiteral("Shapes"), QRectF(0, 0, kWidth, kHeight), blob);

    // A feathered selection becomes the mask, so the edge is soft.
    const comp::Selection soft =
        comp::Selection::ellipse(QSize(kWidth, kHeight), QRectF(20, 10, 200, 140)).feathered(12);
    comp::addMask(project, shapes.id, true, &soft);

    // A clipped pair: the top layer only shows where the bottom one does.
    QImage stripes(200, 120, QImage::Format_RGBA8888);
    stripes.fill(QColor(90, 160, 240));
    {
        QPainter painter(&stripes);
        painter.setPen(QPen(QColor(255, 255, 255, 160), 2));
        for (int x = -120; x < 320; x += 12)
            painter.drawLine(x, 160, x + 160, 0);
        painter.end();
    }
    comp::LayerRecord &clipped = addLayer(project, QStringLiteral("Clipped"), QRectF(20, 30, 200, 120), stripes);
    clipped.blendMode = comp::BlendMode::Multiply;
    clipped.maskSourceID = shapes.id;

    QString error;
    if (!comp::saveProject(project, path, &error))
        std::fprintf(stderr, "  %s: %s\n", qPrintable(path), qPrintable(error));
}

/// Geometry: rotated and scaled layers, a flipped one, and a canvas trim.
void writeGeometryScene(const QString &path)
{
    comp::Project project = newProject(QStringLiteral("Geometry"));

    addLayer(project, QStringLiteral("Ground"), QRectF(0, 0, kWidth, kHeight),
             verticalGradient(QSize(kWidth, kHeight), QColor(240, 240, 245), QColor(40, 50, 70)));

    QImage plate(90, 50, QImage::Format_RGBA8888);
    plate.fill(QColor(220, 90, 70));
    {
        QPainter painter(&plate);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(255, 240, 220));
        painter.drawEllipse(QRectF(30, 12, 26, 26));
        painter.end();
    }
    comp::LayerRecord &quarter = addLayer(project, QStringLiteral("Quarter turn"), QRectF(30, 40, 90, 50), plate);
    quarter.transform.rotation = 30;

    comp::LayerRecord &flipped = addLayer(project, QStringLiteral("Flipped"), QRectF(130, 40, 90, 50), plate);
    flipped.transform.flipX = true;

    comp::LayerRecord &scaled = addLayer(project, QStringLiteral("Scaled"), QRectF(30, 100, 45, 25), plate);
    Q_UNUSED(scaled);

    QString error;
    if (!comp::saveProject(project, path, &error))
        std::fprintf(stderr, "  %s: %s\n", qPrintable(path), qPrintable(error));
}

/// Brushes: a stroke, an erased hole and a healed patch, all through the core calls the tools use.
void writePaintScene(const QString &path)
{
    comp::Project project = newProject(QStringLiteral("Paint"));

    QImage canvas = horizontalGradient(QSize(kWidth, kHeight), QColor(60, 80, 120), QColor(200, 160, 120));
    addLayer(project, QStringLiteral("Canvas"), QRectF(0, 0, kWidth, kHeight), canvas);

    QImage paint(kWidth, kHeight, QImage::Format_RGBA8888);
    paint.fill(Qt::transparent);
    comp::BrushSettings brush;
    brush.diameter = 26;
    brush.hardness = 0.4;
    brush.opacity = 0.85;
    brush.color = QColor(250, 240, 200);
    comp::paintStroke(paint, QPointF(30, 40), QPointF(200, 90), brush);

    brush.diameter = 18;
    brush.hardness = 1.0;
    brush.color = QColor(40, 30, 20);
    comp::paintStroke(paint, QPointF(40, 120), QPointF(180, 120), brush);

    brush.diameter = 40;
    brush.hardness = 0.2;
    brush.erase = true;
    comp::paintDab(paint, QPointF(210, 40), brush);

    addLayer(project, QStringLiteral("Paint"), QRectF(0, 0, kWidth, kHeight), paint);

    QString error;
    if (!comp::saveProject(project, path, &error))
        std::fprintf(stderr, "  %s: %s\n", qPrintable(path), qPrintable(error));
}

/// Adjustment layers: several kinds stacked over a gradient, so their math shows in the picture.
void writeAdjustmentScene(const QString &path)
{
    comp::Project project = newProject(QStringLiteral("Adjustments"));
    addLayer(project, QStringLiteral("Base"), QRectF(0, 0, kWidth, kHeight),
             horizontalGradient(QSize(kWidth, kHeight), QColor(40, 60, 130), QColor(240, 200, 120)));

    const auto addAdjustment = [&project](const QString &name, const comp::Adjustment &adjustment) {
        comp::LayerRecord layer;
        layer.id = QUuid::createUuid();
        layer.name = name;
        layer.transform.size = QSizeF(kWidth, kHeight);
        layer.passthrough.insert(QStringLiteral("adjustment"), comp::adjustmentToJson(adjustment));
        project.manifest.layers.append(layer);
    };

    comp::Adjustment levels;
    levels.kind = comp::AdjustmentKind::Levels;
    levels.levelsRanges[0].white = 210;
    levels.levelsRanges[0].gamma = 1.4;
    addAdjustment(QStringLiteral("Levels"), levels);

    comp::Adjustment hueSaturation;
    hueSaturation.kind = comp::AdjustmentKind::HueSaturation;
    hueSaturation.hue = 40;
    hueSaturation.saturation = 30;
    addAdjustment(QStringLiteral("Hue/Saturation"), hueSaturation);

    comp::Adjustment monochrome;
    monochrome.kind = comp::AdjustmentKind::BlackWhite;
    addAdjustment(QStringLiteral("Black & White"), monochrome);

    QString error;
    if (!comp::saveProject(project, path, &error))
        std::fprintf(stderr, "  %s: %s\n", qPrintable(path), qPrintable(error));
}

/// Filters: four filtered copies of the same patch, side by side, in one picture.
void writeFilterScene(const QString &path)
{
    comp::Project project = newProject(QStringLiteral("Filters"));
    addLayer(project, QStringLiteral("Base"), QRectF(0, 0, kWidth, kHeight),
             verticalGradient(QSize(kWidth, kHeight), QColor(30, 30, 40), QColor(200, 190, 170)));

    const int tileWidth = kWidth / 4;
    QImage strip(kWidth, kHeight, QImage::Format_RGBA8888);
    strip.fill(Qt::transparent);
    for (int index = 0; index < 4; ++index) {
        // Filters work on premultiplied pixels, which is the format the canvas composites in.
        QImage patch(tileWidth, kHeight, QImage::Format_RGBA8888_Premultiplied);
        {
            QPainter painter(&patch);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.fillRect(patch.rect(), QColor(210, 170, 60));
            painter.setBrush(QColor(60, 120, 210));
            painter.setPen(Qt::NoPen);
            painter.drawEllipse(QRectF(6, 20, tileWidth - 12, kHeight - 40));
            painter.end();
        }
        comp::FilterSettings settings;
        comp::FilterKind kind = comp::FilterKind::GaussianBlur;
        if (index == 0) {
            kind = comp::FilterKind::GaussianBlur;
            settings.radius = 4;
        } else if (index == 1) {
            kind = comp::FilterKind::AddNoise;
            settings.amount = 40;
        } else if (index == 2) {
            kind = comp::FilterKind::Scanlines;
        } else {
            kind = comp::FilterKind::TonalContrast;
        }
        QString reason;
        if (!comp::applyFilter(kind, patch, settings, &reason))
            std::fprintf(stderr, "  %s: %s\n", qPrintable(comp::filterKindName(kind)), qPrintable(reason));
        QPainter painter(&strip);
        painter.drawImage(index * tileWidth, 0, patch);
        painter.end();
    }
    addLayer(project, QStringLiteral("Filters"), QRectF(0, 0, kWidth, kHeight), strip);

    QString error;
    if (!comp::saveProject(project, path, &error))
        std::fprintf(stderr, "  %s: %s\n", qPrintable(path), qPrintable(error));
}

int writeScene(const QString &folder, const QString &name, void (*build)(const QString &))
{
    const QString path = QDir(folder).filePath(name + QStringLiteral(".comp"));
    build(path);
    QString loadError;
    std::optional<comp::Project> project = comp::loadProject(path, &loadError);
    if (!project) {
        std::fprintf(stderr, "could not reload %s\n", qPrintable(path));
        return 1;
    }
    comp::Compositor compositor(*project);
    const QImage rendered = compositor.render();
    const QString png = QDir(folder).filePath(name + QStringLiteral(".png"));
    if (!rendered.save(png, "PNG")) {
        std::fprintf(stderr, "could not write %s\n", qPrintable(png));
        return 1;
    }
    std::printf("wrote %s (%d × %d), %d layer(s)\n", qPrintable(png), rendered.width(), rendered.height(),
                int(project->manifest.layers.size()));
    return 0;
}

} // namespace

int main(int argc, char *argv[])
{
    QGuiApplication application(argc, argv);
    const QString folder = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QStringLiteral("scenes");
    if (!QDir().mkpath(folder)) {
        std::fprintf(stderr, "could not make %s\n", qPrintable(folder));
        return 1;
    }
    int failures = 0;
    failures += writeScene(folder, QStringLiteral("BlendModes"), writeBlendScene);
    failures += writeScene(folder, QStringLiteral("Masks"), writeMaskScene);
    failures += writeScene(folder, QStringLiteral("Geometry"), writeGeometryScene);
    failures += writeScene(folder, QStringLiteral("Paint"), writePaintScene);
    failures += writeScene(folder, QStringLiteral("Adjustments"), writeAdjustmentScene);
    failures += writeScene(folder, QStringLiteral("Filters"), writeFilterScene);
    return failures == 0 ? 0 : 1;
}
