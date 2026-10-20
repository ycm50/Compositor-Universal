#include "Snap.h"

#include <QSize>

#include <algorithm>
#include <cmath>

namespace comp {

double snapValue(double value, const QVector<double> &targets, double tolerance, bool *snapped)
{
    if (snapped)
        *snapped = false;
    double best = value;
    double bestDistance = tolerance;
    for (const double target : targets) {
        const double distance = std::abs(target - value);
        if (distance > tolerance)
            continue;
        if (distance < bestDistance || (distance == bestDistance && target < best)) {
            best = target;
            bestDistance = distance;
            if (snapped)
                *snapped = true;
        }
    }
    return best;
}

SnapLines snapLinesFor(const QVector<double> &verticalGuides, const QVector<double> &horizontalGuides, QSize size)
{
    SnapLines lines;
    lines.vertical = verticalGuides;
    lines.horizontal = horizontalGuides;
    if (size.isValid()) {
        // The canvas edges and middle are always worth snapping to.
        for (const double x : {0.0, size.width() / 2.0, double(size.width())})
            lines.vertical.push_back(x);
        for (const double y : {0.0, size.height() / 2.0, double(size.height())})
            lines.horizontal.push_back(y);
    }
    std::sort(lines.vertical.begin(), lines.vertical.end());
    std::sort(lines.horizontal.begin(), lines.horizontal.end());
    return lines;
}

int guideAt(const QVector<GuideLine> &guides, const QPointF &point, double tolerance)
{
    int best = -1;
    double bestDistance = tolerance;
    for (int index = 0; index < guides.size(); ++index) {
        const GuideLine &guide = guides.at(index);
        const double distance = std::abs((guide.horizontal ? point.y() : point.x()) - guide.position);
        if (distance <= bestDistance){ 
            // A strictly nearer guide wins; equal distances keep the earlier one.
            if (best < 0 || distance < bestDistance) {
                best = index;
                bestDistance = distance;
            }
        }
    }
    return best;
}

} // namespace comp
