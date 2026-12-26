/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Tests for the host optical drive backend, with a simulated
 *          drive and clock, through cdrom_load() of the real core.
 *
 * Authors: Arjan Vlek,
 *          Claude (Opus 5.5)
 *
 *          Copyright 2026 Arjan Vlek.
 */
#include <gtest/gtest.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <mutex>
#include <set>
#include <thread>
#include <vector>
extern "C" {
#include <86box/86box.h>
#include <86box/cdrom.h>
#include <86box/cdrom_ioctl_scsi.h>
#include <86box/cdrom_ioctl_toc.h>
}

namespace {
struct Answer {
    int      sent = 1, completed = 1, gone = 0;
    uint8_t  status = 0;
    uint32_t sense  = 0;  /* Key, ASC and ASCQ */
    int      received = -1; /* -1 = all bytes */
    uint32_t ms       = 1;
};

Answer
fault(const uint32_t sense, const uint32_t ms = 1)
{
    Answer a;

    a.status   = 2;
    a.sense    = sense;
    a.received = 0;
    a.ms       = ms;
    return a;
}

class SimDrive {
public:
    std::mutex            m; /* Protects everything that is not atomic. */
    std::atomic<uint64_t> now { 1000 };

    /* The disc, the tray and the USB connection. */
    bool                  present = true;
    std::deque<uint32_t>  pending; /* Sense codes for the next commands, except the event command. */
    std::deque<int>       events;
    bool                  has_events = true, eject_works = true;
    std::atomic<int>      ejects { 0 }, connects { 0 }, disconnects { 0 }, event_polls { 0 }, stops { 0 };
    ioctl_connect_t       connect_result = IOCTL_CONNECTED;
    std::vector<ioctl_connect_t> reports;
    bool                  connect_hangs  = false;
    std::atomic<bool>     cancel_seen { false };
    void                (*callback)(void *, ioctl_host_event_t) = nullptr;
    void                 *callback_arg                          = nullptr;

    /* Called before each command without a lock, so a test can delay or change things. */
    std::function<void(uint8_t)> hook;

    uint16_t              profile = 0x0008;
    uint32_t              last_block = 3829983; /* READ CAPACITY, for DVDs. */
    uint32_t              block_size = 2048;
    bool                  refuses_q = false, empty_q = false;
    std::vector<uint8_t>  structure;
    Answer                structure_answer;
    std::vector<uint8_t>  structure_cdb;
    std::vector<uint8_t>  full, normal;
    std::set<uint32_t>    bad;
    std::deque<Answer>    tur, reads, config, tocs; /* Used first, in this order. */
    std::vector<uint8_t>  opcodes;
    std::vector<uint32_t> lbas, timeouts, counts;
    uint8_t               dvd_seed = 0; /* Makes the data of two DVDs different. */
    std::atomic<int>      active { 0 }, overlaps { 0 };
    std::atomic<int>      closed { 0 };
    int                   real_delay_ms = 0;

    SimDrive()
    {
        /* Track 1 is data from LBA 0, track 2 is audio from LBA 4350, the lead-out is at 8850. */
        const uint8_t e[5][11] = {
            { 1, 0x14, 0, 0xa0, 0, 0, 0, 0, 1, 0, 0 },
            { 1, 0x14, 0, 0xa1, 0, 0, 0, 0, 2, 0, 0 },
            { 1, 0x10, 0, 0xa2, 0, 0, 0, 0, 2, 0, 0 },
            { 1, 0x14, 0, 1,    0, 0, 0, 0, 0, 2, 0 },
            { 1, 0x10, 0, 2,    0, 0, 0, 0, 1, 0, 0 }
        };
        full = { 0, 57, 1, 1 };
        for (const auto &entry : e)
            full.insert(full.end(), entry, entry + 11);
        normal = {
            0, 26, 1, 2,
            0, 0x14, 1,    0, 0, 0, 2, 0,
            0, 0x10, 2,    0, 0, 1, 0, 0,
            0, 0x10, 0xaa, 0, 0, 2, 0, 0
        };
    }

    /* A disc with one data track. */
    void setDisc(const uint8_t minutes)
    {
        full = {
            0, 46, 1, 1,
            1, 0x14, 0, 0xa0, 0, 0, 0, 0, 1,       0, 0,
            1, 0x14, 0, 0xa1, 0, 0, 0, 0, 1,       0, 0,
            1, 0x14, 0, 0xa2, 0, 0, 0, 0, minutes, 0, 0,
            1, 0x14, 0, 1,    0, 0, 0, 0, 0,       2, 0
        };
    }

    void remove()
    {
        std::lock_guard<std::mutex> l(m);
        present = false;
        events.push_back(3);
    }

    void insert(const uint8_t minutes)
    {
        std::lock_guard<std::mutex> l(m);
        setDisc(minutes);
        present = true;
        events.push_back(2);
        pending.push_back(0x062800);
    }

    void with(const std::function<void()> &f)
    {
        std::lock_guard<std::mutex> l(m);
        f();
    }

    void notify(const ioctl_host_event_t event) { callback(callback_arg, event); }

