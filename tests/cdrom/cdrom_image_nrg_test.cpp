/* Nero (.nrg) image loading, checked against generated images whose sectors
   carry their own position in the file. The platform stubs are shared with
   cdrom_mcn_test.cpp, which is linked into the same test binary. */
#include <gtest/gtest.h>
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>
extern "C" {
#include <86box/86box.h>
#include <86box/cdrom.h>
#include <86box/cdrom_image.h>
}

namespace {
constexpr uint32_t kPregap = 150;

using Bytes = std::vector<uint8_t>;

void
put_be(Bytes &b, uint64_t v, int n)
{
    for (int i = n - 1; i >= 0; i--)
        b.push_back((v >> (i * 8)) & 0xff);
}

uint8_t
bcd(int v)
{
    return ((v / 10) << 4) | (v % 10);
}

struct DaoTrack {
    uint16_t sector_size;
    uint8_t  mode;
    uint64_t index0, index1, end;
};

struct TaoTrack {
    uint64_t offset, length;
    uint32_t mode, start_lba;
};

struct Cue {
    uint8_t ctl_adr, track, index;
    int32_t lba;
};

class NrgTest : public ::testing::Test {
protected:
    cdrom_t               dev{};
    std::filesystem::path dir;
    Bytes                 image;
    Bytes                 chunks;

    void SetUp() override
    {
        dir = std::filesystem::temp_directory_path() /
              ("86box-nrg-" + std::to_string(reinterpret_cast<uintptr_t>(this)));
        std::filesystem::create_directories(dir);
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
        dev.ops   = nullptr;
    }

    /* Each sector is filled with its little-endian index in the file. */
    void add_sectors(uint32_t sector_size, uint32_t sectors)
    {
        const uint32_t first = image.size() / sector_size;
        for (uint32_t s = first; s < first + sectors; s++)
            for (uint32_t i = 0; i < sector_size; i += 4) {
                image.push_back(s & 0xff);
                image.push_back((s >> 8) & 0xff);
                image.push_back((s >> 16) & 0xff);
                image.push_back((s >> 24) & 0xff);
            }
    }

    void chunk(const char *id, const Bytes &data)
    {
        chunks.insert(chunks.end(), id, id + 4);
        put_be(chunks, data.size(), 4);
        chunks.insert(chunks.end(), data.begin(), data.end());
    }

    void cuex(const std::vector<Cue> &cues)
    {
        Bytes b;
        for (const auto &c : cues) {
            b.push_back(c.ctl_adr);
            b.push_back(c.track == 0xaa ? 0xaa : bcd(c.track));
            b.push_back(bcd(c.index));
            b.push_back(0);
            put_be(b, static_cast<uint32_t>(c.lba), 4);
        }
        chunk("CUEX", b);
    }

    void cues(const std::vector<Cue> &cues)
    {
        Bytes b;
        for (const auto &c : cues) {
            const int f = c.lba + 150;
            b.push_back(c.ctl_adr);
            b.push_back(c.track == 0xaa ? 0xaa : bcd(c.track));
            b.push_back(bcd(c.index));
            b.push_back(0);
            b.push_back(0);
            b.push_back(bcd(f / 75 / 60));
            b.push_back(bcd((f / 75) % 60));
            b.push_back(bcd(f % 75));
        }
        chunk("CUES", b);
    }

    void dao(bool v2, const std::vector<DaoTrack> &tracks, uint8_t first = 1,
             const char *upc = "")
    {
        Bytes b;
        put_be(b, 0, 4);
        Bytes u(14, 0);
        std::memcpy(u.data(), upc, std::strlen(upc));
        b.insert(b.end(), u.begin(), u.end());
        put_be(b, 0, 2);
        b.push_back(first);
        b.push_back(first + tracks.size() - 1);
        for (const auto &t : tracks) {
            b.insert(b.end(), 12, 0); /* ISRC */
            put_be(b, t.sector_size, 2);
            b.push_back(t.mode);
            b.insert(b.end(), 3, 0);
            put_be(b, t.index0, v2 ? 8 : 4);
            put_be(b, t.index1, v2 ? 8 : 4);
            put_be(b, t.end, v2 ? 8 : 4);
        }
        chunk(v2 ? "DAOX" : "DAOI", b);
    }

