/* cdrdao TOC loading, checked against generated images whose sectors carry
   their own position in the file. The platform stubs are shared with
   cdrom_mcn_test.cpp, which is linked into the same test binary. */
#include <gtest/gtest.h>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
extern "C" {
#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/cdrom.h>
#include <86box/cdrom_image.h>
}

namespace {
constexpr uint32_t kPregap = 150;

class TocTest : public ::testing::Test {
protected:
    cdrom_t               dev{};
    std::filesystem::path dir;

    void SetUp() override
    {
        dir = std::filesystem::temp_directory_path() /
              ("86box-toc-" + std::to_string(reinterpret_cast<uintptr_t>(this)));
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
    void write_image(const std::string &name, uint32_t sector_size, uint32_t sectors)
    {
        std::ofstream            out(dir / name, std::ios::binary);
        std::vector<uint8_t>     sector(sector_size);
        for (uint32_t s = 0; s < sectors; s++) {
            for (uint32_t i = 0; i < sector_size; i += 4) {
                sector[i]     = s & 0xff;
                sector[i + 1] = (s >> 8) & 0xff;
                sector[i + 2] = (s >> 16) & 0xff;
                sector[i + 3] = (s >> 24) & 0xff;
            }
            out.write(reinterpret_cast<const char *>(sector.data()), sector_size);
        }
    }

    bool open(const std::string &toc)
    {
        close();
        {
            std::ofstream out(dir / "disc.toc");
            out << toc;
        }
        dev.local = image_open(&dev, (dir / "disc.toc").string().c_str());
        return dev.local != nullptr;
    }

    /* Absolute frame (LBA + 150) of a track start, or of its end. */
    uint32_t track_pos(int track, bool end = false)
    {
        track_info_t ti{};
        EXPECT_TRUE(dev.ops->get_track_info(dev.local, track, end, &ti));
        return (ti.m * 60 + ti.s) * 75 + ti.f;
    }

    /* Point A2h holds the lead-out start. */
    uint32_t lead_out() { return track_pos(0xa2); }

    /* File sector that the image returns for a disc LBA. Cooked data is
       placed after the 16-byte sync and header, audio at the start. */
    uint32_t file_sector(uint32_t lba, bool audio = false)
    {
        std::array<uint8_t, 2448> buf{};
        EXPECT_GT(dev.ops->read_sector(dev.local, buf.data(), lba), 0) << "LBA " << lba;
        const uint8_t *p = buf.data() + (audio ? 0 : 16);
        return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24);
    }
};

TEST_F(TocTest, DataFileMsfLengthDoesNotShiftTrackStart)
{
    write_image("data.bin", 2048, 300);
    ASSERT_TRUE(open("CD_ROM\n\nTRACK MODE1\nDATAFILE \"data.bin\" 00:04:00 // 300 frames\n"));
    EXPECT_EQ(track_pos(1), kPregap);
    EXPECT_EQ(lead_out(), kPregap + 300);
    EXPECT_EQ(file_sector(0), 0u);
    EXPECT_EQ(file_sector(299), 299u);
}

TEST_F(TocTest, DataFileByteLengthDoesNotShiftTrackStart)
{
    write_image("data.bin", 2048, 300);
    ASSERT_TRUE(open("CD_ROM\nTRACK MODE1\nDATAFILE \"data.bin\" 614400\n"));
    EXPECT_EQ(track_pos(1), kPregap);
    EXPECT_EQ(lead_out(), kPregap + 300);
    EXPECT_EQ(file_sector(0), 0u);
}

TEST_F(TocTest, DataFileWithoutLength)
{
    write_image("data.bin", 2048, 300);
    ASSERT_TRUE(open("CD_ROM\r\nTRACK MODE1\r\nDATAFILE \"data.bin\"\r\n"));
    EXPECT_EQ(track_pos(1), kPregap);
    EXPECT_EQ(lead_out(), kPregap + 300);
    EXPECT_EQ(file_sector(0), 0u);
}

TEST_F(TocTest, ByteOffsetsSplitOneFileIntoTracks)
{
    write_image("data.bin", 2048, 300);
    ASSERT_TRUE(open("CD_ROM\n"
                     "TRACK MODE1\n"
                     "DATAFILE \"data.bin\" #0 00:01:25\n"
                     "TRACK MODE1\n"
                     "DATAFILE \"data.bin\" #204800 409600\n"));
    EXPECT_EQ(track_pos(1), kPregap);
    EXPECT_EQ(track_pos(2), kPregap + 100);
    EXPECT_EQ(lead_out(), kPregap + 300);
    EXPECT_EQ(file_sector(99), 99u);
    EXPECT_EQ(file_sector(100), 100u);
    EXPECT_EQ(file_sector(299), 299u);
}

TEST_F(TocTest, ByteOffsetAppliesToSingleTrack)
{
    write_image("data.bin", 2048, 300);
    ASSERT_TRUE(open("CD_ROM\nTRACK MODE1\nDATAFILE \"data.bin\" #20480\n"));
    EXPECT_EQ(lead_out(), kPregap + 290);
    EXPECT_EQ(file_sector(0), 10u);
}

TEST_F(TocTest, UnalignedByteOffsetIsRejected)
{
    write_image("data.bin", 2048, 300);
    EXPECT_FALSE(open("CD_ROM\nTRACK MODE1\nDATAFILE \"data.bin\" #1000\n"));
    EXPECT_FALSE(open("CD_ROM\nTRACK MODE1\nDATAFILE \"data.bin\" #12x\n"));
}

TEST_F(TocTest, AudioFileStartCountsSamples)
{
    write_image("audio.bin", 2352, 100);
    /* 1176 samples of 4 bytes are two 2352-byte frames. */
    for (const auto *start : { "1176", "00:00:02" }) {
        ASSERT_TRUE(open(std::string("CD_DA\nTRACK AUDIO\nFILE \"audio.bin\" ") + start +
                         " 00:00:50\n"))
            << start;
        EXPECT_EQ(track_pos(1), kPregap) << start;
        EXPECT_EQ(file_sector(0, true), 2u) << start;
    }
}

TEST_F(TocTest, AudioFileByteOffsetAndStartAdd)
{
    write_image("audio.bin", 2352, 100);
    ASSERT_TRUE(open("CD_DA\nTRACK AUDIO\nFILE \"audio.bin\" #23520 00:00:05\n"));
    EXPECT_EQ(file_sector(0, true), 15u);
}

TEST_F(TocTest, Nec260ReportsPickupMotionAfterAudioEnds)
{
    write_image("audio.bin", 2352, 100);
    ASSERT_TRUE(open("CD_DA\nTRACK AUDIO\nFILE \"audio.bin\" 0 00:01:25\n"));
    const int early = cdrom_get_from_internal_name("nec_260_early");
    const int later = cdrom_get_from_internal_name("nec_260");
    const int other = cdrom_get_from_internal_name("nec_289");
    ASSERT_GE(early, 0);
    ASSERT_GE(later, 0);
    ASSERT_GE(other, 0);
    dev.type      = early;
    dev.is_bcd    = 1;
    dev.cd_status = CD_STATUS_STOPPED;
    dev.sound_on  = 1;
    ASSERT_TRUE(cdrom_audio_play(&dev, 0, 80, 0));
    std::array<int16_t, 1176> samples{};
    for (int i = 0; i < 80; i++)
        ASSERT_TRUE(cdrom_audio_callback(&dev, samples.data(), samples.size()));

    auto position = [this](int msf = 1) {
        std::array<uint8_t, 12> q{ 1 };
        cdrom_get_current_subchannel(&dev, q.data(), msf);
        return q;
    };
    const auto last = position();
    EXPECT_EQ(last[10], 0x01);
    EXPECT_EQ(last[11], 0x04);
    EXPECT_FALSE(cdrom_audio_callback(&dev, samples.data(), samples.size()));
    EXPECT_EQ(cdrom_get_current_status(&dev), 0x13);

    // At the inner edge a turn takes 9.25 frames. The test clock counts microseconds.
    tsc = 120000;
    EXPECT_EQ(position(), last);
    tsc = 134000;
    const auto held = position();
    EXPECT_EQ(held[2], 1);
    EXPECT_EQ(held[6], 0x02);
    EXPECT_EQ(held[7], 0x71);
    EXPECT_EQ(held[10], 0x00);
    EXPECT_EQ(held[11], 0x71);
    EXPECT_EQ(position(0)[7], 71);
    EXPECT_EQ(position(), held);
    EXPECT_EQ(dev.seek_pos, 80u);

    dev.type = later;
    EXPECT_EQ(position(), held);
    dev.type = other;
    EXPECT_EQ(position(), last);
    tsc = 0;

    // A short play at the start of the track must not wrap into the pregap.
    dev.type = early;
    ASSERT_TRUE(cdrom_audio_play(&dev, 0, 1, 0));
    ASSERT_TRUE(cdrom_audio_callback(&dev, samples.data(), samples.size()));
    EXPECT_FALSE(cdrom_audio_callback(&dev, samples.data(), samples.size()));
    EXPECT_EQ(position(0)[7], 0);
}

TEST_F(TocTest, Nec260PickupPeriodFollowsAbsolutePosition)
{
    write_image("audio.bin", 2352, 100);
    const int drive = cdrom_get_from_internal_name("nec_260");
    ASSERT_GE(drive, 0);
    dev.type = drive;
    const struct {
        const char      *pregap;
        std::vector<int> jumps;
    } cases[] = {
        { "00:02:00", { 10, 19, 28, 37 } },
        { "41:28:52", { 18, 35, 53, 70 } },
        { "74:00:00", { 22, 44, 66, 87 } },
        { "80:00:00", { 23, 45, 67, 89 } },
    };

    for (const auto &c : cases) {
        SCOPED_TRACE(c.pregap);
        // Put the same short track at different radii without a large image.
        ASSERT_TRUE(open(std::string("CD_DA\nTRACK AUDIO\nPREGAP ") + c.pregap + "\nFILE \"audio.bin\" 0\n"));
        dev.cd_status = CD_STATUS_STOPPED;
        const int32_t lba = track_pos(1) - kPregap + 50;
        ASSERT_TRUE(cdrom_audio_play(&dev, lba, 1, 0));
        uint32_t gen;
        ASSERT_EQ(cdrom_audio_advance(&dev, &gen), lba);
        ASSERT_EQ(cdrom_audio_advance(&dev, &gen), -1);

        std::vector<int> jumps;
        int              previous = 0;
        for (int frame = 0; frame <= c.jumps.back(); frame++) {
            tsc = (frame * 1000000 + CD_FPS - 1) / CD_FPS;
            std::array<uint8_t, 12> q{ 1 };
            cdrom_get_current_subchannel(&dev, q.data(), 0);
            if (q[11] < previous)
                jumps.push_back(frame);
            previous = q[11];
            const int32_t absolute = (q[5] << 16) | (q[6] << 8) | q[7];
            EXPECT_EQ(50 - q[11], lba - absolute);
        }
        tsc = 0;
        EXPECT_EQ(jumps, c.jumps);
    }
}

TEST_F(TocTest, AudioPositionFollowsEmulatedTimeWhenTheAudioThreadIsLate)
{
    write_image("audio.bin", 2352, 100);
    ASSERT_TRUE(open("CD_DA\nTRACK AUDIO\nFILE \"audio.bin\" 0 00:01:25\n"));
    dev.cd_status = CD_STATUS_STOPPED;
    dev.sound_on  = 1;
    ASSERT_TRUE(cdrom_audio_play(&dev, 0, 80, 0));

    auto position = [this]() {
        std::array<uint8_t, 12> q{ 1 };
        cdrom_get_current_subchannel(&dev, q.data(), 1);
        return q;
    };

    // The audio thread plays the first sector, then falls behind.
    uint32_t gen;
    ASSERT_EQ(cdrom_audio_advance(&dev, &gen), 0);
    std::array<int16_t, 1176> samples{};
    EXPECT_TRUE(cdrom_audio_render(&dev, 0, gen, samples.data()));
    for (int32_t lba = 1; lba <= 10; lba++)
        ASSERT_EQ(cdrom_audio_advance(&dev, &gen), lba);

    auto q = position();
    EXPECT_EQ(q[6], 2);     // 00:02:10
    EXPECT_EQ(q[7], 10);
    EXPECT_EQ(q[11], 10);   // 00:00:10 into the track

    // The end of play follows emulated time too.
    for (int32_t lba = 11; lba < 80; lba++)
        ASSERT_EQ(cdrom_audio_advance(&dev, &gen), lba);
    EXPECT_EQ(cdrom_audio_advance(&dev, &gen), -1);
    EXPECT_EQ(cdrom_get_current_status(&dev), 0x13);
    q = position();
    EXPECT_EQ(q[10], 1);    // 00:01:04, the last sector played
    EXPECT_EQ(q[11], 4);

    // A new play starts over: nothing from before counts as played.
    ASSERT_TRUE(cdrom_audio_play(&dev, 50, 10, 0));
    q = position();
    EXPECT_EQ(q[10], 0);    // 00:00:50, where play starts
    EXPECT_EQ(q[11], 50);
}

TEST_F(TocTest, StoppedAudioReportsTheLastSectorPlayed)
{
    write_image("audio.bin", 2352, 100);
    ASSERT_TRUE(open("CD_DA\nTRACK AUDIO\nFILE \"audio.bin\" 0 00:01:25\n"));
    dev.cd_status = CD_STATUS_STOPPED;
    dev.sound_on  = 1;
    ASSERT_TRUE(cdrom_audio_play(&dev, 0, 80, 0));

    uint32_t gen;
    for (int32_t lba = 0; lba <= 10; lba++)
        ASSERT_EQ(cdrom_audio_advance(&dev, &gen), lba);
    EXPECT_TRUE(cdrom_position_cached(&dev));
    cdrom_stop(&dev);

    std::array<uint8_t, 12> q{ 1 };
    cdrom_get_current_subchannel(&dev, q.data(), 1);
    EXPECT_EQ(q[11], 10);   // 00:00:10, not the next sector
}

TEST_F(TocTest, DataTrackFollowedByAudioTrackInOtherFile)
{
    write_image("data.bin", 2048, 300);
    write_image("audio.bin", 2352, 100);
    ASSERT_TRUE(open("CD_ROM\n"
                     "TRACK MODE1\n"
                     "DATAFILE \"data.bin\" 00:04:00\n"
                     "TRACK AUDIO\n"
                     "FILE \"audio.bin\" 0 00:01:25\n"));
    EXPECT_EQ(track_pos(1), kPregap);
    EXPECT_EQ(file_sector(0), 0u);
    EXPECT_EQ(file_sector(299), 299u);
    const uint32_t audio = track_pos(2) - kPregap;
    EXPECT_GE(audio, 300u);
    EXPECT_EQ(file_sector(audio, true), 0u);
    EXPECT_EQ(lead_out(), track_pos(2) + 100);
}
}
