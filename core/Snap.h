#pragma once
//
// Snapping: pulling a value onto a nearby guide, edge or centre line.
//
// Kept as its own small function because it is the part worth testing: which target wins, and how
// close is close enough.

#include <QPointF>
#include <QSize>
#include <QVector>

namespace comp {

/// `value`, moved to the nearest of `targets` that is within `tolerance` of it. Returns `value`
/// unchanged when none is close enough. Ties go to the smaller target, so a document edge wins
/// over the middle.
double snapValue(double value, const QVector<double> &targets, double tolerance, bool *snapped = nullptr);

/// The x positions a layer's left edge, centre and right edge would snap to, and likewise y.
struct SnapLines {
    QVector<double> vertical;
    QVector<double> horizontal;
};

/// Guides and canvas edges as snap lines, for a document of `size`.
SnapLines snapLinesFor(const QVector<double> &verticalGuides, const QVector<double> &horizontalGuides,
                       QSize size);

/// A guide as it is drawn: a row (`horizontal`) or a column at `position`.
struct GuideLine {
    bool horizontal = true;
    double position = 0;
};

/// Which guide lies within `tolerance` of `point`, or -1 for none. The nearest wins, and a tie
/// goes to the earlier guide so a click between two picks a stable one.
int guideAt(const QVector<GuideLine> &guides, const QPointF &point, double tolerance);

} // namespace comp