    void tao(int version, const std::vector<TaoTrack> &tracks)
    {
        Bytes b;
        for (const auto &t : tracks) {
            put_be(b, t.offset, version == 2 ? 8 : 4);
            put_be(b, t.length, version == 2 ? 8 : 4);
            put_be(b, t.mode, 4);
            if (version >= 1) {
                put_be(b, t.start_lba, 4);
                put_be(b, 0, 4);
            }
            if (version == 2)
                put_be(b, t.length / 2048, 4);
        }
        chunk(version == 0 ? "TINF" : (version == 1 ? "ETNF" : "ETN2"), b);
    }

    void sinf(uint32_t tracks)
    {
        Bytes b;
        put_be(b, tracks, 4);
        chunk("SINF", b);
    }

    bool open(bool v2 = true)
    {
        close();
        {
            std::ofstream out(dir / "disc.nrg", std::ios::binary);
            Bytes         all = image;
            const uint64_t first = all.size();
            all.insert(all.end(), chunks.begin(), chunks.end());
            all.insert(all.end(), { 'E', 'N', 'D', '!', 0, 0, 0, 0 });
            if (v2) {
                all.insert(all.end(), { 'N', 'E', 'R', '5' });
                put_be(all, first, 8);
            } else {
                all.insert(all.end(), { 'N', 'E', 'R', 'O' });
                put_be(all, first, 4);
            }
            out.write(reinterpret_cast<const char *>(all.data()), all.size());
        }
        dev.local = image_open(&dev, (dir / "disc.nrg").string().c_str());
        return dev.local != nullptr;
    }

    /* Absolute frame (LBA + 150) of a track start. */
    uint32_t track_pos(int track)
    {
        track_info_t ti{};
        EXPECT_TRUE(dev.ops->get_track_info(dev.local, track, 0, &ti));
        return (ti.m * 60 + ti.s) * 75 + ti.f;
    }

    uint8_t track_attr(int track)
    {
        track_info_t ti{};
        EXPECT_TRUE(dev.ops->get_track_info(dev.local, track, 0, &ti));
        return ti.attr;
    }

    struct Raw {
        uint8_t session, attr, tno, point, extra[4], m, s, f;
        uint32_t frame() const { return (m * 60 + s) * 75 + f; }
    };

    std::vector<Raw> raw_toc()
    {
        std::array<uint8_t, 256 * 11> buf{};
        int                          num = 0;
        dev.ops->get_raw_track_info(dev.local, &num, buf.data());
        std::vector<Raw> out(num);
        std::memcpy(out.data(), buf.data(), num * sizeof(Raw));
        return out;
    }

    /* Point A2h of the last session holds the lead-out start. */
    uint32_t lead_out(int session = 0)
    {
        uint32_t lo = 0;
        for (const auto &r : raw_toc())
            if (r.point == 0xa2 && (!session || r.session == session))
                lo = r.frame();
        return lo;
    }

    /* File sector that the image returns for a disc LBA. Cooked data is
       placed after the 16-byte sync and header, raw data at the start. */
    uint32_t file_sector(uint32_t lba, int offset = 16)
    {
        std::array<uint8_t, 2448> buf{};
        EXPECT_GT(dev.ops->read_sector(dev.local, buf.data(), lba), 0) << "LBA " << lba;
        const uint8_t *p = buf.data() + offset;
        return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24);
    }

    /* Index number in the Q subchannel that the image builds for a disc LBA. */
    int q_index(uint32_t lba)
    {
        std::array<uint8_t, 2448> buf{};
        EXPECT_GT(dev.ops->read_sector(dev.local, buf.data(), lba), 0) << "LBA " << lba;
        uint8_t q = 0;
        for (int j = 0; j < 8; j++)
            q = (q << 1) | ((buf[2352 + 2 * 8 + j] >> 6) & 1);
        return ((q >> 4) * 10) + (q & 0x0f);
    }

    /* Absolute frame just past the end of a track. */
    uint32_t track_end(int track)
    {
        track_info_t ti{};
        EXPECT_TRUE(dev.ops->get_track_info(dev.local, track, 1, &ti));
        return (ti.m * 60 + ti.s) * 75 + ti.f;
    }
};

TEST_F(NrgTest, DaoDataTrack)
{
    add_sectors(2048, 150 + 300);
    cuex({ { 0x41, 0, 0, -150 }, { 0x41, 1, 0, -150 }, { 0x41, 1, 1, 0 }, { 0x41, 0xaa, 1, 300 } });
    dao(true, { { 2048, 0x00, 0, 150 * 2048, 450 * 2048 } });
    sinf(1);
    ASSERT_TRUE(open());
    EXPECT_EQ(track_pos(1), kPregap);
    EXPECT_EQ(track_attr(1), 0x14);
    EXPECT_EQ(lead_out(), kPregap + 300);
    EXPECT_EQ(dev.ops->get_last_block(dev.local), 299u);
    EXPECT_EQ(file_sector(0), 150u);
    EXPECT_EQ(file_sector(299), 449u);
    EXPECT_TRUE(dev.ops->has_data(dev.local));
    EXPECT_FALSE(dev.ops->has_audio(dev.local));
}

