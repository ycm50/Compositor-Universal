//
// Builds the sample project under samples/: a document that exercises what milestone 1
// implements — a folder with its own opacity, a soft mask, a clipping stack, and several
// blend modes — and renders it beside the project as a PNG to look at.
//
// Run from the build directory: make_sample <output folder>

#include "CompPackage.h"
#include "Brush.h"
#include "Compositor.h"
#include "Project.h"
#include "Surface.h"

#include <QDir>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QPainter>
#include <QPainterPath>

#include <cstdio>

namespace {

QImage gradient(const QSize &size)
{
    QImage image(size, QImage::Format_RGBA8888);
    QPainter painter(&image);
    QLinearGradient vertical(0, 0, 0, size.height());
    vertical.setColorAt(0.0, QColor(32, 58, 128));
    vertical.setColorAt(0.55, QColor(196, 108, 72));
    vertical.setColorAt(1.0, QColor(248, 226, 190));
    painter.fillRect(image.rect(), vertical);
    painter.end();
    return image;
}

QImage softCircle(const QSize &size)
{
    QImage image(size, QImage::Format_RGBA8888);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    QRadialGradient glow(QPointF(size.width() / 2.0, size.height() / 2.0), size.width() / 2.0);
    glow.setColorAt(0.0, QColor(255, 240, 210, 255));
    glow.setColorAt(0.75, QColor(255, 190, 120, 210));
    glow.setColorAt(1.0, QColor(255, 160, 80, 0));
    painter.setPen(Qt::NoPen);
    painter.setBrush(glow);
    painter.drawEllipse(QRectF(0, 0, size.width(), size.height()));
    painter.end();
    return image;
}

QImage stripes(const QSize &size)
{
    QImage image(size, QImage::Format_RGBA8888);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setPen(Qt::NoPen);
    for (int x = -size.height(); x < size.width(); x += 48) {
        painter.setBrush(QColor(90, 220, 255, 190));
        QPolygonF band;
        band << QPointF(x, size.height()) << QPointF(x + 22, size.height())
             << QPointF(x + 22 + size.height(), 0) << QPointF(x + size.height(), 0);
        painter.drawPolygon(band);
    }
    painter.end();
    return image;
}

QImage checker(const QSize &size)
{
    QImage image(size, QImage::Format_RGBA8888);
    image.fill(QColor(20, 20, 22));
    QPainter painter(&image);
    for (int y = 0; y < size.height(); y += 24) {
        for (int x = 0; x < size.width(); x += 24) {
            if (((x / 24) + (y / 24)) % 2)
                continue;
            painter.fillRect(QRect(x, y, 24, 24), QColor(58, 58, 64));
        }
    }
    painter.end();
    return image;
}

/// A grayscale mask: a soft-edged square, so the mask's multiplication is visible.
QImage squareMask(const QSize &size)
{
    QImage mask(size, QImage::Format_Grayscale8);
    mask.fill(0);
    QPainter painter(&mask);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.fillRect(QRectF(0, 0, size.width(), size.height()), Qt::white);
    painter.end();
    return mask;
}

comp::LayerRecord makeLayer(const QString &name, const QPointF &origin, const QSizeF &size)
{
    comp::LayerRecord layer;
    layer.id = QUuid::createUuid();
    layer.name = name;
    layer.transform.origin = origin;
    layer.transform.size = size;
    return layer;
}

} // namespace

