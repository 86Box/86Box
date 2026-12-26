#include <gtest/gtest.h>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
extern "C" {
#include <86box/86box.h>
#include <86box/cdrom.h>
#include <86box/cdrom_image.h>
#include <86box/plat.h>
#include <86box/plat_dynld.h>
}

namespace {
class McnTest : public ::testing::Test {
protected:
    cdrom_t dev{};
    std::filesystem::path dir;

    void SetUp() override
    {
        dir = std::filesystem::temp_directory_path() /
              ("86box-mcn-" + std::to_string(reinterpret_cast<uintptr_t>(this)));
        std::filesystem::create_directories(dir);
        std::ofstream data(dir / "track.bin", std::ios::binary);
        data.seekp(640 * 2048 - 1);
        data.put(0);
        dev.bus_type = CDROM_BUS_ATAPI;
    }

    void TearDown() override
    {
        close();
        std::filesystem::remove_all(dir);
    }

    void close()
    {
        if (dev.local)
            dev.ops->close(dev.local);
        dev.local = nullptr;
        dev.ops = nullptr;
    }

    void open(const std::string &catalog)
    {
        close();
        {
            std::ofstream cue(dir / "disc.cue");
            cue << catalog << "\nFILE \"track.bin\" BINARY\n"
                << "  TRACK 01 MODE1/2048\n    INDEX 01 00:00:00\n";
        }
        dev.local = image_open(&dev, (dir / "disc.cue").string().c_str());
        // A cached position avoids unrelated sector decoding in these tests.
        dev.cached_sector = dev.subc_sector = dev.seek_pos = 0;
        dev.cached_subc.abs_f = 74;
    }

    std::array<uint8_t, 48> response(uint8_t format = 2)
    {
        std::array<uint8_t, 48> b;
        b.fill(0xa5);
        b[0] = format;
        cdrom_get_current_subchannel(&dev, b.data(), 1);
        return b;
    }
};

TEST_F(McnTest, CueCatalogPreservesLeadingZero)
{
    open("CATALOG 0123456789012");
    ASSERT_NE(dev.local, nullptr);
    const auto b = response();
    EXPECT_EQ(b[4], 0x80);
    EXPECT_EQ(std::string(reinterpret_cast<const char *>(&b[5]), 13), "0123456789012");
    EXPECT_EQ(b[18], 0);
    EXPECT_EQ(b[19], 74);
    EXPECT_EQ(b[20], 0xa5);
}

TEST_F(McnTest, QuotedCatalogAndBcdDrive)
{
    open("CATALOG \"9876543210987\"");
    ASSERT_NE(dev.local, nullptr);
    dev.is_bcd = 1;
    const auto b = response();
    EXPECT_EQ(b[4], 0x80);
    EXPECT_EQ(std::string(reinterpret_cast<const char *>(&b[5]), 13), "9876543210987");
    EXPECT_EQ(b[19], 0x74);
}

TEST_F(McnTest, MissingAndAllZeroCatalogAreNotValid)
{
    for (const auto &catalog : {"", "CATALOG 0000000000000"}) {
        open(catalog);
        ASSERT_NE(dev.local, nullptr);
        const auto b = response();
        EXPECT_EQ(b[4], 0);
        EXPECT_EQ(std::string(reinterpret_cast<const char *>(&b[5]), 13), "0000000000000");
    }
}

TEST_F(McnTest, MalformedCatalogIsRejected)
{
    for (const auto &catalog : {"CATALOG 123", "CATALOG 01234567890123",
                               "CATALOG 01234567890X2", "CATALOG \"0123456789012"}) {
        open(catalog);
        EXPECT_EQ(dev.local, nullptr) << catalog;
    }
}

TEST_F(McnTest, ReplacementDoesNotKeepPreviousCatalog)
{
    open("CATALOG 0123456789012");
    ASSERT_NE(dev.local, nullptr);
    EXPECT_EQ(response()[4], 0x80);
    open("");
    ASSERT_NE(dev.local, nullptr);
    EXPECT_EQ(response()[4], 0);
    close();
    dev.local = image_open(&dev, (dir / "track.bin").string().c_str());
    ASSERT_NE(dev.local, nullptr);
    EXPECT_EQ(response()[4], 0);
}

TEST_F(McnTest, ScsiFormatZeroContainsCatalog)
{
    open("CATALOG 0123456789012");
    ASSERT_NE(dev.local, nullptr);
    dev.bus_type = CDROM_BUS_SCSI;
    const auto b = response(0);
    EXPECT_EQ(b[12], 0x80);
    EXPECT_EQ(std::string(reinterpret_cast<const char *>(&b[13]), 13), "0123456789012");
    EXPECT_EQ(b[26], 0);
    EXPECT_EQ(b[27], 74);
}

TEST_F(McnTest, BackendWithoutCatalogCallbackIsNotValid)
{
    cdrom_ops_t ops{};
    dev.ops = &ops;
    const auto b = response();
    EXPECT_EQ(b[4], 0);
    dev.ops = nullptr;
}
}