/* A sector size the read buffers cannot hold is refused, not read. */
TEST_F(NrgTest, DaoOversizedSectorIsRejected)
{
    add_sectors(4096, 150 + 300);
    cuex({ { 0x41, 0, 0, -150 }, { 0x41, 1, 0, -150 }, { 0x41, 1, 1, 0 }, { 0x41, 0xaa, 1, 300 } });
    dao(true, { { 4096, 0x00, 0, 150 * 4096, 450 * 4096 } });
    sinf(1);
    EXPECT_FALSE(open());
}

TEST_F(NrgTest, OldFooterWithDaoiAndCues)
{
    add_sectors(2048, 150 + 300);
    cues({ { 0x41, 1, 0, -150 }, { 0x41, 1, 1, 0 }, { 0x41, 0xaa, 1, 300 } });
    dao(false, { { 2048, 0x00, 0, 150 * 2048, 450 * 2048 } });
    ASSERT_TRUE(open(false));
    EXPECT_EQ(track_pos(1), kPregap);
    EXPECT_EQ(lead_out(), kPregap + 300);
    EXPECT_EQ(file_sector(0), 150u);
}

TEST_F(NrgTest, DaoDataAndAudioTracks)
{
    add_sectors(2352, 150 + 300 + 150 + 100);
    cuex({ { 0x41, 1, 0, -150 }, { 0x41, 1, 1, 0 }, { 0x01, 2, 0, 300 }, { 0x01, 2, 1, 450 },
           { 0x01, 0xaa, 1, 550 } });
    dao(true, { { 2352, 0x05, 0, 150 * 2352, 450 * 2352 },
                { 2352, 0x07, 450 * 2352, 600 * 2352, 700 * 2352 } });
    ASSERT_TRUE(open());
    EXPECT_EQ(track_pos(1), kPregap);
    EXPECT_EQ(track_pos(2), kPregap + 450);
    EXPECT_EQ(track_attr(1), 0x14);
    EXPECT_EQ(track_attr(2), 0x10);
    EXPECT_EQ(lead_out(), kPregap + 550);
    EXPECT_EQ(file_sector(0, 0), 150u);
    EXPECT_EQ(file_sector(300, 0), 450u); /* Pre-gap of track 2. */
    EXPECT_EQ(file_sector(450, 0), 600u);
    EXPECT_EQ(file_sector(549, 0), 699u);
    EXPECT_EQ(dev.ops->get_track_type(dev.local, 450), CD_TRACK_AUDIO);
    EXPECT_TRUE(dev.ops->has_audio(dev.local));
}

TEST_F(NrgTest, DaoWithoutCueSheetPlacesTracksInOrder)
{
    add_sectors(2352, 150 + 300 + 150 + 100);
    dao(true, { { 2352, 0x07, 0, 150 * 2352, 450 * 2352 },
                { 2352, 0x07, 450 * 2352, 600 * 2352, 700 * 2352 } });
    ASSERT_TRUE(open());
    EXPECT_EQ(track_pos(1), kPregap);
    EXPECT_EQ(track_pos(2), kPregap + 450);
    EXPECT_EQ(lead_out(), kPregap + 550);
    EXPECT_EQ(file_sector(450, 0), 600u);
}

TEST_F(NrgTest, MagicIsoCookedModeOnRawTrack)
{
    add_sectors(2352, 150 + 300);
    dao(true, { { 2352, 0x00, 0, 150 * 2352, 450 * 2352 } });
    ASSERT_TRUE(open());
    /* Read raw: the sector comes straight from the file. */
    EXPECT_EQ(file_sector(0, 0), 150u);
    EXPECT_EQ(lead_out(), kPregap + 300);
}

