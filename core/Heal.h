#pragma once
//
// Healing and content-aware fill: the original app's own PatchMatch kernels, so a healed spot
// looks the way the macOS build makes it look.
//
// Both work on premultiplied pixels and take a coverage mask saying what to repair.

#include <QImage>
#include <QString>

namespace comp {

/// Spot Healing Brush modes, as the toolbar names them.
enum class HealMode {
    ContentAware = 0,  ///< rebuilds the spot from the picture around it (PatchMatch)
    CreateTexture = 1, ///< fills smoothly from the spot's edges, with matching grain
    ProximityMatch = 2 ///< copies texture from the nearest patch whose surroundings match
};

/// Repairs `pixels` (premultiplied RGBA) where `coverage` is 255, in place. `opacity` 0–1.
bool spotHeal(QImage &pixels, const QImage &coverage, double opacity, HealMode mode, quint32 seed,
              QString *reason = nullptr);

/// Content-Aware Fill: fills every covered pixel from the rest of the image.
bool contentAwareFill(QImage &pixels, const QImage &coverage, quint32 seed, QString *reason = nullptr);

} // namespace comp