extern "C" {
void *log_open(const char *) { return nullptr; }
void log_close(void *) {}
void log_fatal(void *, const char *, ...) { std::abort(); }
void warning(const char *, ...) {}
void fatal(const char *, ...) { std::abort(); }
// The image reader tests do not load MDS timing data or writable media.
int mds_dpm_get(const mds_dpm_t *, uint32_t, double *, double *) { return 0; }
void mds_dpm_free(mds_dpm_t *) {}
void *wimage_open(cdrom_t *, const char *, int) { return nullptr; }
uint64_t tsc;
uint64_t TIMER_USEC = 1ULL << 32;
void pclog(const char *, ...) {}
char *plat_get_string(int) { static char text[] = "image error"; return text; }
char *nvr_path(char *path) { return path; }
FILE *plat_fopen(const char *path, const char *mode) { return std::fopen(path, mode); }
FILE *plat_fopen64(const char *path, const char *mode) { return std::fopen(path, mode); }
FILE *rom_fopen(const char *path, char *mode) { return std::fopen(path, mode); }
void *dynld_module(const char *, dllimp_t *) { return nullptr; }
void dynld_close(void *) {}
track_file_t *viso_init(uint8_t, const char *, int *error) { *error = 1; return nullptr; }
void plat_tempfile(char *, char *, char *) { std::abort(); }
void path_get_dirname(char *dest, const char *path)
{
    const auto dir = std::filesystem::path(path).parent_path().string();
    std::memcpy(dest, dir.c_str(), dir.size() + 1);
}
#ifndef _WIN32
int stricmp(const char *a, const char *b)
{
    while (*a && std::tolower(static_cast<unsigned char>(*a)) == std::tolower(static_cast<unsigned char>(*b))) {
        ++a;
        ++b;
    }
    return std::tolower(static_cast<unsigned char>(*a)) - std::tolower(static_cast<unsigned char>(*b));
}
#endif
int path_abs(char *path) { return std::filesystem::path(path).is_absolute(); }
void path_normalize(char *) {}
void path_append_filename(char *dest, const char *base, const char *file)
{
    const auto path = (std::filesystem::path(base) / file).string();
    std::memmove(dest, path.c_str(), path.size() + 1);
}
}