    ioctl_transport_t transport()
    {
        ioctl_transport_t t = {};

        t.priv    = this;
        t.connect = [](void *p, int (*cancelled)(void *), void *arg) {
            SimDrive *d = static_cast<SimDrive *>(p);

            d->connects++;
            while (d->connect_hangs) {
                if (cancelled(arg)) {
                    d->cancel_seen = true;
                    return IOCTL_CONNECT_ERROR;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            std::lock_guard<std::mutex> l(d->m);
            return d->connect_result;
        };
        t.report = [](void *p, ioctl_connect_t result) {
            auto                       *d = static_cast<SimDrive *>(p);
            std::lock_guard<std::mutex> l(d->m);
            d->reports.push_back(result);
        };
        t.disconnect = [](void *p) {
            EXPECT_EQ(static_cast<SimDrive *>(p)->active, 0);
            static_cast<SimDrive *>(p)->disconnects++;
        };
        t.command = [](void *p, const uint8_t *cdb, int, uint8_t *data, uint32_t len, uint32_t timeout,
                       ioctl_cmd_result_t *res) {
            static_cast<SimDrive *>(p)->command(cdb, data, len, timeout, res);
        };
        t.now   = [](void *p) { return static_cast<SimDrive *>(p)->now.load(); };
        t.start = [](void *p, void (*callback)(void *, ioctl_host_event_t), void *arg) {
            static_cast<SimDrive *>(p)->callback     = callback;
            static_cast<SimDrive *>(p)->callback_arg = arg;
        };
        t.stop  = [](void *p) { static_cast<SimDrive *>(p)->stops++; };
        t.close = [](void *p) { static_cast<SimDrive *>(p)->closed++; };
        return t;
    }

private:
    static Answer next(std::deque<Answer> &list)
    {
        Answer a;

        if (!list.empty()) {
            a = list.front();
            list.pop_front();
        }
        return a;
    }

    void command(const uint8_t *cdb, uint8_t *data, const uint32_t len, const uint32_t timeout,
                 ioctl_cmd_result_t *res)
    {
        if (active++ != 0)
            overlaps++;
        if (real_delay_ms)
            std::this_thread::sleep_for(std::chrono::milliseconds(real_delay_ms));
        std::function<void(uint8_t)> h;
        with([&] { h = hook; });
        if (h)
            h(cdb[0]);

        std::lock_guard<std::mutex> l(m);

        Answer               a;
        std::vector<uint8_t> out;

        opcodes.push_back(cdb[0]);
        timeouts.push_back(timeout);
        if (data != nullptr) {
            EXPECT_EQ(reinterpret_cast<uintptr_t>(data) % 16, 0u);
        }

        switch (cdb[0]) {
            case 0x00:
                a = next(tur);
                break;
            case 0x46:
                a   = next(config);
                out = { 0, 0, 0, 4, 0, 0, uint8_t(profile >> 8), uint8_t(profile) };
                break;
            case 0x43:
                a   = next(tocs);
                out = (cdb[2] == 2) ? full : normal;
                if (out.empty())
                    a = fault(0x052400);
                break;
            case 0xbe: {
                const uint32_t lba = (cdb[2] << 24) | (cdb[3] << 16) | (cdb[4] << 8) | cdb[5];

                lbas.push_back(lba);
                a = next(reads);
                if (bad.count(lba)) {
                    a          = fault(0x031105, 2400);
                    a.received = 1;
                }
                out.assign(2368, uint8_t(lba));
                /* Q: control 4 for data and 0 for audio, the track, and the LBA in byte 9. */
                std::fill(out.begin() + 2352, out.end(), 0);
                out[2352] = (lba < 4350) ? 0x41 : 0x01;
                out[2353] = (lba < 4350) ? 0x01 : 0x02;
                out[2361] = uint8_t(lba);
                if (cdb[10] == 0)
                    out.resize(2352);
                else if (refuses_q)
                    a = fault(0x052400);
                else if (empty_q)
                    std::fill(out.begin() + 2352, out.end(), 0);
                if (lba > 8849)
                    a = fault(0x052100);
                break;
            }
            case 0xa8: {
                const uint32_t lba = (cdb[2] << 24) | (cdb[3] << 16) | (cdb[4] << 8) | cdb[5];

                lbas.push_back(lba);
                counts.push_back(cdb[9]);
                EXPECT_EQ(len, cdb[9] * 2048u);
                EXPECT_LE(lba + cdb[9] - 1, last_block);
                a = next(reads);
                for (uint32_t i = lba; i < (lba + cdb[9]); i++) {
                    if (bad.count(i))
                        a = fault(0x031100, 2400);
                    out.insert(out.end(), 2048, uint8_t(i + dvd_seed));
                }
                break;
            }
            case 0x25:
                for (const uint32_t v : { last_block, block_size })
                    for (int i = 24; i >= 0; i -= 8)
                        out.push_back(uint8_t(v >> i));
                break;
            case 0xad:
                a   = structure_answer;
                out = structure;
                structure_cdb.assign(cdb, cdb + 12);
                break;
            case 0x4a:
                event_polls++;
                out = { 0, 6, 0x84, 0x10, 0, 0, 0, 0 };
                if (!has_events)
                    a = fault(0x052000);
                else if (!events.empty()) {
                    out[2] = 0x04;
                    out[4] = uint8_t(events.front());
                    events.pop_front();
                }
                break;
            case 0x1e:
                EXPECT_EQ(cdb[4], 0);
                break;
            case 0x1b:
                EXPECT_EQ(cdb[4], 2); /* Never close the tray. */
                ejects++;
                if (eject_works) {
                    present = false;
                    events.push_back(3);
                } else
                    a = fault(0x055302);
                break;
            default:
                a = fault(0x052000);
                break;
        }

        if ((cdb[0] != 0x4a) && (cdb[0] != 0x1b) && (cdb[0] != 0x1e)) {
            if (!pending.empty()) {
                a = fault(pending.front());
                pending.pop_front();
            } else if (!present)
                a = fault(0x023a00);
        }

        if (a.ms > timeout) {
            a.ms   = timeout;
            a.sent = 0;
        }
        now += a.ms;

        uint32_t count = std::min<uint32_t>(len, uint32_t(out.size()));
        if (a.received >= 0)
            count = std::min<uint32_t>(count, uint32_t(a.received));
        if (count)
            std::memcpy(data, out.data(), count);

        res->sent      = a.sent;
        res->completed = a.completed;
        res->gone      = a.gone;
        res->status    = a.status;
        res->received  = count;
        res->sense[2]  = uint8_t(a.sense >> 16);
        res->sense[12] = uint8_t(a.sense >> 8);
        res->sense[13] = uint8_t(a.sense);
        active--;
    }
};

/* What the stand-in for the platform code connects to. */
SimDrive                                *sim = nullptr;
std::function<void(cdrom_t *, void *)>   on_activate;
std::function<void()>                    on_load;
std::atomic<int>                         loads { 0 }; /* Calls to cdrom_update_status(). */
bool                                     worker = false;
const cdrom_ops_t                       *real_ops;
cdrom_ops_t                              hooked_ops;
const ioctl_scsi_times_t                 default_times = ioctl_scsi_times;

class IoctlScsiTest : public ::testing::Test {
protected:
    cdrom_t *dev = &cdrom[0];
    SimDrive drive;
    uint8_t  buf[2448];

    void SetUp() override
    {
        std::memset(dev, 0x00, sizeof(cdrom_t));
        std::memset(buf, 0xee, sizeof(buf));
        dev->bus_type  = CDROM_BUS_ATAPI;
        dev->cd_status = CD_STATUS_EMPTY;
        sim            = &drive;
        on_activate    = nullptr;
        on_load        = nullptr;
        loads          = 0;
        worker         = false;

        ioctl_scsi_times = default_times;
    }

    void TearDown() override
    {
        if (dev->local != nullptr)
            cdrom_exit(0);
        std::memset(dev, 0x00, sizeof(cdrom_t));
    }

    void load()
    {
        ASSERT_EQ(cdrom_load(dev, "ioctl://optical/usb:1:2:3:Test", 1), 0);
        ASSERT_NE(dev->local, nullptr);
    }

    int read(const uint32_t lba) { return dev->ops->read_sector(dev->local, buf, lba); }

    bool empty() { return dev->ops->is_empty(dev->local) != 0; }

    bool isZero(const int from = 0, const int to = 2448)
    {
        return std::all_of(buf + from, buf + to, [](uint8_t b) { return b == 0; });
    }
};

TEST_F(IoctlScsiTest, LoadsMixedModeDisc)
{
    load();

    EXPECT_FALSE(empty());
    EXPECT_EQ(dev->cd_status, CD_STATUS_STOPPED);
    EXPECT_EQ(dev->cdrom_capacity, 8849u);
    EXPECT_STREQ(dev->image_path, "ioctl://optical/usb:1:2:3:Test");
    EXPECT_TRUE(dev->ops->has_audio(dev->local));
    EXPECT_TRUE(dev->ops->has_data(dev->local));
    EXPECT_EQ(dev->ops->get_track_type(dev->local, 5000), CD_TRACK_AUDIO);

    uint8_t rti[65536];
    int     num = 0;
    dev->ops->get_raw_track_info(dev->local, &num, rti);
    EXPECT_EQ(num, 5);
    EXPECT_EQ(std::memcmp(rti, drive.full.data() + 4, 55), 0);
}

TEST_F(IoctlScsiTest, ReadsSectorWithSubchannel)
{
    load();
    ASSERT_EQ(read(0x123), 1);

    for (int i = 0; i < 2352; i++)
        ASSERT_EQ(buf[i], 0x23) << i;
    /* 0x41: bits 6 and 0 are set. */
    EXPECT_EQ(buf[2352 + 0], 0x00);
    EXPECT_EQ(buf[2352 + 1], 0x40);
    EXPECT_EQ(buf[2352 + 7], 0x40);
    EXPECT_EQ(drive.lbas.back(), 0x123u);
}

TEST_F(IoctlScsiTest, CurrentPositionWritesOnlySubchannel)
{
    load();
    dev->seek_pos = 0x55;
    ASSERT_EQ(read(0xffffffff), 1);
    EXPECT_EQ(drive.lbas.back(), 0x55u);
    EXPECT_EQ(buf[0], 0xee);
    EXPECT_EQ(buf[2351], 0xee);
    EXPECT_EQ(buf[2353], 0x40);

    drive.bad = { 0x55 };
    EXPECT_EQ(read(0xffffffff), -1);
    EXPECT_EQ(buf[2351], 0xee);
    EXPECT_TRUE(isZero(2352));
}

TEST_F(IoctlScsiTest, UnreadableSectorIsAnErrorWithoutSecondAttempt)
{
    load();
    drive.bad          = { 100 };
    const auto start   = drive.now.load();
    const auto command = drive.opcodes.size();

    EXPECT_EQ(read(100), -1);
    EXPECT_TRUE(isZero());
    EXPECT_EQ(drive.opcodes.size(), command + 1);
    EXPECT_LE(drive.now - start, 7000u);

    /* The disc is still usable. */
    EXPECT_FALSE(empty());
    EXPECT_EQ(read(101), 1);
}

TEST_F(IoctlScsiTest, EachSuccessConditionIsNecessary)
{
    load();

    Answer a;
    a.sent = 0;
    drive.reads.push_back(a);
    EXPECT_EQ(read(1), -1) << "not sent";
    EXPECT_TRUE(isZero());

    a           = {};
    a.completed = 0;
    drive.reads.push_back(a);
    EXPECT_EQ(read(1), -1) << "not completed";
    EXPECT_TRUE(isZero());

    a        = {};
    a.status = 8;
    drive.reads.push_back(a);
    EXPECT_EQ(read(1), -1) << "status busy";
    EXPECT_TRUE(isZero());

    for (const int received : { 0, 1, 2352, 2367 }) {
        a          = {};
        a.received = received;
        drive.reads.push_back(a);
        EXPECT_EQ(read(1), -1) << received << " bytes";
        EXPECT_TRUE(isZero());
    }

    EXPECT_EQ(read(1), 1);
    EXPECT_FALSE(empty());
}

TEST_F(IoctlScsiTest, TriesAgainOnceAfterReset)
{
    load();
    drive.reads = { fault(0x062900) };
    EXPECT_EQ(read(1), 1);

    drive.reads = { fault(0x062900), fault(0x062900) };
    EXPECT_EQ(read(1), -1);
    EXPECT_FALSE(empty());
}

TEST_F(IoctlScsiTest, BothAttemptsStayInTheLimit)
{
    load();

    /* 4 seconds are used, so the second attempt gets 2 seconds. */
    Answer slow;
    slow.ms     = 60000;
    drive.reads = { fault(0x062900, 4000), slow };
    auto start  = drive.now.load();
    EXPECT_EQ(read(1), -1);
    EXPECT_EQ(drive.timeouts.back(), 2000u);
    EXPECT_EQ(drive.now - start, 6000u);

    /* Less than 1 second remains, so there is no second attempt. */
    drive.reads       = { fault(0x062900, 5500) };
    const auto before = drive.opcodes.size();
    start             = drive.now;
    EXPECT_EQ(read(1), -1);
    EXPECT_EQ(drive.opcodes.size(), before + 1);
    EXPECT_LE(drive.now - start, 6000u);
}

TEST_F(IoctlScsiTest, NoReadsAfterDiscChange)
{
    Answer gone;
    gone.sent = 0;
    gone.gone = 1;

    for (const Answer &a : { fault(0x062800), fault(0x023a00), gone }) {
        load();
        drive.reads = { a };
        EXPECT_EQ(read(1), 0);
        EXPECT_TRUE(isZero());
        EXPECT_TRUE(empty());

        /* Data from a new disc must not be combined with the old table of contents. */
        const auto before = drive.opcodes.size();
        EXPECT_EQ(read(2), 0);
        EXPECT_EQ(drive.opcodes.size(), before);
        cdrom_exit(0);
    }
}

TEST_F(IoctlScsiTest, EmptyDriveStaysSelected)
{
    drive.tur = { fault(0x023a00) };
    load();
    EXPECT_TRUE(empty());
    EXPECT_EQ(dev->cd_status, CD_STATUS_EMPTY);
    EXPECT_STREQ(dev->image_path, "ioctl://optical/usb:1:2:3:Test");
    EXPECT_EQ(read(1), 0);
    EXPECT_TRUE(drive.lbas.empty());

    cdrom_exit(0);
    EXPECT_EQ(drive.closed, 1);
}

TEST_F(IoctlScsiTest, UnavailableDriveStaysSelected)
{
    drive.connect_result = IOCTL_IN_USE;
    load();
    EXPECT_TRUE(empty());
    EXPECT_EQ(dev->cd_status, CD_STATUS_EMPTY);
    EXPECT_STREQ(dev->image_path, "ioctl://optical/usb:1:2:3:Test");
    EXPECT_EQ(drive.reports, std::vector<ioctl_connect_t> { IOCTL_IN_USE });
    EXPECT_EQ(read(1), 0);
    EXPECT_TRUE(isZero());
    EXPECT_EQ(dev->ops->get_last_block(dev->local), 0u);
    cdrom_exit(0);
    EXPECT_EQ(dev->local, nullptr);
}

TEST_F(IoctlScsiTest, AcceptsReportsFromTheConnection)
{
    /* Taking the drive can cause a reset report and a disc change report. */
    drive.tur    = { fault(0x062900), fault(0x062800) };
    drive.config = { fault(0x062900) };
    drive.tocs   = { fault(0x062800) };
    load();
    EXPECT_FALSE(empty());
}

TEST_F(IoctlScsiTest, UsesNormalTocIfThereIsNoFullToc)
{
    drive.full.clear();
    load();
    EXPECT_FALSE(empty());
    EXPECT_EQ(dev->cdrom_capacity, 8849u);
    cdrom_exit(0);

    /* A short transfer of the full format is not usable either. */
    SimDrive other;
    Answer   cut;
    cut.received = 40;
    other.tocs   = { cut };
    sim          = &other;
    load();
    EXPECT_FALSE(empty());
    EXPECT_EQ(std::count(other.opcodes.begin(), other.opcodes.end(), 0x43), 2);
    cdrom_exit(0);
}

TEST_F(IoctlScsiTest, UnreadableOrUnsupportedDiscIsEmpty)
{
    drive.full.clear();
    drive.normal.clear();
    load();
    EXPECT_TRUE(empty());
    EXPECT_EQ(dev->cd_status, CD_STATUS_EMPTY);
    cdrom_exit(0);

    SimDrive dvd;
    dvd.profile    = 0x0010;
    dvd.block_size = 512;
    sim            = &dvd;
    load();
    EXPECT_TRUE(empty());
    cdrom_exit(0);

    /* An old drive without GET CONFIGURATION is a CD drive. */
    SimDrive old;
    old.config = { fault(0x052000) };
    sim        = &old;
    load();
    EXPECT_FALSE(empty());
    cdrom_exit(0);
}

TEST_F(IoctlScsiTest, LoadsDvd)
{
    drive.profile = 0x0010;
    load();
    EXPECT_EQ(dev->cd_status, CD_STATUS_DVD);
    /* Not the 1151849 that a table of contents can hold. */
    EXPECT_EQ(dev->cdrom_capacity, 3829983u);
    EXPECT_EQ(dev->ops->is_dvd(dev->local), 1);
    EXPECT_FALSE(dev->ops->has_audio(dev->local));
    EXPECT_TRUE(dev->ops->has_data(dev->local));

    /* 2: the core adds the error detection data if the guest asks for it. */
    ASSERT_EQ(read(3829983), 2);
    EXPECT_EQ(drive.lbas.back(), 3829983u);
    EXPECT_EQ(drive.opcodes.back(), 0xa8);
    EXPECT_EQ(buf[0], 0x00);
    EXPECT_EQ(buf[1], 0xff);
    EXPECT_EQ(buf[10], 0xff);
    EXPECT_EQ(buf[11], 0x00);
    EXPECT_EQ(buf[15], 0x01);
    for (int i = 16; i < 2064; i++)
        ASSERT_EQ(buf[i], uint8_t(3829983)) << i;
    EXPECT_TRUE(isZero(2064, 2352));
    EXPECT_EQ(buf[2352 + 1], 0x40); /* Data track. */

    drive.bad = { 5 };
    EXPECT_EQ(read(5), -1);
    EXPECT_TRUE(isZero());
}

TEST_F(IoctlScsiTest, ReadsAheadOnDvd)
{
    using List = std::vector<uint32_t>;

    drive.profile    = 0x0010;
    drive.last_block = 1040;
    load();

    /* One sector first, then blocks, and not after the end of the disc. */
    for (uint32_t i = 1000; i <= 1040; i++) {
        ASSERT_EQ(read(i), 2) << i;
        ASSERT_EQ(buf[16], uint8_t(i)) << i;
        ASSERT_EQ(buf[2063], uint8_t(i)) << i;
    }
    EXPECT_EQ(drive.lbas, (List { 1000, 1001, 1017, 1033 }));
    EXPECT_EQ(drive.counts, (List { 1, 16, 16, 8 }));

    /* Reads in a different order use single sectors. Data that is available needs no command. */
    drive.lbas.clear();
    drive.counts.clear();
    for (const uint32_t i : { 500u, 300u, 100u, 1035u, 0u }) {
        ASSERT_EQ(read(i), 2) << i;
        ASSERT_EQ(buf[16], uint8_t(i)) << i;
    }
    EXPECT_EQ(drive.lbas, (List { 500, 300, 100, 0 }));
    EXPECT_EQ(drive.counts, (List { 1, 1, 1, 1 }));
}

TEST_F(IoctlScsiTest, BadDvdSectorDoesNotAffectOthers)
{
    drive.profile = 0x0010;
    drive.bad     = { 1005 };
    load();
    for (uint32_t i = 1000; i < 1040; i++) {
        const auto start = drive.now.load();

        ASSERT_EQ(read(i), (i == 1005) ? -1 : 2) << i;
        if (i == 1005)
            EXPECT_TRUE(isZero());
        else
            ASSERT_EQ(buf[16], uint8_t(i)) << i;
        EXPECT_LE(drive.now - start, 6000u) << i;
    }
    /* The block fails one time. Then 16 single sectors, and blocks again. */
    EXPECT_EQ(drive.counts[1], 16u);
    for (int i = 2; i < 18; i++)
        EXPECT_EQ(drive.counts[i], 1u) << i;
    EXPECT_EQ(drive.counts[18], 16u);
    EXPECT_EQ(drive.lbas[18], 1017u);
}

TEST_F(IoctlScsiTest, NoReadAheadForCd)
{
    load();
    for (uint32_t i = 100; i < 140; i++)
        ASSERT_EQ(read(i), 1);
    EXPECT_EQ(drive.lbas.size(), 40u);
}

TEST_F(IoctlScsiTest, DvdPositionNeedsNoCommand)
{
    drive.profile = 0x0010;
    load();
    dev->seek_pos    = 1000;
    const auto count = drive.opcodes.size();
    ASSERT_EQ(read(0xffffffff), 1);
    EXPECT_EQ(drive.opcodes.size(), count);
    EXPECT_EQ(buf[0], 0xee);
    EXPECT_EQ(buf[2352 + 1], 0x40);
}

/* The core takes the sense data from the low 24 bits of a negative value. */
static int
dvdError(uint32_t sense)
{
    return (int) (0x80000000u | sense);
}

TEST_F(IoctlScsiTest, ReadsDvdStructure)
{
    uint8_t  out[2052];
    uint32_t info = 0;

    drive.profile = 0x0010;
    load();

    /* The length field does not include its own 2 bytes. */
    drive.structure.assign(2052, 0x77);
    drive.structure[0] = 0x08;
    drive.structure[1] = 0x02;
    ASSERT_EQ(dev->ops->read_dvd_structure(dev->local, 1, 4, out, &info), 2050);
    EXPECT_EQ(drive.structure_cdb[6], 1);
    EXPECT_EQ(drive.structure_cdb[7], 4);
    EXPECT_EQ(out[4], 0x77);
    EXPECT_EQ(out[2051], 0x77);

    /* A length that is larger than the data. */
    drive.structure[0] = 0xff;
    EXPECT_EQ(dev->ops->read_dvd_structure(dev->local, 0, 0, out, &info), 2050);

    drive.structure.assign({ 0, 6, 0, 0, 1, 2, 3, 4 });
    std::memset(out, 0xee, sizeof(out));
    EXPECT_EQ(dev->ops->read_dvd_structure(dev->local, 0, 1, out, &info), 6);
    EXPECT_EQ(out[7], 4);
    EXPECT_EQ(out[8], 0xee);

    /* The guest gets the error of the drive. */
    drive.structure_answer = fault(0x052400);
    EXPECT_EQ(dev->ops->read_dvd_structure(dev->local, 0, 2, out, &info), dvdError(0x052400));

    /* No answer: never 0, because the core then makes its own structure. */
    drive.structure_answer.sent = 0;
    EXPECT_EQ(dev->ops->read_dvd_structure(dev->local, 0, 0, out, &info), dvdError(0x031100));

    drive.structure_answer = fault(0x023a00);
    EXPECT_EQ(dev->ops->read_dvd_structure(dev->local, 0, 0, out, &info), dvdError(0x023a00));
    EXPECT_TRUE(empty());
}

TEST_F(IoctlScsiTest, NoDvdStructureForCd)
{
    uint8_t  out[2052];
    uint32_t info;

    load();
    EXPECT_EQ(dev->ops->read_dvd_structure(dev->local, 0, 0, out, &info), dvdError(0x053000));
    EXPECT_TRUE(drive.structure_cdb.empty());
}

TEST_F(IoctlScsiTest, MakesQDataIfTheDriveRefuses)
{
    drive.refuses_q = true;
    load();
    drive.opcodes.clear();
    ASSERT_EQ(read(0x123), 1);
    EXPECT_EQ(buf[100], 0x23);
    EXPECT_EQ(buf[2352 + 1], 0x40); /* Data track, from the table of contents. */
    EXPECT_EQ(drive.opcodes.size(), 2u);

    /* It is remembered for this disc. */
    ASSERT_EQ(read(5000), 1);
    EXPECT_EQ(buf[2352 + 1], 0x00);
    EXPECT_EQ(buf[2352 + 15], 0x00);
    EXPECT_EQ(buf[2352 + 14], 0x40); /* Track 2. */
    EXPECT_EQ(drive.opcodes.size(), 3u);
}

TEST_F(IoctlScsiTest, MakesQDataIfTheDriveGivesNone)
{
    drive.empty_q = true;
    load();
    drive.opcodes.clear();
    ASSERT_EQ(read(0x123), 1);
    EXPECT_EQ(buf[2352 + 1], 0x40);
    EXPECT_EQ(drive.opcodes.size(), 1u);
}

TEST_F(IoctlScsiTest, NoSecondReadWithoutQAfterAnError)
{
    drive.bad = { 3000 };
    load();
    drive.opcodes.clear();
    EXPECT_EQ(read(3000), -1);
    EXPECT_EQ(drive.opcodes.size(), 1u);

    /* Outside the disc. */
    EXPECT_EQ(read(9000), -1);
    EXPECT_EQ(drive.opcodes.size(), 2u);
}

/* A guest asks for the position before the first playback. */
TEST_F(IoctlScsiTest, PositionBeforeTheDiscData)
{
    load();
    drive.opcodes.clear();
    dev->seek_pos = uint32_t(-150);
    ASSERT_EQ(read(0xffffffff), 1);
    EXPECT_TRUE(drive.opcodes.empty());
    EXPECT_EQ(buf[2352 + 1], 0x40);
    EXPECT_EQ(buf[2352 + 15], 0x40); /* Track 1. */
    EXPECT_TRUE(isZero(2352 + 16, 2352 + 24)); /* Index 0. */

    /* The core asks for the complete sector. Track 1 has data. */
    ASSERT_EQ(read(uint32_t(-150)), 2);
    EXPECT_TRUE(drive.opcodes.empty());
    EXPECT_EQ(buf[1], 0xff);
    EXPECT_EQ(buf[15], 0x01);
    EXPECT_TRUE(isZero(12, 15)); /* 00:00:00 */
    EXPECT_TRUE(isZero(16, 2352));
    EXPECT_EQ(read(uint32_t(-2)), 2);

    /* Before this area, there is nothing. */
    EXPECT_EQ(read(uint32_t(-151)), -1);
    cdrom_exit(0);

    /* An audio CD: 2 seconds of silence. */
    SimDrive audio;
    for (const int i : { 5, 16, 27, 38, 49 })
        audio.full[i] = 0x10;
    sim = &audio;
    load();
    EXPECT_FALSE(dev->ops->has_data(dev->local));
    ASSERT_EQ(read(uint32_t(-150)), 1);
    EXPECT_TRUE(isZero(0, 2352));
    EXPECT_EQ(buf[2352 + 1], 0x00);
    EXPECT_EQ(buf[2352 + 15], 0x40);
    cdrom_exit(0);
}

/* The complete path of a position request, through the core. */
TEST_F(IoctlScsiTest, CoreGetsThePositionBeforeTheDiscData)
{
    uint8_t answer[16] = { 1 }; /* Format 1: current position. */

    load();
    drive.opcodes.clear();
    dev->seek_pos = uint32_t(-150);
    cdrom_get_current_subchannel(dev, answer, 1);
    EXPECT_TRUE(drive.opcodes.empty());
    EXPECT_EQ(answer[2], 1); /* Track */
    EXPECT_EQ(answer[3], 0); /* Index */
}

TEST_F(IoctlScsiTest, ActivatesAfterTheLoadIsComplete)
{
    int calls   = 0;
    on_activate = [&](cdrom_t *d, void *local) {
        calls++;
        EXPECT_EQ(d->local, local);
        EXPECT_EQ(d->cd_status, CD_STATUS_STOPPED);
        EXPECT_EQ(d->cdrom_capacity, 8849u);
    };
    load();
    EXPECT_EQ(calls, 1);
}

TEST_F(IoctlScsiTest, AudioContinuesAfterUnreadableSector)
{
    load();
    drive.bad      = { 5001 };
    dev->cd_status = CD_STATUS_PLAYING;
    dev->seek_pos  = 5000;
    dev->cd_end    = 5010;
    dev->sound_on  = 1;

    std::vector<int16_t> out(3 * 2352 / 2);
    cdrom_audio_callback(dev, out.data(), int(out.size()));

    EXPECT_EQ(dev->cd_status, CD_STATUS_PLAYING);
    EXPECT_EQ(dev->seek_pos, 5003u);
    EXPECT_NE(out[0], 0);
    EXPECT_EQ(out[2352 / 2], 0);
    EXPECT_NE(out[2352], 0);

    /* With no disc, the playback stops. */
    drive.reads = { fault(0x023a00) };
    cdrom_audio_callback(dev, out.data(), int(out.size()));
    EXPECT_EQ(dev->cd_status, CD_STATUS_STOPPED);
}

TEST_F(IoctlScsiTest, SendsOneCommandAtATime)
{
    load();
    drive.real_delay_ms = 1;

    const auto reader = [&](const uint32_t first) {
        uint8_t data[2448];

        for (uint32_t i = 0; i < 100; i++) {
            ASSERT_EQ(dev->ops->read_sector(dev->local, data, first + i), 1);
            ASSERT_EQ(data[0], uint8_t(first + i));
        }
    };
    std::thread audio(reader, 5000);
    reader(0);
    audio.join();
    EXPECT_EQ(drive.overlaps, 0);
}

TEST_F(IoctlScsiTest, CloseWaitsForAnActiveRead)
{
    load();
    drive.real_delay_ms = 100;

    const cdrom_ops_t *ops   = dev->ops;
    void              *local = dev->local;
    std::atomic<int>   result { 99 };
    std::thread        audio([&] { uint8_t data[2448]; result = ops->read_sector(local, data, 5000); });

    while (drive.active == 0)
        std::this_thread::yield();
    cdrom_exit(0);
    EXPECT_EQ(drive.active, 0);
    EXPECT_EQ(drive.closed, 1);
    audio.join();
    /* The audio code must stop, because it does not check if the backend still exists. */
    EXPECT_EQ(result, 0);
}

/* Blocks a command until the test continues it. */
class Gate {
public:
    void wait()
    {
        reached = true;
        while (!opened)
            std::this_thread::yield();
    }
    std::atomic<bool> reached { false }, opened { false };
};

/*
 * Tests with the worker thread. The poll interval is short, and settle() waits for a
 * number of polls, so that an incorrect second notification has time to occur.
 */
class IoctlWorkerTest : public IoctlScsiTest {
protected:
    /* Members, because the worker uses them until TearDown() is complete. */
    Gate             gate;
    std::atomic<int> tocs { 0 };

    void SetUp() override
    {
        IoctlScsiTest::SetUp();
        worker                         = true;
        ioctl_scsi_times.poll_interval = 2;
        ioctl_scsi_times.eject_wait    = 20;
        drive.setDisc(10);
    }

    static bool eventually(const std::function<bool()> &f)
    {
        for (int i = 0; i < 3000; i++) {
            if (f())
                return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    }

    void settle(const int polls = 12)
    {
        const int start = drive.event_polls;

        ASSERT_TRUE(eventually([&] { return drive.event_polls >= (start + polls); }));
    }

    static uint32_t lastBlock(const int minutes) { return uint32_t(minutes) * 60 * 75 - 151; }

    uint32_t capacity() { return dev->ops->get_last_block(dev->local); }

    bool ready() { return !empty(); }

    static double seconds(const std::function<void()> &f)
    {
        const auto start = std::chrono::steady_clock::now();

        f();
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    }
};

TEST_F(IoctlWorkerTest, NoChangeWithoutReports)
{
    load();
    settle();
    EXPECT_EQ(loads, 0);
    EXPECT_TRUE(ready());
    EXPECT_EQ(read(1), 1);
}

TEST_F(IoctlWorkerTest, RemovesAndInsertsDiscs)
{
    load();
    for (int i = 1; i <= 3; i++) {
        drive.remove();
        ASSERT_TRUE(eventually([&] { return dev->cd_status == CD_STATUS_EMPTY; }));
        EXPECT_EQ(read(1), 0);
        settle();
        EXPECT_EQ(loads, i - 1);

        drive.insert(uint8_t(20 + i));
        ASSERT_TRUE(eventually([&] { return ready(); }));
        EXPECT_EQ(capacity(), lastBlock(20 + i));
        EXPECT_EQ(dev->cdrom_capacity, lastBlock(20 + i));
        EXPECT_EQ(read(1), 1);
        settle();
        EXPECT_EQ(loads, i);
    }
}

/* All reports that one inserted disc can give, in different orders. */
TEST_F(IoctlWorkerTest, GivesOneNotificationForEachDisc)
{
    struct {
        const char           *name;
        std::deque<int>       events;
        std::deque<uint32_t>  pending;
    } const cases[] = {
        { "event, then sense",  { 2 },          { 0x062800 }           },
        { "sense only",         {},             { 0x062800 }           },
        { "sense twice",        { 2 },          { 0x062800, 0x062800 } },
        { "removal first",      { 3 },          { 0x023a00, 0x062800 } },
        { "removal many times", { 3, 3 },       { 0x023a00, 0x023a00, 0x023a00, 0x023a00, 0x062800 } },
        { "both events",        { 3, 2 },       { 0x062800 }           },
        { "reset also",         { 2 },          { 0x062900, 0x062800 } },
        { "event only",         { 2 },          {}                     }
    };
    uint8_t minutes = 20;
    int     count   = 0;

    load();
    for (const auto &c : cases) {
        SCOPED_TRACE(c.name);
        drive.with([&] {
            drive.setDisc(++minutes);
            drive.events  = c.events;
            drive.pending = c.pending;
        });
        ASSERT_TRUE(eventually([&] { return loads == (count + 1); }));
        ASSERT_TRUE(eventually([&] { return ready(); }));
        settle();
        EXPECT_EQ(loads, ++count);
        EXPECT_EQ(capacity(), lastBlock(minutes));
        EXPECT_TRUE(ready());

        /* A late event for the same disc is not a new disc. */
        drive.with([&] { drive.events = { 2 }; });
        settle();
        EXPECT_EQ(loads, count);
        EXPECT_TRUE(ready());
    }
}

TEST_F(IoctlWorkerTest, GuestReadGetsTheReport)
{
    /* The worker does not poll here, so only the read can see the change. */
    ioctl_scsi_times.poll_interval = 1000000;
    load();
    drive.with([&] {
        drive.setDisc(30);
        drive.pending = { 0x062800 };
    });
    EXPECT_EQ(read(1), 0);
    ASSERT_TRUE(eventually([&] { return ready(); }));
    EXPECT_EQ(loads, 1);
    EXPECT_EQ(capacity(), lastBlock(30));
}

TEST_F(IoctlWorkerTest, ReadsWaitForThePublication)
{
    uint8_t          data[2448];
    std::atomic<int> result { 99 };

    load();
    on_load = [&] { gate.wait(); };
    drive.remove();
    drive.insert(30);
    ASSERT_TRUE(eventually([&] { return gate.reached.load(); }));

    drive.with([&] { drive.lbas.clear(); });
    std::thread guest([&] { result = dev->ops->read_sector(dev->local, data, 7); });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_EQ(result, 99);
    drive.with([&] { EXPECT_TRUE(drive.lbas.empty()); });

    gate.opened = true;
    guest.join();
    EXPECT_EQ(result, 1);
    EXPECT_EQ(data[0], 7);
    EXPECT_EQ(loads, 1);
}

TEST_F(IoctlWorkerTest, DriveIsGoneDuringThePublication)
{
    load();
    on_load = [&] {
        drive.with([&] { drive.connect_result = IOCTL_ABSENT; });
        drive.notify(IOCTL_DRIVE_GONE);
    };
    drive.remove();
    drive.insert(30);
    ASSERT_TRUE(eventually([&] { return drive.disconnects == 1; }));
    ASSERT_TRUE(eventually([&] { return dev->cd_status == CD_STATUS_EMPTY; }));
    EXPECT_TRUE(empty());
    EXPECT_EQ(read(1), 0);
}

TEST_F(IoctlWorkerTest, DiscChangesWhileItsDataIsRead)
{
    load();
    drive.remove();
    ASSERT_TRUE(eventually([&] { return dev->cd_status == CD_STATUS_EMPTY; }));
    drive.with([&] {
        /* The first table of contents belongs to a disc that is replaced immediately. */
        drive.hook = [&](const uint8_t op) {
            if ((op == 0x00) && (tocs == 1)) {
                tocs = 2;
                drive.insert(40);
            }
            if ((op == 0x43) && (tocs == 0))
                tocs = 1;
        };
    });
    drive.insert(30);
    ASSERT_TRUE(eventually([&] { return ready(); }));
    settle();
    EXPECT_EQ(tocs, 2);
    EXPECT_EQ(loads, 1);
    EXPECT_EQ(capacity(), lastBlock(40));
}

TEST_F(IoctlWorkerTest, EjectButtonOpensTheTray)
{
    load();
    drive.with([&] {
        drive.hook = [&](const uint8_t op) {
            /* The guest must see an empty drive before the tray opens. */
            if (op == 0x1b) {
                EXPECT_EQ(dev->cd_status, CD_STATUS_EMPTY);
            }
        };
        drive.events = { 1 };
    });
    ASSERT_TRUE(eventually([&] { return drive.ejects == 1; }));
    settle();
    EXPECT_EQ(drive.ejects, 1);
    EXPECT_EQ(loads, 0);
    EXPECT_TRUE(empty());
    EXPECT_STREQ(dev->image_path, "ioctl://optical/usb:1:2:3:Test");

    std::vector<uint8_t> ops;
    drive.with([&] { ops = drive.opcodes; });
    const auto eject = std::find(ops.begin(), ops.end(), 0x1b);
    ASSERT_NE(eject, ops.begin());
    EXPECT_EQ(*(eject - 1), 0x1e);

    drive.insert(30);
    ASSERT_TRUE(eventually([&] { return ready(); }));
    EXPECT_EQ(loads, 1);
}

TEST_F(IoctlWorkerTest, EjectButtonWorksWithoutAUsableDisc)
{
    /* For example a blank DVD. */
    drive.profile    = 0x0011;
    drive.last_block = 0;
    load();
    drive.with([&] { drive.events = { 1 }; });
    ASSERT_TRUE(eventually([&] { return drive.ejects == 1; }));
}

TEST_F(IoctlWorkerTest, DiscComesBackIfTheEjectFails)
{
    drive.eject_works = false;
    load();
    drive.with([&] { drive.events = { 1 }; });
    ASSERT_TRUE(eventually([&] { return drive.ejects == 1; }));
    ASSERT_TRUE(eventually([&] { return ready(); }));
    settle();
    EXPECT_EQ(loads, 1);
    EXPECT_EQ(drive.ejects, 1);
}

TEST_F(IoctlWorkerTest, EjectButtonWorksDuringContinuousReads)
{
    load();
    std::atomic<bool> stop { false };
    std::thread       guest([&] {
        uint8_t data[2448];

        while (!stop)
            dev->ops->read_sector(dev->local, data, 1);
    });
    drive.with([&] { drive.events = { 1 }; });
    EXPECT_TRUE(eventually([&] { return drive.ejects == 1; }));
    stop = true;
    guest.join();
    EXPECT_EQ(drive.overlaps, 0);
}

TEST_F(IoctlWorkerTest, DataOfAnActiveReadIsDiscarded)
{
    uint8_t          data[2448];
    std::atomic<int> result { 99 };

    load();
    drive.with([&] { drive.hook = [&](const uint8_t op) { if (op == 0xbe) gate.wait(); }; });
    std::thread guest([&] { result = dev->ops->read_sector(dev->local, data, 7); });
    ASSERT_TRUE(eventually([&] { return gate.reached.load(); }));
    drive.notify(IOCTL_DRIVE_GONE);
    gate.opened = true;
    guest.join();

    /* The command itself was successful. */
    EXPECT_EQ(result, 0);
    EXPECT_EQ(data[0], 0);
}

TEST_F(IoctlWorkerTest, ReconnectsAfterTheCableIsRemoved)
{
    load();
    for (int i = 1; i <= 2; i++) {
        drive.notify(IOCTL_DRIVE_GONE);
        ASSERT_TRUE(eventually([&] { return drive.disconnects == i; }));
        ASSERT_TRUE(eventually([&] { return dev->cd_status == CD_STATUS_EMPTY; }));
        EXPECT_EQ(read(1), 0);

        /* A different drive, and then the correct one. */
        drive.with([&] { drive.connect_result = IOCTL_ABSENT; });
        const int before = drive.connects;
        drive.notify(IOCTL_DRIVE_ARRIVED);
        ASSERT_TRUE(eventually([&] { return drive.connects == (before + 1); }));
        EXPECT_TRUE(empty());

        drive.with([&] { drive.connect_result = IOCTL_CONNECTED; });
        drive.notify(IOCTL_DRIVE_ARRIVED);
        ASSERT_TRUE(eventually([&] { return ready(); }));
        settle();
        EXPECT_EQ(loads, i);
        EXPECT_EQ(read(1), 1);
    }
}

TEST_F(IoctlWorkerTest, ConnectsADriveThatIsAbsentAtStart)
{
    drive.connect_result = IOCTL_ABSENT;
    load();
    EXPECT_TRUE(empty());
    drive.with([&] { drive.connect_result = IOCTL_CONNECTED; });
    drive.notify(IOCTL_DRIVE_ARRIVED);
    ASSERT_TRUE(eventually([&] { return ready(); }));
    EXPECT_EQ(loads, 1);
}

TEST_F(IoctlWorkerTest, DoesNotTakeADriveThatIsInUse)
{
    drive.connect_result = IOCTL_IN_USE;
    load();

    /* The notifications also report drives that are already connected. */
    drive.notify(IOCTL_DRIVE_ARRIVED);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_EQ(drive.connects, 1);

    drive.with([&] { drive.connect_result = IOCTL_CONNECTED; });
    drive.notify(IOCTL_DRIVE_GONE);
    drive.notify(IOCTL_DRIVE_ARRIVED);
    ASSERT_TRUE(eventually([&] { return ready(); }));
    EXPECT_EQ(drive.connects, 2);
}

TEST_F(IoctlWorkerTest, ReportsEachFailedConnection)
{
    /* A drive that is not connected is normal. */
    drive.connect_result = IOCTL_ABSENT;
    load();
    drive.with([&] { EXPECT_TRUE(drive.reports.empty()); });

    drive.with([&] { drive.connect_result = IOCTL_CONNECT_ERROR; });
    drive.notify(IOCTL_DRIVE_ARRIVED);
    ASSERT_TRUE(eventually([&] {
        bool reported = false;
        drive.with([&] { reported = !drive.reports.empty(); });
        return reported;
    }));

    /* There is no automatic retry, so there are no more reports. */
    drive.notify(IOCTL_DRIVE_ARRIVED);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    drive.with([&] { EXPECT_EQ(drive.reports, std::vector<ioctl_connect_t> { IOCTL_CONNECT_ERROR }); });

    drive.with([&] { drive.connect_result = IOCTL_CONNECTED; });
    drive.notify(IOCTL_DRIVE_GONE);
    drive.notify(IOCTL_DRIVE_ARRIVED);
    ASSERT_TRUE(eventually([&] { return ready(); }));
    drive.with([&] { EXPECT_EQ(drive.reports.size(), 1u); });
}

TEST_F(IoctlWorkerTest, EmptyStatusIsRestored)
{
    load();
    drive.remove();
    ASSERT_TRUE(eventually([&] { return dev->cd_status == CD_STATUS_EMPTY; }));
    dev->cd_status = CD_STATUS_STOPPED;
    EXPECT_TRUE(eventually([&] { return dev->cd_status == CD_STATUS_EMPTY; }));
}

/* Same layout and same addresses, but different data. */
TEST_F(IoctlWorkerTest, ReadAheadIsClearedForANewDvd)
{
    drive.profile = 0x0010;
    load();
    for (uint32_t i = 10; i < 15; i++)
        ASSERT_EQ(read(i), 2);
    EXPECT_EQ(buf[16], 14);

    drive.remove();
    ASSERT_TRUE(eventually([&] { return dev->cd_status == CD_STATUS_EMPTY; }));
    EXPECT_EQ(read(15), 0);
    EXPECT_TRUE(isZero());
    drive.with([&] { drive.dvd_seed = 100; });
    drive.insert(30);
    ASSERT_TRUE(eventually([&] { return ready(); }));
    ASSERT_EQ(read(15), 2);
    EXPECT_EQ(buf[16], 115);
}

TEST_F(IoctlWorkerTest, DiscChangeDuringReadAhead)
{
    drive.profile = 0x0010;
    load();
    ASSERT_EQ(read(10), 2);
    drive.with([&] {
        drive.lbas.clear();
        drive.dvd_seed = 100;
        drive.pending  = { 0x062800 };
        drive.hook     = [&](const uint8_t op) {
            /* Let the read get the report, and not the worker. */
            if (op == 0x4a)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
        };
    });
    EXPECT_TRUE(eventually([&] { return (read(11) == 2) && (buf[16] == 111); }));
    EXPECT_TRUE(eventually([&] { return loads == 1; }));
}

TEST_F(IoctlWorkerTest, ChangesBetweenCdAndDvd)
{
    load();
    drive.remove();
    ASSERT_TRUE(eventually([&] { return dev->cd_status == CD_STATUS_EMPTY; }));
    drive.with([&] { drive.profile = 0x0010; });
    drive.insert(30);
    ASSERT_TRUE(eventually([&] { return ready(); }));
    EXPECT_EQ(dev->cd_status, CD_STATUS_DVD);
    EXPECT_EQ(capacity(), 3829983u);
    EXPECT_EQ(read(1), 2);

    /* A late event is not a new disc, but a different size is. */
    drive.with([&] { drive.events = { 2 }; });
    settle();
    EXPECT_EQ(loads, 1);
    drive.with([&] {
        drive.last_block = 2298495;
        drive.events     = { 2 };
    });
    ASSERT_TRUE(eventually([&] { return (loads == 2) && ready(); }));
    EXPECT_EQ(capacity(), 2298495u);

    drive.remove();
    ASSERT_TRUE(eventually([&] { return dev->cd_status == CD_STATUS_EMPTY; }));
    drive.with([&] { drive.profile = 0x0008; });
    drive.insert(20);
    ASSERT_TRUE(eventually([&] { return ready(); }));
    EXPECT_EQ(capacity(), lastBlock(20));
    EXPECT_EQ(read(1), 1);
    EXPECT_EQ(loads, 3);
}

TEST_F(IoctlWorkerTest, WaitsForTheDiscToStart)
{
    for (int i = 0; i < 20; i++)
        drive.tur.push_back(fault(0x020401));
    load();
    EXPECT_TRUE(empty());
    ASSERT_TRUE(eventually([&] { return ready(); }));
    settle();
    EXPECT_EQ(loads, 1);
}

TEST_F(IoctlWorkerTest, StopsReadingAnUnreadableDisc)
{
    load();
    drive.remove();
    ASSERT_TRUE(eventually([&] { return dev->cd_status == CD_STATUS_EMPTY; }));
    drive.insert(0);
    drive.with([&] { drive.full.clear(); drive.normal.clear(); drive.opcodes.clear(); });
    settle(40);
    EXPECT_EQ(loads, 0);
    drive.with([&] { EXPECT_LE(std::count(drive.opcodes.begin(), drive.opcodes.end(), 0x43), 12); });

    drive.remove();
    settle();
    drive.insert(30);
    ASSERT_TRUE(eventually([&] { return ready(); }));
    EXPECT_EQ(loads, 1);
}

TEST_F(IoctlWorkerTest, WorksWithoutTheEventCommand)
{
    drive.has_events = false;
    load();
    drive.remove();
    ASSERT_TRUE(eventually([&] { return dev->cd_status == CD_STATUS_EMPTY; }));
    drive.insert(30);
    ASSERT_TRUE(eventually([&] { return ready(); }));
    EXPECT_EQ(loads, 1);
    EXPECT_EQ(drive.event_polls, 1);
}

TEST_F(IoctlWorkerTest, WaitingReadGoesBeforeTheWorker)
{
    std::atomic<int> result { 99 };

    /* Block the first of the two commands of a poll, and let a read wait for it. */
    ioctl_scsi_times.poll_interval = 100;
    load();
    drive.with([&] {
        drive.opcodes.clear();
        drive.hook = [&](const uint8_t op) { if ((op == 0x4a) && !gate.reached) gate.wait(); };
    });
    ASSERT_TRUE(eventually([&] { return gate.reached.load(); }));
    std::thread guest([&] { uint8_t data[2448]; result = dev->ops->read_sector(dev->local, data, 7); });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_EQ(result, 99);
    gate.opened = true;
    guest.join();
    EXPECT_EQ(result, 1);
    drive.with([&] {
        ASSERT_GE(drive.opcodes.size(), 2u);
        EXPECT_EQ(drive.opcodes[0], 0x4a);
        EXPECT_EQ(drive.opcodes[1], 0xbe);
    });
}

/* The guest and the CD audio thread: there is always a read that waits. */
TEST_F(IoctlWorkerTest, WaitingReadsDoNotStopTheWorker)
{
    std::atomic<bool>        stop { false };
    std::vector<std::thread> guests;

    ioctl_scsi_times.poll_late = 20;
    load();
    drive.with([&] {
        drive.hook = [](const uint8_t op) {
            if (op == 0xbe)
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
        };
    });
    for (int i = 0; i < 4; i++)
        guests.emplace_back([&] {
            uint8_t data[2448];

            while (!stop)
                dev->ops->read_sector(dev->local, data, 1);
        });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    drive.with([&] { drive.events = { 1 }; });
    EXPECT_TRUE(eventually([&] { return drive.ejects == 1; }));
    stop = true;
    for (auto &t : guests)
        t.join();
    EXPECT_EQ(drive.overlaps, 0);
}

TEST_F(IoctlWorkerTest, WaitOfAReadHasALimit)
{
    load();
    ioctl_scsi_times.read_wait = 50;
    drive.with([&] { drive.hook = [&](const uint8_t op) { if (op == 0x4a) gate.wait(); }; });
    ASSERT_TRUE(eventually([&] { return gate.reached.load(); }));
    EXPECT_EQ(read(1), -1);
    EXPECT_TRUE(isZero());
    gate.opened = true;
    EXPECT_TRUE(eventually([&] { return read(1) == 1; }));
}

TEST_F(IoctlWorkerTest, ClosesDuringAWorkerCommandAndAWaitingRead)
{
    std::atomic<int> result { 99 };

    load();
    drive.with([&] { drive.hook = [&](const uint8_t op) { if (op == 0x4a) gate.wait(); }; });
    ASSERT_TRUE(eventually([&] { return gate.reached.load(); }));

    const cdrom_ops_t *ops   = dev->ops;
    void              *local = dev->local;
    std::thread        guest([&] { uint8_t data[2448]; result = ops->read_sector(local, data, 7); });
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    std::thread closer([&] { cdrom_exit(0); });

    /* The waiting read stops immediately, and does not send its command. */
    EXPECT_TRUE(eventually([&] { return result == 0; }));
    EXPECT_EQ(drive.closed, 0);
    gate.opened = true;
    guest.join();
    closer.join();
    EXPECT_EQ(drive.closed, 1);
    EXPECT_EQ(drive.disconnects, 1);
    EXPECT_EQ(drive.stops, 1);
    EXPECT_TRUE(drive.lbas.empty());
}

TEST_F(IoctlWorkerTest, ClosesDuringAConnection)
{
    drive.connect_result = IOCTL_ABSENT;
    load();
    drive.connect_hangs = true;
    drive.notify(IOCTL_DRIVE_ARRIVED);
    ASSERT_TRUE(eventually([&] { return drive.connects == 2; }));
    EXPECT_LT(seconds([&] { cdrom_exit(0); }), 1.0);
    EXPECT_TRUE(drive.cancel_seen);
    EXPECT_TRUE(drive.reports.empty());
    EXPECT_EQ(drive.closed, 1);
    EXPECT_EQ(drive.disconnects, 0);
}

TEST_F(IoctlWorkerTest, ClosesDuringAPublication)
{
    load();
    on_load = [&] { gate.wait(); };
    drive.remove();
    drive.insert(30);
    ASSERT_TRUE(eventually([&] { return gate.reached.load(); }));
    std::thread closer([&] { cdrom_exit(0); });
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    EXPECT_EQ(drive.closed, 0);
    gate.opened = true;
    closer.join();
    EXPECT_EQ(drive.closed, 1);
    EXPECT_EQ(dev->local, nullptr);
    EXPECT_EQ(dev->cd_status, CD_STATUS_EMPTY);
}
} // namespace

extern "C" {
uint64_t TIMER_USEC = 1;
uint64_t tsc        = 0;

void *
image_open(cdrom_t *dev, const char *)
{
    const ioctl_transport_t t     = sim->transport();
    void                   *local = ioctl_scsi_open(dev, &t);

    if (local != nullptr) {
        real_ops        = dev->ops;
        hooked_ops      = *dev->ops;
        hooked_ops.load = [](const void *l) {
            loads++;
            if (on_load)
                on_load();
            real_ops->load(l);
        };
        hooked_ops.activate = [](void *l) {
            if (on_activate)
                on_activate(&cdrom[0], l);
            if (worker)
                real_ops->activate(l);
        };
        dev->ops = &hooked_ops;
    }
    return local;
}

void *wimage_open(void *, const char *, int) { return nullptr; }
void  log_close(void *) {}
void  log_fatal(void *, const char *, ...) { std::abort(); }
void *log_open(const char *) { return nullptr; }
void  log_out(void *, const char *, va_list) {}
void  pclog(const char *, ...) {}
void  ui_sb_update_icon(int, int) {}
void  ui_sb_update_icon_write(int, int) {}
}
