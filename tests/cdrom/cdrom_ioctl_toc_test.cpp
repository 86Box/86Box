/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Tests for the table of contents, Q sub-channel and drive
 *          identifier helpers for host optical drives.
 *
 * Authors: Arjan Vlek,
 *          Claude (Opus 5.5)
 *
 *          Copyright 2026 Arjan Vlek.
 */
#include <gtest/gtest.h>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
extern "C" {
#include <86box/86box.h>
#include <86box/cdrom.h>
#include <86box/cdrom_ioctl_toc.h>
}

namespace {
struct Entry {
    uint8_t session, adr_ctl, point, m, s, f;
};

std::vector<uint8_t>
fullToc(const std::vector<Entry> &entries)
{
    const size_t         len = entries.size() * 11 + 2;
    std::vector<uint8_t> b   = { uint8_t(len >> 8), uint8_t(len), 1, 1 };

    for (const Entry &e : entries)
        b.insert(b.end(), { e.session, e.adr_ctl, 0, e.point, 0, 0, 0, 0, e.m, e.s, e.f });
    return b;
}

/* Track 1 is data from LBA 0, track 2 is audio from LBA 4350, and the lead-out is at 8850. */
std::vector<Entry>
mixedMode()
{
    return {
        { 1, 0x14, 0xa0, 1, 0, 0 },
        { 1, 0x14, 0xa1, 2, 0, 0 },
        { 1, 0x10, 0xa2, 2, 0, 0 },
        { 1, 0x14, 1,    0, 2, 0 },
        { 1, 0x10, 2,    1, 0, 0 }
    };
}

/* Audio in session 1, and an XA data track in session 2 after a gap. */
std::vector<Entry>
multiSession()
{
    return {
        { 1, 0x10, 0xa0, 1,  0,    0 },
        { 1, 0x10, 0xa1, 1,  0,    0 },
        { 1, 0x10, 0xa2, 10, 0,    0 },
        { 1, 0x10, 1,    0,  2,    0 },
        { 1, 0x50, 0xb0, 79, 59,   74 },
        { 1, 0x50, 2,    3,  0,    0 }, /* A skip interval, not track 2. */
        { 2, 0x14, 0xa0, 2,  0x20, 0 },
        { 2, 0x14, 0xa1, 2,  0,    0 },
        { 2, 0x14, 0xa2, 20, 0,    0 },
        { 2, 0x14, 2,    12, 32,   0 }
    };
}

ioctl_toc_t
parse(const std::vector<Entry> &entries)
{
    const auto  b = fullToc(entries);
    ioctl_toc_t toc;

    EXPECT_EQ(ioctl_toc_parse_full(&toc, b.data(), b.size()), 1);
    return toc;
}

uint32_t
lba(const int m, const int s, const int f)
{
    return MSFtoLBA(m, s, f) - 150;
}

TEST(IoctlTocTest, ReadsMixedModeDisc)
{
    const ioctl_toc_t toc = parse(mixedMode());

    EXPECT_EQ(toc.num, 5);
    EXPECT_TRUE(toc.has_audio);
    EXPECT_TRUE(toc.has_data);
    EXPECT_EQ(ioctl_toc_get_last_block(&toc), 8849u);
    EXPECT_EQ(ioctl_toc_get_track_type(&toc, 0), CD_TRACK_NORMAL);
    EXPECT_EQ(ioctl_toc_get_track_type(&toc, 4349), CD_TRACK_NORMAL);
    EXPECT_EQ(ioctl_toc_get_track_type(&toc, 4350), CD_TRACK_AUDIO);
}

TEST(IoctlTocTest, ReadsMultiSessionDisc)
{
    const ioctl_toc_t toc = parse(multiSession());
    track_info_t      ti;

    EXPECT_EQ(ioctl_toc_get_last_block(&toc), lba(20, 0, 0) - 1);
    EXPECT_EQ(ioctl_toc_get_track_type(&toc, lba(12, 32, 0)), CD_TRACK_XA);

    /* Track 1 ends at the lead-out of its own session, not at track 2. */
    ASSERT_EQ(ioctl_toc_get_track_info(&toc, 1, 1, &ti), 1);
    EXPECT_EQ(ti.m, 10);

    ASSERT_EQ(ioctl_toc_get_track_info(&toc, 2, 0, &ti), 1);
    EXPECT_EQ(ti.m, 12);
    EXPECT_EQ(ti.s, 32);
    EXPECT_EQ(ti.attr, 0x14);

    /* Some emulated controllers get the end of the disc from the lead-out: the last one. */
    ASSERT_EQ(ioctl_toc_get_track_info(&toc, 0xa2, 0, &ti), 1);
    EXPECT_EQ(ti.number, 0xa2);
    EXPECT_EQ((uint32_t) (((ti.m * 60) + ti.s) * 75) + ti.f - 150 - 1, ioctl_toc_get_last_block(&toc));
}

TEST(IoctlTocTest, FindsTrackLimits)
{
    ioctl_toc_t toc = parse(multiSession());

    EXPECT_EQ(ioctl_toc_find_track(&toc, 0), 3);
    EXPECT_EQ(ioctl_toc_find_track(&toc, lba(3, 0, 0)), 3);
    EXPECT_EQ(ioctl_toc_find_track(&toc, lba(10, 0, 0) - 1), 3);
    EXPECT_EQ(ioctl_toc_find_track(&toc, lba(10, 0, 0)), -1);
    EXPECT_EQ(ioctl_toc_find_track(&toc, lba(12, 32, 0) - 1), -1);
    EXPECT_EQ(ioctl_toc_find_track(&toc, lba(12, 32, 0)), 9);
    EXPECT_EQ(ioctl_toc_find_track(&toc, lba(20, 0, 0)), -1);
    EXPECT_EQ(ioctl_toc_find_track(&toc, 0xffffffff), -1);

    /* A first track that does not start at LBA 0. */
    toc = parse({ { 1, 0x10, 0xa2, 2, 0, 0 }, { 1, 0x10, 1, 0, 10, 0 } });
    EXPECT_EQ(ioctl_toc_find_track(&toc, lba(0, 10, 0) - 1), -1);
    EXPECT_EQ(ioctl_toc_find_track(&toc, lba(0, 10, 0)), 1);
}

TEST(IoctlTocTest, SupportsAllTracks)
{
    std::vector<Entry> entries = { { 1, 0x10, 0xa2, 70, 0, 0 } };
    track_info_t       ti;

    for (int i = 1; i <= 99; i++)
        entries.push_back({ 1, 0x10, uint8_t(i), uint8_t(i / 2), uint8_t((i % 2) * 30 + 2), 0 });

    const ioctl_toc_t toc = parse(entries);

    ASSERT_EQ(ioctl_toc_get_track_info(&toc, 98, 1, &ti), 1);
    EXPECT_EQ(ti.m, 49);
    EXPECT_EQ(ti.s, 32);
    ASSERT_EQ(ioctl_toc_get_track_info(&toc, 99, 0, &ti), 1);
    EXPECT_EQ(ti.number, 99);
    ASSERT_EQ(ioctl_toc_get_track_info(&toc, 99, 1, &ti), 1);
    EXPECT_EQ(ti.m, 70);

    EXPECT_EQ(ioctl_toc_get_track_info(&toc, 0, 0, &ti), 0);
    EXPECT_EQ(ioctl_toc_get_track_info(&toc, 100, 0, &ti), 0);
    EXPECT_EQ(ioctl_toc_get_track_info(&toc, 0xaa, 0, &ti), 0);
}

TEST(IoctlTocTest, RefusesIncompleteData)
{
    const auto  good = fullToc(mixedMode());
    ioctl_toc_t toc;

    /* Each shorter transfer, also with a buffer that has the correct data. */
    for (size_t len = 0; len < good.size(); len++) {
        EXPECT_EQ(ioctl_toc_parse_full(&toc, good.data(), len), 0) << len;
        EXPECT_EQ(toc.num, 0);
        EXPECT_FALSE(toc.has_data);
    }
    /* The drive can send more bytes than the list has. */
    auto padded = good;
    padded.resize(8192);
    EXPECT_EQ(ioctl_toc_parse_full(&toc, padded.data(), padded.size()), 1);
    EXPECT_EQ(toc.num, 5);

    /* The length is not a full number of descriptors. */
    auto bad = padded;
    bad[1]++;
    EXPECT_EQ(ioctl_toc_parse_full(&toc, bad.data(), bad.size()), 0);

    /* An empty list, and a list without a track or without a lead-out. */
    bad    = padded;
    bad[0] = 0;
    bad[1] = 2;
    EXPECT_EQ(ioctl_toc_parse_full(&toc, bad.data(), bad.size()), 0);
    bad = fullToc({ { 1, 0x14, 0xa2, 2, 0, 0 } });
    EXPECT_EQ(ioctl_toc_parse_full(&toc, bad.data(), bad.size()), 0);
    bad = fullToc({ { 1, 0x14, 1, 0, 2, 0 } });
    EXPECT_EQ(ioctl_toc_parse_full(&toc, bad.data(), bad.size()), 0);
    EXPECT_EQ(toc.num, 0);

    EXPECT_EQ(ioctl_toc_find_track(&toc, 0), -1);
    EXPECT_EQ(ioctl_toc_get_last_block(&toc), 0u);
}

TEST(IoctlTocTest, ReadsNormalFormat)
{
    /* The second track has no ADR value, which some drives do. */
    std::vector<uint8_t> b = {
        0, 26, 1, 2,
        0, 0x14, 1,    0, 0, 0, 2, 0,
        0, 0x00, 2,    0, 0, 1, 0, 0,
        0, 0x10, 0xaa, 0, 0, 2, 0, 0
    };
    ioctl_toc_t  toc;
    track_info_t ti;

    ASSERT_EQ(ioctl_toc_parse_normal(&toc, b.data(), b.size()), 1);
    EXPECT_EQ(toc.num, 5);
    for (int i = 0; i < toc.num; i++)
        EXPECT_EQ(toc.rti[i].session, 1);
    EXPECT_EQ(toc.rti[0].pm, 1);
    EXPECT_EQ(toc.rti[1].pm, 2);
    EXPECT_EQ(toc.rti[4].adr_ctl, 0x10);
    EXPECT_TRUE(toc.has_audio);
    EXPECT_TRUE(toc.has_data);
    EXPECT_EQ(ioctl_toc_get_last_block(&toc), 8849u);
    ASSERT_EQ(ioctl_toc_get_track_info(&toc, 1, 1, &ti), 1);
    EXPECT_EQ(ti.m, 1);

    EXPECT_EQ(ioctl_toc_parse_normal(&toc, b.data(), b.size() - 1), 0);

    /* No lead-out. */
    b[22] = 3;
    EXPECT_EQ(ioctl_toc_parse_normal(&toc, b.data(), b.size()), 0);
    EXPECT_EQ(toc.num, 0);
}

TEST(IoctlQTest, ExpandsToBitSix)
{
    const uint8_t q[12] = { 0x41, 0x01, 0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0x01 };
    uint8_t       out[98];

    std::memset(out, 0xee, sizeof(out));
    ioctl_q_expand(out, q);

    for (int i = 0; i < 96; i++)
        EXPECT_EQ(out[i], ((q[i / 8] >> (7 - (i % 8))) & 1) ? 0x40 : 0x00) << i;
    EXPECT_EQ(out[96], 0xee);
}

ioctl_drive_id_t
usbDrive()
{
    ioctl_drive_id_t id = {};

    id.is_usb   = 1;
    id.instance = 1;
    std::strcpy(id.id1, "7275");
    std::strcpy(id.id2, "41507");
    std::strcpy(id.serial, "416920507901   ");
    std::strcpy(id.name, " DVD RW ");
    return id;
}

/* Compare with Q data that a real drive returned for this track. */
TEST(IoctlQTest, MakesTheSameDataAsADrive)
{
    const uint8_t real[12] = { 0x21, 0x10, 0x01, 0x00, 0x12, 0x01, 0x00, 0x50, 0x15, 0x25, 0x50, 0x80 };
    const uint8_t toc[]    = {
        0, 46, 1, 1,
        1, 0x14, 0, 0xa0, 0, 0, 0, 0, 1,  0,  0,
        1, 0x12, 0, 0xa2, 0, 0, 0, 0, 66, 53, 3,
        1, 0x14, 0, 9,    0, 0, 0, 0, 0,  2,  0,
        1, 0x12, 0, 10,   0, 0, 0, 0, 50, 3,  24
    };
    ioctl_toc_t t;
    uint8_t     q[12];

    ASSERT_EQ(ioctl_toc_parse_full(&t, toc, sizeof(toc)), 1);
    ioctl_q_make(&t, 226000, q);
    EXPECT_EQ(std::memcmp(q, real, 12), 0);

    /* The start of the lead-in area: track 9 is the first one, in the pause, 2 seconds to go. */
    const uint8_t pause[10] = { 0x41, 0x09, 0x00, 0x00, 0x01, 0x74, 0x00, 0x00, 0x00, 0x00 };
    ioctl_q_make(&t, -150, q);
    EXPECT_EQ(std::memcmp(q, pause, 10), 0);

    const uint8_t first[10] = { 0x41, 0x09, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00 };
    ioctl_q_make(&t, 0, q);
    EXPECT_EQ(std::memcmp(q, first, 10), 0);
}

TEST(IoctlTocTest, MakesASingleTrack)
{
    ioctl_toc_t  t;
    track_info_t ti;

    EXPECT_EQ(ioctl_toc_make_single(&t, IOCTL_MEDIA_DVD, 0), 0);
    EXPECT_EQ(t.num, 0);

    ASSERT_EQ(ioctl_toc_make_single(&t, IOCTL_MEDIA_DVD, 9999), 1);
    EXPECT_EQ(ioctl_toc_get_last_block(&t), 9999u);
    ASSERT_EQ(ioctl_toc_get_track_info(&t, 1, 1, &ti), 1);
    /* 10150 frames. */
    EXPECT_EQ(ti.m, 2);
    EXPECT_EQ(ti.s, 15);
    EXPECT_EQ(ti.f, 25);

    /* Larger than the fields of the table can hold: 7.84 GB, and the highest value. */
    for (const uint32_t last : { 1151849u, 1151850u, 3829983u, 0xffffffffu }) {
        ASSERT_EQ(ioctl_toc_make_single(&t, IOCTL_MEDIA_DVD, last), 1);
        EXPECT_EQ(ioctl_toc_get_last_block(&t), last);
        ASSERT_EQ(ioctl_toc_get_track_info(&t, 1, 1, &ti), 1);
        EXPECT_EQ(ti.m, 255);
        EXPECT_EQ(ti.s, 59);
        EXPECT_EQ(ti.f, 74);
    }

    uint8_t q[12];
    ioctl_q_make(&t, 3829983, q);
    EXPECT_EQ(q[0], 0x41);
    EXPECT_EQ(q[1], 0x01);
}

TEST(IoctlTocTest, FindsTheMediaType)
{
    const struct { int profile, media; } cases[] = {
        { 0x0000, 0 }, { 0x0008, 0 }, { 0x000a, 0 }, { 0x000f, 0 }, { 0x0010, 1 }, { 0x002b, 1 },
        { 0x002c, 0 }, { 0x0040, 3 }, { 0x0043, 3 }, { 0x0044, 0 }, { 0x0050, 2 }, { 0x005a, 2 },
        { 0x005b, 0 }, { 0xffff, 0 }
    };
    for (const auto &c : cases)
        EXPECT_EQ(ioctl_media_from_profile(c.profile), c.media) << c.profile;
}

TEST(IoctlIdTest, EncodesAndDecodes)
{
    ioctl_drive_id_t id = usbDrive();
    ioctl_drive_id_t out;
    char             path[1024];

    ASSERT_EQ(ioctl_id_encode(&id, path, sizeof(path)), 1);
    EXPECT_STREQ(path, "ioctl://optical/usb:7275:41507:416920507901:DVD%20RW");
    ASSERT_EQ(ioctl_id_decode(path, &out), 1);
    EXPECT_EQ(out.is_usb, 1);
    EXPECT_EQ(out.instance, 1);
    EXPECT_STREQ(out.serial, "416920507901");
    EXPECT_STREQ(out.name, "DVD RW");

    /* Special characters, no serial number, and a second identical drive. */
    id          = {};
    id.instance = 2;
    std::strcpy(id.id1, "A:B#2/%");
    std::strcpy(id.id2, "\xc3\xa9");
    ASSERT_EQ(ioctl_id_encode(&id, path, sizeof(path)), 1);
    EXPECT_STREQ(path, "ioctl://optical/dev:A%3AB%232%2F%25:%C3%A9::#2");
}

TEST(IoctlIdTest, KeepsSpecialCharacters)
{
    ioctl_drive_id_t id = {};
    ioctl_drive_id_t out;
    char             path[1024];

    id.instance = 3;
    std::strcpy(id.id1, "A:B#2/%");
    std::strcpy(id.id2, "\xc3\xa9");
    std::strcpy(id.name, "x");
    ASSERT_EQ(ioctl_id_encode(&id, path, sizeof(path)), 1);
    ASSERT_EQ(ioctl_id_decode(path, &out), 1);
    EXPECT_EQ(ioctl_id_equal(&id, &out, 1), 1);
    EXPECT_STREQ(out.serial, "");
}

TEST(IoctlIdTest, ComparesWithoutName)
{
    ioctl_drive_id_t a = usbDrive();
    ioctl_drive_id_t b = usbDrive();

    std::strcpy(b.name, "Other");
    EXPECT_EQ(ioctl_id_equal(&a, &b, 1), 1);
    b.instance = 2;
    EXPECT_EQ(ioctl_id_equal(&a, &b, 1), 0);
    EXPECT_EQ(ioctl_id_equal(&a, &b, 0), 1);
    b = usbDrive();
    std::strcpy(b.serial, "1");
    EXPECT_EQ(ioctl_id_equal(&a, &b, 0), 0);
}

TEST(IoctlIdTest, RefusesInvalidPaths)
{
    const char *bad[] = {
        "", "ioctl://", "ioctl:///dev/sr0", "ioctl://optical/", "ioctl://optical/usb:1:2:3",
        "ioctl://optical/scsi:1:2:3:4", "ioctl://optical/usb:1:2:3:4:5", "ioctl://optical/usb:1:2:3:%4",
        "ioctl://optical/usb:1:2:3:%zz", "ioctl://optical/usb:1:2:3:%00", "ioctl://optical/usb:1:2:3:a#",
        "ioctl://optical/usb:1:2:3:a#1", "ioctl://optical/usb:1:2:3:a#2x", "ioctl://optical/usb:1#2:2:3:a"
    };
    ioctl_drive_id_t id;

    for (const char *path : bad)
        EXPECT_EQ(ioctl_id_decode(path, &id), 0) << path;

    const std::string longPart = "ioctl://optical/usb:" + std::string(5000, '1') + ":2:3:4";
    EXPECT_EQ(ioctl_id_decode(longPart.c_str(), &id), 0);
}

TEST(IoctlIdTest, RefusesSmallBuffer)
{
    const ioctl_drive_id_t id = usbDrive();
    char                   path[1024];

    ASSERT_EQ(ioctl_id_encode(&id, path, sizeof(path)), 1);
    const size_t need = std::strlen(path) + 1;

    EXPECT_EQ(ioctl_id_encode(&id, path, need), 1);
    for (size_t len = 0; len < need; len++)
        EXPECT_EQ(ioctl_id_encode(&id, path, len), 0) << len;
}
} // namespace