namespace {
constexpr uint32_t kTrackStart  = 4202;  // Track 2, index 01.
constexpr uint32_t kTrack3Start = 8000;  // Track 3, index 01, no pregap.
constexpr uint32_t kLeadOut     = 20000;
uint32_t           mcn_sector     = 6927;
uint32_t           damaged_sector = 0xffffffff;
uint32_t           bad_sector     = 0xffffffff;

uint8_t
bcd(uint32_t v)
{
    return ((v / 10) << 4) | (v % 10);
}

/* Audio sectors with position Q frames, except for one catalog number frame,
   one frame with wrong contents and a bad CRC, and one unreadable sector. */
int
q_read_sector(const void *, uint8_t *buffer, const uint32_t lba)
{
    if (lba == bad_sector)
        return -1;

    uint8_t q[12] = {};
    memset(buffer, 0, 2448);
    if (lba == mcn_sector) {
        q[0] = 0x02;    // CTL 0, ADR 2
        q[9] = 0x27;    // AFRAME
    } else {
        const bool     track3 = lba >= kTrack3Start;
        const bool     index0 = lba < kTrackStart;
        const uint32_t rel    = track3 ? (lba - kTrack3Start) :
                                (index0 ? (kTrackStart - lba - 1) : (lba - kTrackStart));
        const uint32_t abs    = lba + 150 + ((lba == damaged_sector) ? 2 : 0);
        q[0] = 0x01;    // CTL 0, ADR 1
        q[1] = track3 ? 0x03 : 0x02;
        q[2] = index0 ? 0x00 : 0x01;
        q[3] = bcd(rel / 4500);
        q[4] = bcd((rel / 75) % 60);
        q[5] = bcd(rel % 75);
        q[7] = bcd(abs / 4500);
        q[8] = bcd((abs / 75) % 60);
        q[9] = bcd(abs % 75);
        const uint16_t crc = cdrom_crc16(0xffff, q, 10) ^ ((lba == damaged_sector) ? 0x8001 : 0);
        q[10] = crc >> 8;
        q[11] = crc & 0xff;
    }
    for (int i = 0; i < 12; i++)
        for (int j = 0; j < 8; j++)
            buffer[2352 + (i << 3) + j] = ((q[i] >> (7 - j)) & 0x01) << 6;
    return 1;
}

/* Data track 1, audio tracks 2 and 3. */
void
q_raw_track_info(const void *, int *num, uint8_t *buffer)
{
    const uint32_t   starts[4] = { 150, kTrackStart + 150, kTrack3Start + 150, kLeadOut + 150 };
    const uint8_t    points[4] = { 0x01, 0x02, 0x03, 0xa2 };
    raw_track_info_t *rti      = (raw_track_info_t *) buffer;

    for (int i = 0; i < 4; i++) {
        rti[i]         = {};
        rti[i].session = 1;
        rti[i].adr_ctl = (i == 0) ? 0x14 : 0x10;
        rti[i].point   = points[i];
        rti[i].pm      = starts[i] / 4500;
        rti[i].ps      = (starts[i] / 75) % 60;
        rti[i].pf      = starts[i] % 75;
    }
    *num = 4;
}

cdrom_ops_t
q_ops()
{
    cdrom_ops_t ops{};
    ops.read_sector        = q_read_sector;
    ops.get_raw_track_info = q_raw_track_info;
    return ops;
}

/* Current position as READ SUB-CHANNEL format 01h returns it, in MSF. */
std::array<uint8_t, 12>
q_position(cdrom_t &dev, uint32_t lba)
{
    std::array<uint8_t, 12> b{};
    b[0]              = 0x01;
    dev.seek_pos      = lba;
    dev.cached_sector = dev.subc_sector = -1;
    cdrom_get_current_subchannel(&dev, b.data(), 1);
    return b;
}
} // namespace

TEST(CurrentPosition, DamagedFrameContinuesThePosition)
{
    const cdrom_ops_t ops = q_ops();
    cdrom_t dev{};
    dev.bus_type   = CDROM_BUS_ATAPI;
    dev.cd_status  = CD_STATUS_PLAYING;
    dev.ops        = &ops;
    mcn_sector     = 0xffffffff;
    damaged_sector = 6930;

    (void) q_position(dev, 6926);
    const auto b = q_position(dev, 6930);
    EXPECT_EQ(b[7], 30);    // 01:34:30, not the frame's 01:34:32
    EXPECT_EQ(b[11], 28);   // 00:36:28
    damaged_sector = 0xffffffff;
}

TEST(CurrentPosition, CatalogFrameAfterATrackStartComesFromTheToc)
{
    const cdrom_ops_t ops = q_ops();
    cdrom_t dev{};
    dev.bus_type  = CDROM_BUS_ATAPI;
    dev.cd_status = CD_STATUS_PLAYING;
    dev.ops       = &ops;
    mcn_sector    = kTrack3Start + 2;

    (void) q_position(dev, kTrack3Start - 3);
    const auto b = q_position(dev, mcn_sector);
    EXPECT_EQ(b[2], 3);     // Track 3, not track 2 continued
    EXPECT_EQ(b[3], 1);
    EXPECT_EQ(b[11], 2);    // 00:00:02
}

