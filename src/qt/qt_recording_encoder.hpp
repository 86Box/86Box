/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "qt_recording_session.hpp"
#include <QImage>
#include <array>
#include <memory>
#include <vector>

class QDir;

namespace Recording {
struct AudioBlock {
    const void *stream;
    QString     slot, key;
    QByteArray  data;
    int         rate, gain;
    bool        wide, audible;
    qint64      time;
};
struct Byte {
    const void   *port;
    unsigned char value;
    qint64        time;
};
struct Batch {
    qint64                time = 0, bytes = 0;
    QVector<AudioBlock>   audio;
    QVector<Byte>         midi;
    std::array<QImage, 2> images;
};

struct Output;

class EncoderSet {
    std::vector<std::unique_ptr<Output>> outputs;
    void                                 fail(Output &out);

public:
    EncoderSet(const Group &g, const QString &program, const QDir &root, int &number, qint64 delay);
    ~EncoderSet();
    bool        push(const Batch &batch);
    void        finish(qint64 time);
    QStringList errors;
};
}
