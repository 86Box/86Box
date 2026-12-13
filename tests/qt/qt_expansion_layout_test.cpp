/*
 * 86Box    Physical expansion layout checks.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qt_expansion_layout.hpp"

#include <QDir>
#include <QDebug>
#include <algorithm>

using namespace Expansion;

static bool
checkBoard(const QDir &directory, const QString &name)
{
    Layout board;
    QString error;
    if (!readLayout(directory.filePath(name + ".json"), name, board, error)) {
        qWarning() << error;
        return false;
    }
    if (board.connectors.isEmpty() || board.outline.isEmpty())
        return false;

    QVector<QRectF> bank;
    for (const auto &part : board.components) {
        if (part.type != Part::Memory || part.kind == "ram_dip_socket")
            continue;
        const auto rect = part.footprint.boundingRect();
        for (const auto &other : bank)
            if (rect.intersects(other))
                return false;
        bank.append(rect);
    }
    if (name == "m5ata") {
        if (bank.size() != 6 || board.connectors.size() != 7)
            return false;
        std::sort(bank.begin(), bank.end(), [](const auto &a, const auto &b) { return a.top() < b.top(); });
        for (int j = 0; j < bank.size(); ++j) {
            if (bank[j].left() != bank[0].left() || bank[j].width() != bank[j < 4 ? 0 : 4].width())
                return false;
            if (j > 0) {
                const qreal gap = bank[j].top() - bank[j - 1].bottom();
                if (gap < bank[j].height() * (j == 4 ? .55 : .25))
                    return false;
            }
        }
        return bank[4].width() > bank[0].width();
    }
    if (name == "5ax") {
        for (const auto &r : bank)
            if (r.top() != bank.first().top() || r.height() != bank.first().height())
                return false;
        return bank.size() == 3;
    }
    if (name == "asus386") {
        const auto split = board.outline.boundingRect().center().x();
        const auto left = std::count_if(bank.begin(), bank.end(), [split](const QRectF &r) {
            return r.left() < split;
        });
        return bank.size() == 8 && left == 4;
    }
    return true;
}

int
main(int argc, char **argv)
{
    if (argc != 2)
        return 1;
    const QDir directory(QString::fromLocal8Bit(argv[1]));
    const auto files = directory.entryList({"*.json"}, QDir::Files);
    for (const auto &file : files) {
        if (!checkBoard(directory, QFileInfo(file).baseName())) {
            qWarning() << "Invalid board layout or memory bank" << file;
            return 1;
        }
    }
    return files.contains("5ax.json") && files.contains("m5ata.json") && files.contains("asus386.json") ? 0 : 1;
}
