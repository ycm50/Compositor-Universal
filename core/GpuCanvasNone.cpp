/// The build without a GPU backend: every call says so in words a person can act on, and the
/// compositor keeps using the CPU path. `GpuCanvasRhi.cpp` is compiled instead when Qt's RHI and a
/// graphics API are both available at build time; no shared source needs a feature macro.

#include "GpuCanvas.h"

namespace comp {

GpuInfo gpuInfo()
{
    GpuInfo info;
    info.available = false;
    info.reason = QStringLiteral("This build has no GPU backend; it was configured without Qt's RHI "
                                 "or without a graphics API to drive it.");
    return info;
}

QImage compositeLayersOnGpu(const QSize &size, const QVector<GpuLayer> &layers,
                            const QSize &tileSize)
{
    Q_UNUSED(size);
    Q_UNUSED(layers);
    Q_UNUSED(tileSize);
    return QImage();
}

} // namespace comp
