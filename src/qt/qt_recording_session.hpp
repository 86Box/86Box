/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include "qt_recording.hpp"

namespace Recording {
// An embedded track always belongs to its video. A standalone audio file
// can share that encoder when it has the same recording schedule.
struct Group {
    int     media;
    Targets files;
    Target  track;
    bool    keepTrack = false;

    const Target &first() const { return files.first(); }
    QString       key() const { return QString::number(media) + "/" + first().id; }

    QString title() const
    {
        QStringList names;
        for (const auto &file : files)
            names << file.name;
        if (keepTrack)
            names << track.name;
        return names.join(QStringLiteral(" + "));
    }
};

namespace Session {
    struct State {
        bool available, running, paused;
    };
    struct Snapshot {
        QVector<State> states;
        qint64         elapsed = 0;
        bool           pending = false;
    };

    QString        folder();
    QStringList    reap(bool shutdown = false);
    QVector<Group> groups();
    void           change(const QString &key, bool stop, bool paused);
    QString        start(const QVector<Group> &groups, const QString &key, bool startup);
    Snapshot       snapshot(const QVector<Group> &groups);
}
}
