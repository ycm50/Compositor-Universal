#include "TabLayout.h"

#include <algorithm>

namespace comp {

QString tabOverflowLabel(int hidden)
{
    if (hidden <= 0)
        return QString();
    return hidden == 1 ? QStringLiteral("1 more tab")
                       : QStringLiteral("%1 more tabs").arg(hidden);
}

TabLayout projectTabOverflow(const QVector<QUuid> &order, const QHash<QUuid, double> &widths,
                            const QUuid &selected, double availableWidth,
                            const std::function<double(int)> &pillWidth)
{
    TabLayout layout;
    const int count = order.size();
    if (count <= 0)
        return layout;
    const auto widthOf = [&widths](const QUuid &id) { return widths.value(id, 0.0); };
    const auto rowWidth = [&widthOf](const QVector<QUuid> &visible, double pill) {
        double total = pill > 0 ? pill + kTabSpacing : 0.0;
        for (int i = 0; i < visible.size(); ++i) {
            total += widthOf(visible[i]);
            if (i + 1 < visible.size())
                total += kTabSpacing;
        }
        return total;
    };
    const auto laidOut = [&](const QVector<QUuid> &visible, double pill) {
        TabLayout result;
        double x = pill > 0 ? pill + kTabSpacing : 0.0;
        for (const QUuid &id : visible) {
            result.visible.push_back(TabSlot{ id, x, widthOf(id) });
            x += widthOf(id) + kTabSpacing;
        }
        for (const QUuid &id : order) {
            if (!visible.contains(id))
                result.hidden.push_back(id);
        }
        result.pillWidth = pill;
        result.contentWidth = rowWidth(visible, pill);
        return result;
    };

    // Nothing has measured the bar yet: show everything rather than guess.
    if (availableWidth <= 0)
        return laidOut(order, 0.0);

    // The most tabs that fit, trying from all of them downwards so the widest selection that fits
    // wins.
    for (int visibleCount = count; visibleCount >= 1; --visibleCount) {
        QVector<QUuid> visible;
        if (visibleCount == count) {
            visible = order;
        } else {
            QVector<QUuid> rightmost;
            for (int i = count - visibleCount; i < count; ++i)
                rightmost.push_back(order[i]);
            if (rightmost.contains(selected)) {
                visible = rightmost;
            } else {
                // The selected tab takes the first visible slot and the tabs after it make room: the
                // rightmost of the others fill the rest, in their own order.
                visible.push_back(selected);
                QVector<QUuid> others;
                for (const QUuid &id : order) {
                    if (id != selected)
                        others.push_back(id);
                }
                const int take = visibleCount - 1;
                for (int i = std::max(0, int(others.size()) - take); i < others.size(); ++i)
                    visible.push_back(others[i]);
            }
        }
        const int hiddenCount = count - visible.size();
        const double pill = hiddenCount > 0 ? pillWidth(hiddenCount) : 0.0;
        const double total = rowWidth(visible, pill);
        if (total <= availableWidth || visibleCount == 1)
            return laidOut(visible, pill);
    }
    return laidOut(order, 0.0);
}

} // namespace comp