TEST_F(NrgTest, MultiSessionDao)
{
    /* Session 1: one audio track, session 2: one data track at LBA 11700. */
    add_sectors(2352, 150 + 300);
    add_sectors(2048, 0);
    const uint64_t s2 = image.size();
    image.resize(s2 + 450 * 2048);
    for (uint32_t s = 0; s < 450; s++)
        for (uint32_t i = 0; i < 2048; i += 4)
            std::memcpy(&image[s2 + s * 2048 + i], &s, 4);

    cuex({ { 0x01, 1, 0, -150 }, { 0x01, 1, 1, 0 }, { 0x01, 0xaa, 1, 300 } });
    dao(true, { { 2352, 0x07, 0, 150 * 2352, 450 * 2352 } });
    sinf(1);
    cuex({ { 0x41, 2, 0, 11550 }, { 0x41, 2, 1, 11700 }, { 0x41, 0xaa, 1, 12000 } });
    dao(true, { { 2048, 0x00, s2, s2 + 150 * 2048, s2 + 450 * 2048 } }, 2);
    sinf(1);
    ASSERT_TRUE(open());
    EXPECT_EQ(track_pos(1), kPregap);
    EXPECT_EQ(track_pos(2), kPregap + 11700);
    EXPECT_EQ(lead_out(1), kPregap + 300);
    EXPECT_EQ(lead_out(2), kPregap + 12000);
    EXPECT_EQ(dev.ops->get_last_block(dev.local), 11999u);
    EXPECT_EQ(file_sector(11550), 0u);
    EXPECT_EQ(file_sector(11700), 150u);
    EXPECT_EQ(file_sector(11999), 449u);

    bool b0 = false;
    for (const auto &r : raw_toc())
        if (r.point == 0xb0) {
            b0 = true;
            EXPECT_EQ(r.session, 1);
            EXPECT_EQ((r.extra[0] * 60 + r.extra[1]) * 75 + r.extra[2], kPregap + 11550);
            EXPECT_EQ(r.frame(), kPregap + 12000);
        }
    EXPECT_TRUE(b0);
}

TEST_F(NrgTest, SingleSinfKeepsOneSession)
{
    add_sectors(2352, 150 + 100 + 100);
    cuex({ { 0x01, 1, 1, 0 }, { 0x01, 2, 1, 100 } });
    dao(true, { { 2352, 0x07, 0, 150 * 2352, 250 * 2352 },
                { 2352, 0x07, 250 * 2352, 250 * 2352, 350 * 2352 } });
    sinf(1);
    ASSERT_TRUE(open());
    for (const auto &r : raw_toc())
        EXPECT_EQ(r.session, 1) << std::hex << int(r.point);
    EXPECT_EQ(track_pos(2), kPregap + 100);
}

TEST_F(NrgTest, TaoDataTrack)
{
    /* ETNF: the track starts after the 150 sectors of pre-gap. */
    add_sectors(2048, 150 + 300);
    tao(1, { { 150 * 2048, 300 * 2048, 0x00, 0 } });
    sinf(1);
    ASSERT_TRUE(open());
    EXPECT_EQ(track_pos(1), kPregap);
    EXPECT_EQ(lead_out(), kPregap + 300);
    EXPECT_EQ(file_sector(0), 150u);
    EXPECT_EQ(file_sector(299), 449u);
}

TEST_F(NrgTest, TaoTwoTracks)
{
    /* Each later track carries its own 150 sectors of pre-gap. */
    add_sectors(2048, 150 + 300 + 150 + 200);
    tao(1, { { 150 * 2048, 300 * 2048, 0x00, 0 }, { 450 * 2048, 350 * 2048, 0x00, 300 } });
    ASSERT_TRUE(open());
    EXPECT_EQ(track_pos(1), kPregap);
    EXPECT_EQ(track_pos(2), kPregap + 450);
    EXPECT_EQ(lead_out(), kPregap + 650);
    EXPECT_EQ(file_sector(300), 450u);
    EXPECT_EQ(file_sector(450), 600u);
}

TEST_F(NrgTest, Tao2PointsToIndex1)
{
    add_sectors(2048, 150 + 300 + 150 + 200);
    tao(2, { { 150 * 2048, 300 * 2048, 0x00, 0 }, { 600 * 2048, 200 * 2048, 0x00, 450 } });
    ASSERT_TRUE(open());
    EXPECT_EQ(track_pos(2), kPregap + 450);
    EXPECT_EQ(file_sector(450), 600u);
    EXPECT_EQ(file_sector(300), 450u);
}

TEST_F(NrgTest, Nero4TinfTrack)
{
    add_sectors(2048, 150 + 300);
    tao(0, { { 150 * 2048, 300 * 2048, 0x00, 0 } });
    ASSERT_TRUE(open(false));
    EXPECT_EQ(track_pos(1), kPregap);
    EXPECT_EQ(file_sector(0), 150u);
}

