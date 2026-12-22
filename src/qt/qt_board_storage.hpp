// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "qt_board_templates.hpp"

namespace Expansion::Templates {

inline void placeStorage(Layout &layout, Placement &plan, QVector<Component> headers,
                         const QVector<Component> &observed, bool mirrored, bool at=false)
{
    if (headers.isEmpty()) return;
    const auto board = layout.outline.boundingRect();
    const double unit = 1. / layout.modelScale();
    // Four 0.1-inch grid spaces leave 1.36 mm between 8.8 mm IDC shrouds.
    const double pitch = 10.16 * unit;
    const bool sideways = layout.rear == "top" || layout.rear == "bottom";
    const bool reverse = layout.rear == "right" || layout.rear == "bottom";

    // Keep channel order within each family, even if a SCSI header arrived first.
    auto rank = [](const Component &c) {
        return c.kind == "header_ide" ? 0 : c.kind == "header_fdc" ? 1 : 2;
    };
    std::stable_sort(headers.begin(), headers.end(), [&](const auto &a, const auto &b) {
        return rank(a) < rank(b);
    });

    QVector<QRectF> anchors(headers.size());
    QVector<QSizeF> sizes;
    for (const auto &c : headers)
        sizes.append(connectorSize(c.kind) * unit);
    for (const auto &c : observed) {
        const auto box = c.footprint.boundingRect();
        if (box.isEmpty() || !board.contains(box.center())) continue;
        for (int i = 0; i < headers.size(); ++i) {
            if (headers[i].kind != c.kind || !anchors[i].isEmpty()) continue;
            anchors[i] = box;
            break;
        }
    }

    // Try the entire bank first. On a crowded board split off the last
    // connector(s) before separating the two IDE channels.
    const int count = int(headers.size());
    for (int first = 0; first < count;) {
        int n = count - first;
        QRectF best;
        bool vertical = false;
        for (; n > 0; --n) {
            double length = 0, thickness = 0;
            int anchor = -1;
            for (int i = first; i < first + n; ++i) {
                length = std::max(length, double(sizes[i].width()));
                thickness = std::max(thickness, double(sizes[i].height()));
                if (anchor < 0 && !anchors[i].isEmpty()) anchor = i;
            }
            const double span = (n - 1) * pitch + thickness;
            const double inset = span / 2 + 4 * unit;
            const bool preferred = !sideways;
            for (int turn = 0; turn < 2; ++turn) {
                const bool upright = turn ? !preferred : preferred;
                const QSizeF size = upright ? QSizeF(span, length) : QSizeF(length, span);
                QPointF target;
                if (anchor >= 0) {
                    const double offset = ((n - 1) / 2. - (anchor - first)) * pitch;
                    target = anchors[anchor].center() + (upright ? QPointF(offset, 0) : QPointF(0, offset));
                } else {
                    // Work in rear-to-front, top-to-bottom coordinates.
                    const double depth = sideways ? board.height() : board.width();
                    const double width = sideways ? board.width() : board.height();
                    double x = at ? 63 * unit : depth - inset;
                    double y = at ? 48 * unit : width * .43;
                    if (at) {
                        for (const auto &part : layout.components) {
                            if (part.kind!="power_at") continue;
                            const auto power=part.footprint.boundingRect().center()-board.topLeft();
                            x=sideways ? power.y() : power.x();
                            if (reverse) x=depth-x;
                            break;
                        }
                    }
                    if (reverse) x = depth - x;
                    if (reverse!=mirrored) y = width - y;
                    target = board.topLeft() + (sideways ? QPointF(y, x) : QPointF(x, y));
                }

                // Probe on a copy. Only the winning shrouds become obstacles,
                // leaving the ends of the shorter FDC header free.
                Placement trial = plan;
                // Reserve the case-switch strip. A split bank is preferable
                // to squeezing a row of IDC sockets between expansion cards.
                const bool low = reverse!=mirrored;
                const auto strip = 22*unit;
                trial.reserve(sideways ? QRectF(low ? board.left() : board.right()-strip,
                                               board.top(),strip,board.height())
                                       : QRectF(board.left(),low ? board.top() : board.bottom()-strip,
                                                board.width(),strip),0);
                best = trial.take(size,target,false,.8*unit);
                if (best.isEmpty() && n==1 && turn) {
                    trial=plan;
                    best=trial.take(size,target,true,.2*unit);
                    if (!best.isEmpty()) {
                        vertical=best.height()>best.width();
                        break;
                    }
                }
                if (!best.isEmpty()) {
                    vertical = upright;
                    break;
                }
            }
            if (!best.isEmpty()) break;
        }
        if (best.isEmpty()) {
            ++first;
            continue;
        }
        for (int j = 0; j < n; ++j) {
            const int i = first + j;
            const double offset = (j - (n - 1) / 2.) * pitch;
            QRectF body(QPointF(), vertical ? sizes[i].transposed() : sizes[i]);
            body.moveCenter(best.center() + (vertical ? QPointF(offset, 0) : QPointF(0, offset)));
            if (vertical) {
                if (reverse!=mirrored) body.moveBottom(best.bottom());
                else body.moveTop(best.top());
            } else {
                if (reverse) body.moveRight(best.right());
                else body.moveLeft(best.left());
            }
            plan.reserve(body, .8 * unit);
            headers[i].footprint = QPolygonF(body);
            layout.components.append(headers[i]);
        }
        first += n;
    }
}

} // namespace Expansion::Templates
