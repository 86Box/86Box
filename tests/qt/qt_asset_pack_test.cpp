/* SPDX-License-Identifier: GPL-2.0-or-later
 * Link with qt_asset_pack.cpp and Qt Core. Put the full RCC next to this test. */
#include "qt_asset_pack.hpp"
#include <86box/ide_power.h>
#include <QCoreApplication>
#include <QDirIterator>
#include <QFile>
#include <QTemporaryDir>
#include <QStandardPaths>
#include <cstring>
#include <cstdio>

static QByteArray overrides;
extern "C" {
void (*ide_power_load_profile)(const char *, ide_power_profile_t *);
int (*asset_pack_path)(const char *, char *, int);
int asset_getfile(const char *name, char *path, int size)
{
    if (overrides.isEmpty() || overrides.size() >= size || std::strcmp(name,"assets/ide_power.json"))
        return 0;
    std::memcpy(path, overrides.constData(), overrides.size()+1);
    return 1;
}
}

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "Line %d: %s\n", __LINE__, #expr); return 1; } } while (0)
int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QStandardPaths::setTestModeEnabled(true);
    initializeAssetPack();
    CHECK(ide_power_load_profile && asset_pack_path);
    CHECK(QFile::exists(":/assets/expansion/m5ata.json"));
    CHECK(QFile::exists(":/expansion/cpu.json"));
    CHECK(!assetCatalog("cards.json").value("cards").toObject().isEmpty());
    CHECK(assetCatalog("drives.json").value("hdd").toObject().contains("1997_5400rpm"));
    char path[1024] = {};
    for (const auto *name : {"assets/sounds/hdd/hdd_audio_profiles.cfg",
                             "assets/sounds/fdd/fdd_audio_profiles.cfg", "assets/fonts/unifont-17.0.05.otf"}) {
        CHECK(asset_pack_path(name, path, sizeof(path)));
        CHECK(QFile::exists(QString::fromUtf8(path)));
    }
    QDirIterator wav(":/assets/sounds", {"*.wav"}, QDir::Files, QDirIterator::Subdirectories);
    CHECK(wav.hasNext());
    CHECK(asset_pack_path(wav.next().mid(2).toUtf8().constData(), path, sizeof(path)));
    CHECK(!asset_pack_path("assets/sounds/../ide_power.json", path, sizeof(path)));
    CHECK(!asset_pack_path("assets/sounds/hdd/hdd_audio_profiles.cfg", path, 4));
    auto profile = [](const char *id) {
        ide_power_profile_t p = {};
        p.idle_report = 128;
        ide_power_load_profile(id, &p);
        return p;
    };
    CHECK(profile("unknown").standby[1] == 5);
    CHECK(profile("CP3024").standby[255] == 1100);
    CHECK(profile("CP2064").standby[255] == 1000);
    CHECK(profile("TM10A462").standby[241] == 30);
    CHECK(profile("CY2110A").standby[1] == 60);
    CHECK(profile("CR43A013").standby[252] == 75600);
    CHECK(profile("DK23BA20").standby[253] == 1800);
    CHECK(profile("2B020H1").standby[253] == 36000);
    CHECK(profile("MPD3043AT").standby[253] == 28800);
    QTemporaryDir tmp;
    CHECK(tmp.isValid());
    QFile patch(tmp.filePath("ide_power.json"));
    CHECK(patch.open(QIODevice::WriteOnly));
    patch.write(R"({"profiles":{"custom":{"standby":[[1,2,7,3]]}},"drives":{"1997_5400rpm":"custom"}})");
    patch.close();
    overrides = patch.fileName().toUtf8();
    CHECK(profile("1997_5400rpm").standby[2] == 10);
    CHECK(profile("1997_5400rpm").standby[1] == 7);
    CHECK(profile("1997_5400rpm").standby[3] == 15);
    CHECK(profile("CP3024").standby[1] == 60);
    CHECK(patch.open(QIODevice::WriteOnly));
    patch.write(R"({"profiles":{"bad":{"standby":[[1,256,7]]}},"drives":{"unknown":"bad"}})");
    patch.close();
    CHECK(profile("unknown").standby[1] == 0); // Keep the caller's safe fallback.
    std::puts("Asset pack and IDE profiles passed");
    return 0;
}