TEST_F(NrgTest, CatalogNumberFromUpc)
{
    add_sectors(2352, 150 + 100);
    dao(true, { { 2352, 0x07, 0, 150 * 2352, 250 * 2352 } }, 1, "0123456789012");
    ASSERT_TRUE(open());
    uint8_t mcn[14]{};
    ASSERT_TRUE(dev.ops->get_mcn(dev.local, mcn));
    EXPECT_EQ(std::string(reinterpret_cast<char *>(mcn), 13), "0123456789012");
}

TEST_F(NrgTest, BadImagesAreRejected)
{
    add_sectors(2048, 10);
    /* No footer. */
    {
        std::ofstream out(dir / "disc.nrg", std::ios::binary);
        out.write(reinterpret_cast<const char *>(image.data()), image.size());
    }
    EXPECT_EQ(image_open(&dev, (dir / "disc.nrg").string().c_str()), nullptr);

    /* A chunk running past the end of the file. */
    chunks = { 'D', 'A', 'O', 'X', 0x7f, 0, 0, 0 };
    EXPECT_FALSE(open());

    /* No tracks. */
    chunks.clear();
    EXPECT_FALSE(open());
}

TEST_F(NrgTest, IndexesAboveOne)
{
    /* Track 1 has indexes 2 and 3, the out-of-order index 5 is dropped. */
    add_sectors(2352, 150 + 300 + 150 + 100);
    cuex({ { 0x01, 1, 0, -150 }, { 0x01, 1, 1, 0 }, { 0x01, 1, 2, 100 }, { 0x01, 1, 3, 250 },
           { 0x01, 1, 5, 200 }, { 0x01, 2, 0, 300 }, { 0x01, 2, 1, 450 }, { 0x01, 0xaa, 1, 550 } });
    dao(true, { { 2352, 0x07, 0, 150 * 2352, 450 * 2352 },
                { 2352, 0x07, 450 * 2352, 600 * 2352, 700 * 2352 } });
    ASSERT_TRUE(open());
    EXPECT_EQ(track_pos(1), kPregap);
    EXPECT_EQ(track_end(1), kPregap + 300);
    EXPECT_EQ(track_pos(2), kPregap + 450);
    EXPECT_EQ(track_end(2), kPregap + 550);
    EXPECT_EQ(q_index(99), 1);
    EXPECT_EQ(q_index(100), 2);
    EXPECT_EQ(q_index(249), 2);
    EXPECT_EQ(q_index(250), 3);
    EXPECT_EQ(q_index(299), 3);
    EXPECT_EQ(q_index(300), 0);
    EXPECT_EQ(file_sector(100, 0), 250u);
    EXPECT_EQ(file_sector(250, 0), 400u);
    EXPECT_EQ(file_sector(299, 0), 449u);
    EXPECT_EQ(lead_out(), kPregap + 550);
}

TEST_F(NrgTest, CueIndexAboveOneKeepsTrackEnd)
{
    /* The end of a track is after its last index, not after index 1. */
    add_sectors(2352, 300);
    {
        std::ofstream out(dir / "audio.bin", std::ios::binary);
        out.write(reinterpret_cast<const char *>(image.data()), image.size());
        std::ofstream cue(dir / "disc.cue");
        cue << "FILE \"audio.bin\" BINARY\n"
               "  TRACK 01 AUDIO\n"
               "    INDEX 01 00:00:00\n"
               "    INDEX 02 00:01:00\n"
               "  TRACK 02 AUDIO\n"
               "    INDEX 01 00:03:00\n";
    }
    dev.local = image_open(&dev, (dir / "disc.cue").string().c_str());
    ASSERT_NE(dev.local, nullptr);
    EXPECT_EQ(track_end(1), track_pos(2));
    EXPECT_EQ(q_index(80), 2);
}