TEST(CurrentPosition, PlayStartingOnACatalogFrameReportsTheTocPosition)
{
    const cdrom_ops_t ops = q_ops();
    cdrom_t dev{};
    dev.bus_type     = CDROM_BUS_ATAPI;
    dev.cd_status    = CD_STATUS_PLAYING;
    dev.ops          = &ops;
    mcn_sector       = 7000;
    // Handed to the audio thread, which has played nothing yet.
    dev.audio_handed = 1;
    dev.audio_sector = mcn_sector;

    std::array<uint8_t, 12> b{ 1 };
    cdrom_get_current_subchannel(&dev, b.data(), 1);
    EXPECT_EQ(b[1], 0x10);
    EXPECT_EQ(b[2], 2);
    EXPECT_EQ(b[6], 35);    // 01:35:25
    EXPECT_EQ(b[7], 25);
    EXPECT_EQ(b[10], 37);   // 00:37:23
    EXPECT_EQ(b[11], 23);
}

TEST(CurrentPosition, UnreadableSectorPlaysAsSilence)
{
    const cdrom_ops_t ops = q_ops();
    cdrom_t dev{};
    dev.bus_type  = CDROM_BUS_ATAPI;
    dev.cd_status = CD_STATUS_PLAYING;
    dev.sound_on  = 1;
    dev.ops       = &ops;
    mcn_sector    = 0xffffffff;
    bad_sector    = 5001;

    std::array<int16_t, 1176> out{};
    EXPECT_TRUE(cdrom_audio_render(&dev, 5000, dev.audio_gen, out.data()) >= 0);
    out.fill(0x1234);
    EXPECT_EQ(cdrom_audio_render(&dev, bad_sector, dev.audio_gen, out.data()), 0);
    for (const int16_t v : out)
        ASSERT_EQ(v, 0);
    EXPECT_EQ(dev.audio_failed, 0u);   // Play goes on.
    EXPECT_EQ(dev.audio_q_lba, 5000u); // The bad sector published no frame.
    bad_sector = 0xffffffff;
}

TEST(CurrentPosition, CatalogFrameContinuesThePosition)
{
    cdrom_ops_t ops{};
    ops.read_sector = q_read_sector;
    cdrom_t dev{};
    dev.bus_type  = CDROM_BUS_ATAPI;
    dev.cd_status = CD_STATUS_PLAYING;
    dev.ops       = &ops;
    mcn_sector    = 6927;

    auto b = q_position(dev, mcn_sector - 4);
    EXPECT_EQ(b[7], 23);    // 01:34:23
    EXPECT_EQ(b[11], 21);   // 00:36:21

    b = q_position(dev, mcn_sector);
    EXPECT_EQ(b[1], 0x10);  // ADR 1, CTL 0
    EXPECT_EQ(b[2], 2);
    EXPECT_EQ(b[3], 1);
    EXPECT_EQ(b[5], 1);
    EXPECT_EQ(b[6], 34);
    EXPECT_EQ(b[7], 27);    // 01:34:27, not 00:00:27
    EXPECT_EQ(b[9], 0);
    EXPECT_EQ(b[10], 36);
    EXPECT_EQ(b[11], 25);
}

TEST(CurrentPosition, CatalogFrameInIndexZeroCountsDown)
{
    cdrom_ops_t ops{};
    ops.read_sector = q_read_sector;
    cdrom_t dev{};
    dev.bus_type  = CDROM_BUS_ATAPI;
    dev.cd_status = CD_STATUS_PLAYING;
    dev.ops       = &ops;
    mcn_sector    = kTrackStart - 7;

    auto b = q_position(dev, kTrackStart - 10);
    EXPECT_EQ(b[3], 0);
    EXPECT_EQ(b[11], 9);

    b = q_position(dev, mcn_sector);
    EXPECT_EQ(b[3], 0);     // Still index 00
    EXPECT_EQ(b[11], 6);    // 9 - 3
    EXPECT_EQ(b[7], (kTrackStart - 7 + 150) % 75);
}
