#include "Thumbnail.h"

#include "Surface.h"

#include <QPainter>
#include <QTransform>

#include <algorithm>

namespace comp {

QSize thumbnailFittedSize(QSize canvas, int box)
{
    if (box <= 0)
        return QSize();
    if (canvas.width() <= 0 || canvas.height() <= 0)
        return QSize(box, box);
    const double scale = double(box) / double(std::max(canvas.width(), canvas.height()));
    const int width = std::max(1, int(std::lround(canvas.width() * scale)));
    const int height = std::max(1, int(std::lround(canvas.height() * scale)));
    return QSize(width, height);
}

QImage layerThumbnail(const QImage &pixels, const Transform &placement, QSize canvas, int box)
{
    const QSize fitted = thumbnailFittedSize(canvas, box);
    if (!fitted.isValid() || fitted.isEmpty())
        return QImage();

    QImage picture(fitted, QImage::Format_RGBA8888);
    {
        // The checkerboard, in squares that stay the same size however small the picture is, so an
        // empty area reads as empty rather than as a flat gray.
        constexpr int square = 8;
        picture.fill(QColor(190, 190, 190));
        QPainter checker(&picture);
        checker.setPen(Qt::NoPen);
        checker.setBrush(QColor(150, 150, 150));
        for (int y = 0; y < fitted.height(); y += square) {
            for (int x = (y / square) % 2 == 0 ? 0 : square; x < fitted.width(); x += square * 2)
                checker.fillRect(QRect(x, y, square, square), QColor(150, 150, 150));
        }
    }

    if (pixels.isNull() || canvas.width() <= 0 || canvas.height() <= 0 || !placement.isValid())
        return picture;

    // Canvas space maps to the picture by one scale, the same on both axes because the fitted size
    // keeps the canvas's aspect.
    const double scale = double(fitted.width()) / double(canvas.width());
    const QPointF centre = placement.center();
    QTransform transform;
    transform.translate(centre.x() * scale, centre.y() * scale);
    transform.rotate(placement.rotation);
    const double width = placement.size.width() > 0 ? placement.size.width() : pixels.width();
    const double height = placement.size.height() > 0 ? placement.size.height() : pixels.height();
    transform.scale((placement.flipX ? -1.0 : 1.0) * scale * width / double(pixels.width()),
                    (placement.flipY ? -1.0 : 1.0) * scale * height / double(pixels.height()));
    transform.translate(-double(pixels.width()) / 2.0, -double(pixels.height()) / 2.0);

    QPainter painter(&picture);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter.setTransform(transform);
    painter.drawImage(QPointF(0, 0), toPremultiplied(pixels));
    return picture;
}

QImage downsampleForDisplay(const QImage &image, QSize target)
{
    if (image.isNull() || !target.isValid())
        return image;
    // Never bigger than the target: a navigator shows the picture, not an enlargement of it.
    QSize wanted = image.size().scaled(target, Qt::KeepAspectRatio);
    if (wanted.width() >= image.width() && wanted.height() >= image.height())
        return image;
    if (wanted.isEmpty())
        wanted = QSize(1, 1);
    // A nearest-neighbour pass down to twice the target takes most of the work cheaply, and the last
    // smooth pass from there is where the quality comes from.
    const double ratio = double(image.width()) / double(wanted.width());
    QImage step = image;
    if (ratio > 2.0) {
        QSize middle(wanted.width() * 2, wanted.height() * 2);
        if (middle.width() < image.width() && middle.height() < image.height())
            step = image.scaled(middle, Qt::IgnoreAspectRatio, Qt::FastTransformation);
    }
    return step.scaled(wanted, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}
} // namespace comp
