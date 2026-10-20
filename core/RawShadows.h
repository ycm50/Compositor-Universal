#pragma once
//
// Camera Raw's Shadows.
//
// Photoshop's Shadows adapts region by region: a dark area sitting under brighter ones is lifted far
// more than the same tone in a picture that is dark all over, and the texture inside it is stretched.
// So it is not a color table but a pass of its own, over coefficients fitted to Photoshop's renders of
// some 260 photographs (`assets/rawshadows.bin`).
//
// Photoshop works a picture under about 1020 pixels on its long side differently, lifting much less,
// so the file holds two sets; which one applies goes by the layer's own size, which is why a preview
// drawn smaller matches the full-size result.

#include <QImage>
#include <QString>

#include <optional>

namespace comp {

class RawShadows {
public:
    static const RawShadows &shared();

    /// Where the asset is. Set once at start-up; the default looks beside the executable and in the
    /// source tree the build was configured from.
    static void setAssetPath(const QString &path);

    bool valid() const { return m_tables.has_value(); }

    /// Applies Shadows at `amount` (−100…100) to premultiplied RGBA8888. `scale` is pixels here per
    /// layer pixel, so a preview picks the set its layer would. Nothing happens at zero.
    void apply(QImage &pixels, double amount, double scale = 1) const;

private:
    struct Tables {
        double normalFrom = 1020;
        QVector<double> amounts;
        /// By set (small, then normal), then by amount, then the fitted terms.
        QVector<QVector<QVector<float>>> coefficients;
        int xCount = 0;
        int kCount = 0;
        float xLow = 0, xStep = 1, kLow = 0, kStep = 1;
    };

    bool load(const QString &path);
    std::optional<Tables> m_tables;
};

} // namespace comp
