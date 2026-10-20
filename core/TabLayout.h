#pragma once
//
// How a row of project tabs is laid out when they do not all fit: the original's tab-overflow
// geometry, kept apart from the tab bar so the numbers can be checked without a window.
//
// The rule is that the rightmost tabs are the ones that stay — a tab is lost from the left as room
// runs out — and that a hidden selected tab is pinned into the first visible slot instead, with the
// tab that would have had it stepping aside, so the tab being worked on is never the one behind the
// pill.

#include <QHash>
#include <QString>
#include <QUuid>
#include <QVector>

#include <functional>

namespace comp {

/// One tab as it will be drawn: where it starts and how wide it is.
struct TabSlot {
    QUuid id;
    double x = 0;
    double width = 0;
};

struct TabLayout {
    QVector<TabSlot> visible;
    QVector<QUuid> hidden;
    double pillWidth = 0;
    double contentWidth = 0;
    bool hasPill() const { return pillWidth > 0; }
};

/// The gap between tabs, in the same units as the widths.
inline constexpr double kTabSpacing = 6;

/// Lays `order` out left to right in `availableWidth`. Tabs that do not fit go behind a pill whose
/// width comes from `pillWidth(hiddenCount)`. An unmeasured width (0 or less) shows everything rather
/// than guessing, and if only one tab can be shown it is the selected one.
TabLayout projectTabOverflow(const QVector<QUuid> &order, const QHash<QUuid, double> &widths,
                            const QUuid &selected, double availableWidth,
                            const std::function<double(int)> &pillWidth);

/// "1 more tab" or "N more tabs".
QString tabOverflowLabel(int hidden);

} // namespace comp