TEST_F(NrgTest, CueTracksOfDifferentSectorSizesInOneFile)
{
    /* The times in the cue sheet count sectors, whatever their size in the file. */
    Bytes bin;
    for (const auto &[size, sectors] : { std::pair{ 2048, 300 }, { 2352, 250 }, { 2048, 200 } }) {
        image.clear();
        add_sectors(size, sectors);
        bin.insert(bin.end(), image.begin(), image.end());
    }
    {
        std::ofstream out(dir / "disc.bin", std::ios::binary);
        out.write(reinterpret_cast<const char *>(bin.data()), bin.size());
        std::ofstream cue(dir / "disc.cue");
        cue << "FILE \"disc.bin\" BINARY\n"
               "  TRACK 01 MODE1/2048\n"
               "    INDEX 01 00:00:00\n"
               "  TRACK 02 AUDIO\n"
               "    INDEX 00 00:04:00\n"
               "    INDEX 01 00:06:00\n"
               "  TRACK 03 MODE1/2048\n"
               "    INDEX 01 00:07:25\n";
    }
    dev.local = image_open(&dev, (dir / "disc.cue").string().c_str());
    ASSERT_NE(dev.local, nullptr);
    EXPECT_EQ(track_pos(2), kPregap + 450);
    EXPECT_EQ(track_pos(3), kPregap + 550);
    EXPECT_EQ(lead_out(), kPregap + 750);
    EXPECT_EQ(file_sector(0), 0u);
    EXPECT_EQ(file_sector(299), 299u);
    EXPECT_EQ(file_sector(300, 0), 0u);
    EXPECT_EQ(file_sector(450, 0), 150u);
    EXPECT_EQ(file_sector(549, 0), 249u);
    EXPECT_EQ(file_sector(550), 0u);
    EXPECT_EQ(file_sector(749), 199u);
}

TEST_F(NrgTest, CueLeadOutAfterTracksOfDifferentSectorSizes)
{
    /* The first file holds 50 more sectors after the start of the lead-out, if the cue sheet has one. */
    Bytes bin;
    add_sectors(2048, 300);
    bin.swap(image);
    add_sectors(2352, 150);
    bin.insert(bin.end(), image.begin(), image.end());
    {
        std::ofstream out(dir / "disc.bin", std::ios::binary);
        out.write(reinterpret_cast<const char *>(bin.data()), bin.size());
        std::ofstream out2(dir / "session2.bin", std::ios::binary);
        out2.write(reinterpret_cast<const char *>(image.data()), image.size());
    }
    for (const bool has_lead_out : { true, false }) {
        close();
        {
            std::ofstream cue(dir / "disc.cue");
            cue << "REM SESSION 01\n"
                   "FILE \"disc.bin\" BINARY\n"
                   "  TRACK 01 MODE1/2048\n"
                   "    INDEX 01 00:00:00\n"
                   "  TRACK 02 AUDIO\n"
                   "    INDEX 01 00:04:00\n"
                << (has_lead_out ? "REM LEAD-OUT 00:05:25\n" : "")
                << "REM SESSION 02\n"
                   "FILE \"session2.bin\" BINARY\n"
                   "  TRACK 03 MODE2/2352\n"
                   "    INDEX 01 00:00:00\n";
        }
        dev.local = image_open(&dev, (dir / "disc.cue").string().c_str());
        ASSERT_NE(dev.local, nullptr);
        EXPECT_EQ(lead_out(1), kPregap + (has_lead_out ? 400 : 450));
        /* Without a LEAD-OUT command, the gap between the sessions is 2:30:00. */
        EXPECT_EQ(track_pos(3), kPregap + 450 + (has_lead_out ? 0 : 11250) + 150);
        EXPECT_EQ(file_sector(300, 0), 0u);
        EXPECT_EQ(file_sector(399, 0), 99u);
    }
}

TEST_F(NrgTest, CueSecondSessionWithoutIndexZero)
{
    /* The 2 seconds before the session's first track are in the file, but not in the cue sheet. */
    add_sectors(2352, 12000);
    {
        std::ofstream out(dir / "disc.bin", std::ios::binary);
        out.write(reinterpret_cast<const char *>(image.data()), image.size());
        std::ofstream cue(dir / "disc.cue");
        cue << "REM SESSION 01\n"
               "FILE \"disc.bin\" BINARY\n"
               "  TRACK 01 AUDIO\n"
               "    INDEX 01 00:00:00\n"
               "REM LEAD-OUT 00:04:00\n"
               "REM SESSION 02\n"
               "  TRACK 02 MODE2/2352\n"
               "    INDEX 01 02:36:00\n";
    }
    dev.local = image_open(&dev, (dir / "disc.cue").string().c_str());
    ASSERT_NE(dev.local, nullptr);

    const uint32_t start = track_pos(2) - kPregap;
    uint8_t        buf[2448];

    EXPECT_GT(dev.ops->read_sector(dev.local, buf, start), 0);
    for (uint32_t lba = start - 150; lba < start; lba++)
        EXPECT_GT(dev.ops->read_sector(dev.local, buf, lba), 0) << "LBA " << lba;
}
}