int main(int argc, char *argv[])
{
    QGuiApplication application(argc, argv);
    if (argc < 2) {
        std::fprintf(stderr, "usage: make_sample <output folder>\n");
        return 2;
    }
    const QString folder = QString::fromLocal8Bit(argv[1]);
    QDir().mkpath(folder);

    comp::Project project;
    comp::Manifest &manifest = project.manifest;
    manifest.documentID = QUuid::createUuid();
    manifest.width = 1200;
    manifest.height = 800;
    manifest.resolution = 144;

    // Bottom: a gradient, masked by a soft square so the mask math shows.
    const QSize canvas(manifest.width, manifest.height);
    auto background = makeLayer(QStringLiteral("Gradient"), QPointF(0, 0), QSizeF(canvas));
    background.imageFile = comp::uuidString(background.id) + QStringLiteral(".png");
    background.maskFile = comp::uuidString(background.id) + QStringLiteral(".mask.png");
    background.maskEnabled = false; // kept, but off: the project shows both states
    project.images.insert(background.id, gradient(canvas));
    project.masks.insert(background.id, squareMask(canvas));
    manifest.layers.push_back(background);

    // A folder at 85% holding the glow and the stripes.
    auto decoration = makeLayer(QStringLiteral("Decoration"), QPointF(0, 0), QSizeF(canvas));
    decoration.isGroup = true;
    decoration.opacity = 0.85;
    manifest.layers.push_back(decoration);

    auto glow = makeLayer(QStringLiteral("Glow"), QPointF(360, 160), QSizeF(620, 620));
    glow.parentID = decoration.id;
    glow.imageFile = comp::uuidString(glow.id) + QStringLiteral(".png");
    glow.blendMode = comp::BlendMode::Screen;
    glow.opacity = 0.9;
    project.images.insert(glow.id, softCircle(QSize(620, 620)));
    manifest.layers.push_back(glow);

    // A clipping base with a striped layer clipped to it: the stripes may only show where
    // the base covers, and the whole stack blends in the base's mode.
    auto ribbonBase = makeLayer(QStringLiteral("Ribbon"), QPointF(120, 520), QSizeF(940, 190));
    ribbonBase.parentID = decoration.id;
    ribbonBase.imageFile = comp::uuidString(ribbonBase.id) + QStringLiteral(".png");
    ribbonBase.blendMode = comp::BlendMode::Overlay;
    project.images.insert(ribbonBase.id, checker(QSize(940, 190)));
    manifest.layers.push_back(ribbonBase);

    auto ribbonClip = makeLayer(QStringLiteral("Ribbon Stripes"), QPointF(120, 520), QSizeF(940, 190));
    ribbonClip.parentID = decoration.id;
    ribbonClip.imageFile = comp::uuidString(ribbonClip.id) + QStringLiteral(".png");
    ribbonClip.blendMode = comp::BlendMode::LinearDodge;
    ribbonClip.maskSourceID = ribbonBase.id;
    project.images.insert(ribbonClip.id, stripes(QSize(940, 190)));
    manifest.layers.push_back(ribbonClip);

    // A badge with effects: a drop shadow below and a stroke around its edge.
    auto badge = makeLayer(QStringLiteral("Badge"), QPointF(900, 100), QSizeF(180, 180));
    badge.imageFile = comp::uuidString(badge.id) + QStringLiteral(".png");
    QImage badgeImage(180, 180, QImage::Format_RGBA8888);
    badgeImage.fill(Qt::transparent);
    {
        QPainter painter(&badgeImage);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(252, 248, 240, 255));
        painter.drawEllipse(QRectF(0, 0, 180, 180));
        painter.end();
    }
    project.images.insert(badge.id, badgeImage);
    QJsonObject shadow;
    shadow.insert(QStringLiteral("angle"), 90.0);
    shadow.insert(QStringLiteral("distance"), 14.0);
    shadow.insert(QStringLiteral("blur"), 18.0);
    shadow.insert(QStringLiteral("red"), 0.1);
    shadow.insert(QStringLiteral("green"), 0.05);
    shadow.insert(QStringLiteral("blue"), 0.02);
    shadow.insert(QStringLiteral("opacity"), 0.6);
    QJsonObject stroke;
    stroke.insert(QStringLiteral("size"), 6.0);
    stroke.insert(QStringLiteral("red"), 0.85);
    stroke.insert(QStringLiteral("green"), 0.35);
    stroke.insert(QStringLiteral("blue"), 0.2);
    stroke.insert(QStringLiteral("opacity"), 0.9);
    stroke.insert(QStringLiteral("inside"), false);
    QJsonObject badgeEffects;
    badgeEffects.insert(QStringLiteral("shadow"), shadow);
    badgeEffects.insert(QStringLiteral("stroke"), stroke);
    badge.passthrough.insert(QStringLiteral("effects"), badgeEffects);
    manifest.layers.push_back(badge);

    manifest.activeLayerID = glow.id;

    // A layer painted with the brush, through the same core call the canvas uses: three
    // strokes that also show the eraser and the soft edge.
    auto painted = makeLayer(QStringLiteral("Brush Work"), QPointF(0, 0), QSizeF(canvas));
    painted.imageFile = comp::uuidString(painted.id) + QStringLiteral(".png");
    QImage paintedPixels(canvas, QImage::Format_RGBA8888);
    paintedPixels.fill(Qt::transparent);
    {
        comp::BrushSettings brush;
        brush.diameter = 46;
        brush.hardness = 0.35;
        brush.opacity = 0.85;
        brush.color = QColor(20, 40, 70);
        comp::paintStroke(paintedPixels, QPointF(120, 210), QPointF(420, 130), brush);
        comp::paintStroke(paintedPixels, QPointF(420, 130), QPointF(700, 250), brush);

        brush.diameter = 24;
        brush.hardness = 1.0;
        brush.opacity = 1.0;
        brush.color = QColor(255, 214, 120);
        comp::paintStroke(paintedPixels, QPointF(180, 300), QPointF(660, 320), brush);

        comp::BrushSettings eraser = brush;
        eraser.diameter = 70;
        eraser.hardness = 0.15;
        eraser.erase = true;
        comp::paintDab(paintedPixels, QPointF(300, 260), eraser);
    }
    project.images.insert(painted.id, paintedPixels);
    manifest.layers.push_back(painted);

    // An adjustment layer on top: everything below it takes the Levels curve.
    auto levels = makeLayer(QStringLiteral("Levels 1"), QPointF(0, 0), QSizeF(canvas));
    QJsonObject levelsRange;
    levelsRange.insert(QStringLiteral("black"), 24.0);
    levelsRange.insert(QStringLiteral("gamma"), 1.0);
    levelsRange.insert(QStringLiteral("white"), 232.0);
    levelsRange.insert(QStringLiteral("outputBlack"), 0.0);
    levelsRange.insert(QStringLiteral("outputWhite"), 255.0);
    QJsonArray ranges;
    ranges.append(levelsRange);
    for (int i = 1; i < 4; ++i)
        ranges.append(QJsonObject{});
    QJsonObject levelsObject;
    levelsObject.insert(QStringLiteral("channel"), QStringLiteral("RGB"));
    levelsObject.insert(QStringLiteral("ranges"), ranges);
    QJsonObject adjustment;
    adjustment.insert(QStringLiteral("kind"), QStringLiteral("Levels"));
    adjustment.insert(QStringLiteral("levels"), levelsObject);
    levels.passthrough.insert(QStringLiteral("adjustment"), adjustment);
    manifest.layers.push_back(levels);

    QString error;
    if (!comp::saveProject(project, QDir(folder).filePath(QStringLiteral("Demo.comp")), &error)) {
        std::fprintf(stderr, "save failed: %s\n", qPrintable(error));
        return 1;
    }

    comp::Compositor compositor(project);
    const QImage flattened = compositor.render();
    const QString png = QDir(folder).filePath(QStringLiteral("Demo.png"));
    if (!flattened.save(png, "PNG")) {
        std::fprintf(stderr, "render could not be written\n");
        return 1;
    }
    std::printf("wrote %s (%d × %d), drew %d layer(s), skipped %d\n", qPrintable(png), flattened.width(),
                flattened.height(), compositor.drawnLayers(), compositor.unsupportedLayers());
    return 0;
}
