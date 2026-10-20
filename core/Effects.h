#pragma once
//
// Layer effects: stroke, drop shadow, color overlay, inner shadow, outer glow and inner glow,
// on a layer's own pixels.
//
// The shapes come from the layer's alpha, exactly as the original builds them: a soft glow is
// that alpha blurred, a stroke is the difference between the alpha grown by a square reach and
// the alpha itself, and the inner effects are one minus a blurred (or offset) alpha.

#include <QColor>
#include <QImage>
#include <QJsonObject>

#include <optional>

namespace comp {

struct StrokeEffect {
    bool enabled = true;
    double size = 4;
    QColor color{0, 0, 0};
    double opacity = 1;
    bool inside = false;
};

struct ShadowEffect {
    bool enabled = true;
    double angle = 90;
    double distance = 20;
    double blur = 20;
    QColor color{0, 0, 0};
    double opacity = 0.5;

    /// Where the shadow sits, in layer pixels: away from the light, y growing downward.
    QPointF offset() const;
};

struct ColorOverlayEffect {
    bool enabled = true;
    QColor color{0, 0, 0};
    double opacity = 1;
};

struct InnerShadowEffect {
    bool enabled = true;
    double angle = 90;
    double distance = 10;
    double blur = 10;
    QColor color{0, 0, 0};
    double opacity = 0.5;
    QPointF offset() const;
};

struct OuterGlowEffect {
    bool enabled = true;
    double size = 20;
    QColor color{255, 255, 255};
    double opacity = 0.75;
};

struct InnerGlowEffect {
    bool enabled = true;
    double size = 10;
    QColor color{255, 255, 255};
    double opacity = 0.75;
};

struct LayerEffects {
    std::optional<StrokeEffect> stroke;
    std::optional<ShadowEffect> shadow;
    std::optional<ColorOverlayEffect> colorOverlay;
    std::optional<InnerShadowEffect> innerShadow;
    std::optional<OuterGlowEffect> outerGlow;
    std::optional<InnerGlowEffect> innerGlow;

    bool isEmpty() const;
    bool hasVisible() const;
    /// Room the effects need around the layer's pixels, in pixels.
    double margin() const;
};

std::optional<LayerEffects> effectsFromJson(const QJsonObject &json);
QJsonObject effectsToJson(const LayerEffects &effects, const QJsonObject &raw);

/// The layer with its effects drawn around and over it. `painted` is premultiplied and already
/// masked; the result is the same size, premultiplied, and already includes room for the
/// effects (the caller grows the box by `margin()` before painting).
QImage renderEffects(const QImage &painted, const LayerEffects &effects);

} // namespace comp
