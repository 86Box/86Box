/*
 * The drive table's per-disc-type speeds, and what follows from them: which
 * discs a drive takes, the speeds it reads and writes them at, and the
 * profiles GET CONFIGURATION reports. Discs come from a stand-in backend.
 */
#include <gtest/gtest.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <vector>
extern "C" {
#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/device.h>
#include <86box/scsi.h>
#include <86box/scsi_device.h>
#include <86box/cdrom.h>
#include <86box/hdc_ide.h>
#include <86box/scsi_cdrom.h>
#include <86box/scsi_pd.h>
}

namespace {
int
typeOf(const char *name)
{
    const int type = cdrom_get_from_internal_name(name);

    EXPECT_STRNE(cdrom_get_internal_name(type), "") << name;
    return type;
}

const cdrom_media_speed_t &
speedOf(const int type, const int media)
{
    return cdrom_drive_types[type].media[media];
}

bool
isGenericRow(const int type)
{
    return !std::strcmp(cdrom_drive_types[type].vendor, EMU_NAME);
}

/* Every row but the empty one at the end. */
std::vector<int>
allTypes()
{
    std::vector<int> types;

    for (int t = 0; cdrom_drive_types[t].internal_name[0] != '\0'; t++)
        types.push_back(t);
    return types;
}

TEST(DriveTableTest, EveryDriveReadsPressedCds)
{
    for (const int t : allTypes())
        EXPECT_NE(speedOf(t, CDROM_MEDIA_CD_ROM).read, 0) << cdrom_get_internal_name(t);
}

TEST(DriveTableTest, DrivesWriteOnlyWhatTheyRead)
{
    for (const int t : allTypes())
        for (int m = 0; m < CDROM_MEDIA_COUNT; m++)
            if (speedOf(t, m).write != 0) {
                EXPECT_NE(speedOf(t, m).read, 0) << cdrom_get_internal_name(t) << " medium " << m;
            }
}

TEST(DriveTableTest, PressedDiscsHaveNoWriteSpeed)
{
    for (const int t : allTypes())
        for (const int m : { CDROM_MEDIA_CD_ROM, CDROM_MEDIA_DVD_ROM, CDROM_MEDIA_HDDVD_ROM, CDROM_MEDIA_BD_ROM })
            EXPECT_EQ(speedOf(t, m).write, 0) << cdrom_get_internal_name(t) << " medium " << m;
}

TEST(DriveTableTest, OnlyGenericDrivesLeaveSpeedsToTheUser)
{
    for (const int t : allTypes()) {
        if (isGenericRow(t))
            continue;
        for (int m = 0; m < CDROM_MEDIA_COUNT; m++) {
            EXPECT_GE(speedOf(t, m).read, 0) << cdrom_get_internal_name(t) << " medium " << m;
            EXPECT_GE(speedOf(t, m).write, 0) << cdrom_get_internal_name(t) << " medium " << m;
        }
    }
}

TEST(DriveTableTest, DriveFamiliesBuildOnEachOther)
{
    for (const int t : allTypes()) {
        const char *name = cdrom_get_internal_name(t);
        const bool  dvd  = speedOf(t, CDROM_MEDIA_DVD_ROM).read != 0;

        EXPECT_TRUE(dvd || (speedOf(t, CDROM_MEDIA_DVD_RAM).read == 0)) << name;
        EXPECT_TRUE(dvd || (speedOf(t, CDROM_MEDIA_HDDVD_ROM).read == 0)) << name;
        EXPECT_TRUE(dvd || (speedOf(t, CDROM_MEDIA_BD_ROM).read == 0)) << name;
    }
}

TEST(DriveTableTest, RecordableDiscsReadNoFasterThanPressedOnes)
{
    for (const int t : allTypes()) {
        if (isGenericRow(t))
            continue;
        const char *name = cdrom_get_internal_name(t);

        EXPECT_LE(speedOf(t, CDROM_MEDIA_CD_R).read, speedOf(t, CDROM_MEDIA_CD_ROM).read) << name;
        EXPECT_LE(speedOf(t, CDROM_MEDIA_CD_RW).read, speedOf(t, CDROM_MEDIA_CD_ROM).read) << name;
        EXPECT_LE(speedOf(t, CDROM_MEDIA_DVD_RAM).read, speedOf(t, CDROM_MEDIA_DVD_ROM).read) << name;
    }
}

TEST(DriveTableTest, InternalNamesAreUnique)
{
    /* Two rows share this one; configurations name it, so it can not simply change. */
    const std::set<std::string> known = { "liteon_812s" };
    std::set<std::string>       seen;

    for (const int t : allTypes()) {
        const std::string name = cdrom_get_internal_name(t);

        if (!seen.insert(name).second) {
            EXPECT_TRUE(known.count(name)) << name << " is used twice";
        }
    }
}

TEST(DriveTableTest, Nec260ConfigMigration)
{
    const int drive = cdrom_get_from_internal_name("nec_260");
    ASSERT_GE(drive, 0);
    EXPECT_EQ(cdrom_get_from_internal_name("nec_260_early"), -1);
    EXPECT_STREQ(cdrom_get_revision(drive), "1.01");
    EXPECT_EQ(cdrom_get_speed(drive), 2);

    for (const char *name : { "nec_260_early", "nec_260", "NEC_CD-ROM_DRIVE260_1.00", "NEC_CD-ROM_DRIVE260_1.01" }) {
        SCOPED_TRACE(name);
        for (int speed : { 2, 4, 8 }) {
            const int type = cdrom_get_from_config(name, &speed);
            ASSERT_EQ(type, drive);
            EXPECT_STREQ(cdrom_get_internal_name(type), "nec_260");
            EXPECT_EQ(speed, 2);
        }
    }

    int speed = 4;
    EXPECT_EQ(cdrom_get_from_config("86cd", &speed), typeOf("86cd"));
    EXPECT_EQ(speed, 4);
}

TEST(DriveTableTest, GenericHdDrivesTakeTheirOwnFormats)
{
    EXPECT_TRUE(cdrom_is_hd_dvd(typeOf("86hddvd")));
    EXPECT_FALSE(cdrom_is_bd(typeOf("86hddvd")));
    EXPECT_FALSE(cdrom_is_hd_dvd(typeOf("86bd")));
    EXPECT_TRUE(cdrom_is_bd(typeOf("86bd")));
    EXPECT_TRUE(cdrom_is_hd_dvd(typeOf("86ultra")));
    EXPECT_TRUE(cdrom_is_bd(typeOf("86ultra")));
    EXPECT_FALSE(cdrom_is_hd_dvd(typeOf("86dvd")));
    EXPECT_FALSE(cdrom_is_bd(typeOf("86dvd")));
}

TEST(DriveTableTest, SpeedGetters)
{
    EXPECT_EQ(cdrom_get_speed(typeOf("86cd")), -1);
    EXPECT_TRUE(cdrom_is_generic(typeOf("86cd")));
    EXPECT_FALSE(cdrom_is_generic(typeOf("yamaha_crw4416s")));
    EXPECT_EQ(cdrom_get_speed(typeOf("yamaha_crw4416s")), 16);
    EXPECT_EQ(cdrom_get_dvd_speed(typeOf("yamaha_crw4416s")), 0);
    EXPECT_EQ(cdrom_get_dvd_speed(typeOf("hldtst_4160")), 16);
    EXPECT_EQ(cdrom_get_hd_speed(typeOf("plextor_b900a")), 2);
    EXPECT_EQ(cdrom_get_hd_speed(typeOf("nec_hr1100a")), 2);
    EXPECT_EQ(cdrom_get_hd_speed(typeOf("86ultra")), -1);
    EXPECT_EQ(cdrom_get_hd_speed(typeOf("hldtst_4160")), 0);
}

TEST(DriveTableTest, WriteSpeedIsTheFasterCdOne)
{
    EXPECT_EQ(cdrom_get_write_speed(typeOf("86cd")), -1);
    EXPECT_EQ(cdrom_get_write_speed(typeOf("86cdr")), -1);
    EXPECT_EQ(cdrom_get_write_speed(typeOf("86cdrw")), 48);
    EXPECT_EQ(cdrom_get_write_speed(typeOf("hldtst_4160")), 40);
    EXPECT_EQ(cdrom_get_write_speed(typeOf("yamaha_crw4416s")), 4);
    EXPECT_EQ(cdrom_get_write_speed(typeOf("philips_2000")), 2);
}

TEST(DriveTableTest, PdDrives)
{
    const std::set<std::string> pd = { "86pd", "compaq_pd1", "matshita_lf1000", "matshita_lf1195c", "teac_pd518e" };

    for (const int t : allTypes())
        EXPECT_EQ(!!cdrom_is_pd(t), pd.count(cdrom_get_internal_name(t)) != 0) << cdrom_get_internal_name(t);
    EXPECT_FALSE(cdrom_is_writable(typeOf("86pd")));
    EXPECT_TRUE(cdrom_writes_media(typeOf("86pd"), CDROM_MEDIA_PD));
    EXPECT_EQ(speedOf(typeOf("teac_pd518e"), CDROM_MEDIA_PD).read, 4);
    EXPECT_EQ(speedOf(typeOf("teac_pd518e"), CDROM_MEDIA_PD).write, 2);
    EXPECT_FALSE(cdrom_is_dvd(typeOf("86pd")));
}

TEST(DriveTableTest, WriterKinds)
{
    EXPECT_TRUE(cdrom_is_cdr(typeOf("86cdr")));
    EXPECT_FALSE(cdrom_is_cdrw(typeOf("86cdr")));
    EXPECT_TRUE(cdrom_is_writable(typeOf("86cdr")));
    EXPECT_TRUE(cdrom_is_cdrw(typeOf("86cdrw")));
    EXPECT_FALSE(cdrom_is_dvdram(typeOf("86cdrw")));
    EXPECT_TRUE(cdrom_is_dvdram(typeOf("86dvdram")));
    EXPECT_FALSE(cdrom_is_dvdram(typeOf("86dvd")));
    EXPECT_FALSE(cdrom_is_writable(typeOf("86dvd")));
    EXPECT_TRUE(cdrom_is_dvdram(typeOf("hldtst_h10n")));
    EXPECT_FALSE(cdrom_is_writable(typeOf("hldtst_h10n")));
}

/* A disc in the stand-in backend. */
struct Disc {
    int      is_dvd;   /* What ops->is_dvd() returns: 0 CD, 1 DVD, 2 HD DVD, 3 Blu-ray. */
    uint32_t sectors;
    int      blank;    /* CD_BLANK_* */
    int      dvd_ram;
    int      cd_type;  /* What ops->get_cd_media_type() returns, -1 for no such op. */
};

const Disc kCd     = { 0, 300000, CD_BLANK_NOT, 0, -1 };
const Disc kCdR    = { 0, 300000, CD_BLANK_CDR, 0, -1 };
const Disc kCdRw   = { 0, 300000, CD_BLANK_CDRW, 0, -1 };
const Disc kMdsCdR = { 0, 300000, CD_BLANK_NOT, 0, CDROM_MEDIA_CD_R };
const Disc kDvd    = { 1, 2000000, CD_BLANK_NOT, 0, -1 };
const Disc kDvdRam = { 1, 2000000, CD_BLANK_NOT, 1, -1 };
const Disc kHdDvd  = { 2, 10000000, CD_BLANK_NOT, 0, -1 };
const Disc kBd     = { 3, 12000000, CD_BLANK_NOT, 0, -1 };
const Disc kBigBd  = { 3, 20000000, CD_BLANK_NOT, 0, -1 };
const Disc kBigDvd = { 1, 9000000, CD_BLANK_NOT, 0, -1 };

const Disc *current_disc;

int
discIsDvd(const void *)
{
    return current_disc->is_dvd;
}

uint32_t
discLastBlock(const void *)
{
    return current_disc->sectors;
}

int
discCdType(const void *)
{
    return current_disc->cd_type;
}

int
discNo(const void *)
{
    return 0;
}

int
discYes(const void *)
{
    return 1;
}

void
discClose(void *)
{
}

class MediaTest : public ::testing::Test {
protected:
    cdrom_t      *drv = &cdrom[0];
    scsi_cdrom_t *dev = nullptr;
    cdrom_ops_t   ops{};

    void SetUp() override
    {
        std::memset(scsi_devices, 0x00, sizeof(scsi_devices));
    }

    void TearDown() override
    {
        if (drv->priv != nullptr) {
            scsi_cdrom_t *d = static_cast<scsi_cdrom_t *>(drv->priv);

            if (d->pd != nullptr)
                scsi_pd_close(d->pd);
            free(d->buffer);
            free(d);
        }
        std::memset(drv, 0x00, sizeof(cdrom_t));
    }

    void attach(const char *name, const int restricted = 1, const int bus = CDROM_BUS_SCSI)
    {
        TearDown();
        drv->type                = typeOf(name);
        drv->bus_type            = bus;
        drv->is_early            = cdrom_is_early(drv->type);
        drv->speed               = 24;
        drv->dvd_speed           = 6;
        drv->hd_speed            = 2;
        drv->restricted_capacity = restricted;
        scsi_cdrom_drive_reset(0);

        dev = static_cast<scsi_cdrom_t *>(drv->priv);
        ASSERT_NE(dev, nullptr);

        drv->real_speed = cdrom_is_generic(drv->type) ? drv->speed : cdrom_get_speed(drv->type);
        drv->cur_speed  = drv->real_speed;
    }

    void insert(const Disc &disc)
    {
        current_disc           = &disc;
        ops                    = {};
        ops.is_dvd             = discIsDvd;
        ops.get_last_block     = discLastBlock;
        ops.has_audio          = discNo;
        ops.has_data           = discYes;
        ops.close              = discClose;
        ops.get_cd_media_type  = (disc.cd_type >= 0) ? discCdType : nullptr;
        drv->ops               = &ops;
        drv->local             = &ops;
        drv->blank_media       = disc.blank;
        drv->dvd_ram           = disc.dvd_ram;
        drv->cd_status         = CD_STATUS_EMPTY;
        cdrom_update_status(drv);
    }

    bool rejected() const
    {
        return (drv->cd_status == CD_STATUS_DVD_REJECTED) || (drv->cd_status == CD_STATUS_HDDVD_REJECTED) ||
               (drv->cd_status == CD_STATUS_BLURAY_REJECTED);
    }

    /*
     * GET CONFIGURATION, all features, as a guest sends it; the second try is past UNIT ATTENTION.
     * A SCSI PD drive has the CD-ROM device on LUN 1, behind the PD one.
     */
    std::vector<uint8_t> configuration()
    {
        const uint8_t lun     = cdrom_is_pd(drv->type) ? 1 : 0;
        const uint8_t cdb[12] = { 0x46, static_cast<uint8_t>(lun << 5), 0, 0, 0, 0, 0, 0xff, 0xff, 0, 0, 0 };

        for (int i = 0; i < 2; i++) {
            scsi_devices[0][0].buffer_length = -1;
            scsi_devices[0][0].command(reinterpret_cast<scsi_common_t *>(dev), cdb);
            if ((dev->sense[2] & 0x0f) == 0)
                break;
        }
        EXPECT_EQ(dev->sense[2] & 0x0f, 0);

        const uint32_t len = (dev->buffer[0] << 24) | (dev->buffer[1] << 16) | (dev->buffer[2] << 8) | dev->buffer[3];
        return { dev->buffer, dev->buffer + len + 4 };
    }

    std::vector<int> profiles()
    {
        const auto       b = configuration();
        std::vector<int> list;

        EXPECT_EQ((b[8] << 8) | b[9], 0);
        for (int i = 12; i < (12 + b[11]); i += 4)
            list.push_back((b[i] << 8) | b[i + 1]);
        return list;
    }

    int currentProfile()
    {
        const auto b = configuration();

        return (b[6] << 8) | b[7];
    }

    bool hasFeature(const int code)
    {
        const auto b = configuration();

        for (size_t i = 8; (i + 4) <= b.size(); i += 4 + b[i + 3])
            if (((b[i] << 8) | b[i + 1]) == code)
                return true;
        return false;
    }
};

TEST_F(MediaTest, Nec260ModeSense)
{
    ide_t    ide{};
    ide_tf_t tf{};
    ide.tf        = &tf;
    ide_drives[0] = &ide;
    attach("nec_260", 1, CDROM_BUS_ATAPI);
    ide_drives[0] = nullptr;

    auto sense = [&](uint8_t page, uint8_t length = 64) {
        const uint8_t cdb[12] = { 0x5a, 0, page, 0, 0, 0, 0, 0, length };
        tf.request_length     = 2048;
        ide_drives[0]         = &ide;
        ide.packet_command(ide.sc, cdb);
        ide_drives[0] = nullptr;
    };

    // M16A 1.01 MODE SENSE(10) responses after the eight-byte header.
    const uint8_t defaults[] = {
        0x01, 6, 0, 0x0f, 0, 0, 0, 0,
        0x0d, 6, 0, 9, 0, 0x3c, 0, 0x4b,
        0x0e, 14, 4, 0, 0, 0, 0, 0, 1, 0xff, 2, 0xff, 0, 0, 0, 0,
        0x0f, 14, 0, 0, 0xe7, 0x3f, 0, 0, 1, 0x61, 0, 0x28, 1, 0, 1, 0x61
    };
    const uint8_t changeable[sizeof(defaults)] = {
        0x01, 6, 1, 0xff, 0, 0, 0, 0,
        0x0d, 6, 0, 0x0f, 0, 0, 0, 0,
        0x0e, 14, 0, 0, 0, 0, 0, 0, 3, 0xff, 3, 0xff, 0, 0, 0, 0,
        0x0f, 14, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
    };

    // Both firmware revisions accept the same 15 page/control combinations.
    for (int code = 0; code <= 0xff; code++) {
        SCOPED_TRACE(code);
        sense(code);
        const int   page = code & 0x3f;
        const int   pc   = code >> 6;
        const auto *data = pc == 1 ? changeable : defaults;
        size_t      pos  = 0;
        while (page != 0x3f && pos < sizeof(defaults) && data[pos] != page)
            pos += data[pos + 1] + 2;
        if (pc == 3 || pos == sizeof(defaults)) {
            EXPECT_EQ(dev->packet_status, PHASE_ERROR);
            EXPECT_EQ(dev->sense[2] & 0x0f, SENSE_ILLEGAL_REQUEST);
            EXPECT_EQ(dev->sense[12], ASC_INV_FIELD_IN_CMD_PACKET);
            continue;
        }

        const int len = page == 0x3f ? sizeof(defaults) : data[pos + 1] + 2;
        ASSERT_EQ(dev->packet_status, PHASE_DATA_IN);
        ASSERT_EQ(dev->packet_len, 8 + len);
        EXPECT_EQ((dev->buffer[0] << 8) | dev->buffer[1], 6 + len);
        EXPECT_EQ(std::memcmp(dev->buffer + 8, data + pos, len), 0);
    }

    sense(0x0f, 8);
    ASSERT_EQ(dev->packet_status, PHASE_DATA_IN);
    EXPECT_EQ(dev->packet_len, 8);
    EXPECT_EQ(dev->buffer[1], 22);

    ide_drives[0] = &ide;
    attach("nec_289", 1, CDROM_BUS_ATAPI);
    ide_drives[0] = nullptr;
    sense(0x2a);
    ASSERT_EQ(dev->packet_status, PHASE_DATA_IN);
    EXPECT_EQ(dev->buffer[8], 0x2a);
}

TEST_F(MediaTest, NecAtapiDeviceReset)
{
    const struct {
        const char *drive;
        uint8_t     status;
        uint16_t    cylinder;
    } cases[] = {
        { "nec_260", 0x50, 0x0000 },
        { "nec_289", 0x00, 0xeb14 },
    };

    for (const auto &c : cases) {
        SCOPED_TRACE(c.drive);
        ide_t    ide{};
        ide_tf_t tf{};

        ide.tf        = &tf;
        ide_drives[0] = &ide;
        attach(c.drive, 1, CDROM_BUS_ATAPI);
        EXPECT_EQ(tf.atastat, c.status);
        EXPECT_EQ(tf.cylinder, c.cylinder);

        tf.atastat  = 0x80;
        tf.cylinder = 0x1234;
        ide.device_reset(ide.sc);
        ide_drives[0] = nullptr;

        EXPECT_EQ(tf.atastat, c.status);
        EXPECT_EQ(tf.cylinder, c.cylinder);
    }
}

TEST_F(MediaTest, NecAtapiRead10PhaseSize)
{
    const uint8_t cdb[12] = { 0x28, 0, 0, 0, 0, 23, 0, 0, 3 };
    const struct {
        const char *drive;
        int         bytes;
    } cases[] = {
        { "nec_260", 2048 },
        { "nec_289", 6144 },
    };

    for (const auto &c : cases) {
        SCOPED_TRACE(c.drive);
        ide_t    ide{};
        ide_tf_t tf{};

        ide.tf        = &tf;
        ide_drives[0] = &ide;
        attach(c.drive, 1, CDROM_BUS_ATAPI);
        insert(kCd);

        drv->cdrom_capacity = kCd.sectors;
        ops.read_sector     = [](const void *, uint8_t *buffer, uint32_t) {
            std::memset(buffer, 0, RAW_SECTOR_SIZE);
            buffer[15] = 1; /* Mode 1 */
            return 2;       /* Synthesized sector without EDC. */
        };

        for (int i = 0; i < 2; i++) {
            tf.request_length = 6144;
            ide.packet_command(ide.sc, cdb);
            if ((dev->packet_status != PHASE_ERROR) || ((tf.error >> 4) != SENSE_UNIT_ATTENTION))
                break;
        }
        ide_drives[0] = nullptr;

        ASSERT_EQ(dev->packet_status, PHASE_DATA_IN);
        EXPECT_EQ(dev->packet_len, 6144);
        EXPECT_EQ(tf.request_length, c.bytes);
        EXPECT_EQ(dev->max_transfer_len, c.bytes);
    }
}

/*
 * Reads at the end of the disc. The backend, like an image, has nothing past
 * the last block. Windows 9x reads 8 KB at a time, also across the end, and
 * took a read that ended there without data or an error for a good one.
 */
class DiscEndTest : public MediaTest {
protected:
    enum Transfer { SCSI, PIO, DMA };

    const uint32_t last = kCd.sectors;
    ide_t          ide{};
    ide_tf_t       tf{};
    Transfer       how = SCSI;

    void setUp(const Transfer transfer)
    {
        how           = transfer;
        ide           = {};
        tf            = {};
        ide.tf        = &tf;
        ide_drives[0] = &ide;
        attach("86cd", 1, (how == SCSI) ? CDROM_BUS_SCSI : CDROM_BUS_ATAPI);
        insert(kCd);
        ops.read_sector = [](const void *, uint8_t *buffer, uint32_t lba) {
            if (lba > kCd.sectors)
                return 0;
            std::memset(buffer, static_cast<int>(lba & 0xff), RAW_SECTOR_SIZE);
            buffer[15] = 1; /* Mode 1 */
            return 2;       /* Synthesized sector without EDC. */
        };
        /* Past UNIT ATTENTION. */
        command({ 0x00 });
        command({ 0x00 });
    }

    ~DiscEndTest() override
    {
        ide_drives[0] = nullptr;
    }

    void command(const std::array<uint8_t, 12> &cdb)
    {
        tf.request_length = 65534;
        tf.features       = (how == DMA) ? 1 : 0;
        if (how == SCSI) {
            scsi_devices[0][0].buffer_length = -1;
            scsi_devices[0][0].command(reinterpret_cast<scsi_common_t *>(dev), cdb.data());
        } else
            ide.packet_command(ide.sc, cdb.data());
    }

    void read10(const uint32_t lba, const int count)
    {
        command({ 0x28, 0, static_cast<uint8_t>(lba >> 24), static_cast<uint8_t>(lba >> 16),
                  static_cast<uint8_t>(lba >> 8), static_cast<uint8_t>(lba), 0,
                  static_cast<uint8_t>(count >> 8), static_cast<uint8_t>(count) });
    }

    void read12(const uint32_t lba, const uint32_t count)
    {
        command({ 0xa8, 0, static_cast<uint8_t>(lba >> 24), static_cast<uint8_t>(lba >> 16),
                  static_cast<uint8_t>(lba >> 8), static_cast<uint8_t>(lba),
                  static_cast<uint8_t>(count >> 24), static_cast<uint8_t>(count >> 16),
                  static_cast<uint8_t>(count >> 8), static_cast<uint8_t>(count) });
    }

    /* The drive has the whole read, block for block. */
    void expectData(const uint32_t lba, const int count, const int size = 2048)
    {
        ASSERT_EQ(dev->packet_status, (how == PIO) ? PHASE_DATA_IN : PHASE_DATA_IN_DMA);
        while ((how == DMA) && (dev->sector_len > 0)) { /* A sector for each transfer. */
            ide.read(ide.sc);
            ASSERT_EQ(dev->packet_status, PHASE_DATA_IN_DMA);
        }
        EXPECT_EQ(dev->buffer_pos, static_cast<uint32_t>(count * size));
        for (int i = 0; i < count; i++) {
            const uint8_t want = ((lba + i) * size / 2048) & 0xff;

            EXPECT_EQ(dev->buffer[i * size], want) << "block " << i;
            EXPECT_EQ(dev->buffer[((i + 1) * size) - 1], want) << "block " << i;
        }
        command({ 0x00 }); /* Done with it. */
    }

    void expectError(const int key, const int asc)
    {
        EXPECT_EQ(dev->packet_status, PHASE_ERROR);
        EXPECT_TRUE(dev->tf->status & ERR_STAT);
        EXPECT_EQ(dev->sense[2] & 0x0f, key);
        EXPECT_EQ(dev->sense[12], asc);
        EXPECT_EQ(dev->buffer_pos, 0u) << "data before the error";
    }

    void expectOutOfRange(const uint32_t first)
    {
        expectError(SENSE_ILLEGAL_REQUEST, ASC_LBA_OUT_OF_RANGE);
        EXPECT_EQ((dev->sense[3] << 24) | (dev->sense[4] << 16) | (dev->sense[5] << 8) | dev->sense[6],
                  static_cast<int>(first));
    }
};

TEST_F(DiscEndTest, ReadsUpToTheLastBlock)
{
    for (const Transfer t : { SCSI, PIO, DMA }) {
        SCOPED_TRACE(t);
        setUp(t);
        read10(last, 1);
        expectData(last, 1);
        read10(last - 3, 4);
        expectData(last - 3, 4);
        read12(last - 15, 16);
        expectData(last - 15, 16);
    }
}

TEST_F(DiscEndTest, ReadsAcrossTheEndFailWithoutData)
{
    for (const Transfer t : { SCSI, PIO, DMA }) {
        SCOPED_TRACE(t);
        for (const auto &[lba, count] : std::vector<std::pair<uint32_t, int>> {
                 { last - 2, 4 }, { last, 2 }, { last - 14, 16 }, { last + 1, 1 }, { last + 100, 4 } }) {
            SCOPED_TRACE(lba);
            setUp(t);
            read10(lba, count);
            expectOutOfRange(std::max(lba, last + 1));
            /* Then the guest reads what there is, block by block. */
            if (lba <= last) {
                read10(lba, 1);
                expectData(lba, 1);
            }
        }
        setUp(t);
        read12(last, 0xffffffff);
        expectOutOfRange(last + 1);
    }
}

TEST_F(DiscEndTest, SmallBlocksReachTheEndOfTheDisc)
{
    for (const Transfer t : { SCSI, PIO, DMA }) {
        SCOPED_TRACE(t);
        const uint32_t end = (last + 1) * 4;

        setUp(t);
        drv->sector_size  = 512;
        dev->sector_type  = 0x48;
        dev->sector_flags = 0x0010;
        read10(end - 4, 4);
        expectData(end - 4, 4, 512);
        read10(end - 1, 2);
        expectOutOfRange(end);
    }
}

/* Whatever the reason, a read that fails says so. */
TEST_F(DiscEndTest, FailedReadsNeverEndAsGood)
{
    for (const Transfer t : { SCSI, PIO, DMA }) {
        SCOPED_TRACE(t);
        setUp(t);
        ops.read_sector = [](const void *, uint8_t *, uint32_t) { return 0; };
        read10(100, 1);
        expectError(SENSE_ILLEGAL_REQUEST, ASC_ILLEGAL_MODE_FOR_THIS_TRACK);
        ops.read_sector = [](const void *, uint8_t *, uint32_t) { return -1; };
        read10(200, 1);
        EXPECT_EQ(dev->packet_status, PHASE_ERROR);
        EXPECT_NE(dev->sense[2] & 0x0f, SENSE_NONE);
    }
}

TEST_F(MediaTest, NecScsiInquiryVersion)
{
    const uint8_t cdb[12] = { 0x12, 0, 0, 0, 36 };
    const struct {
        const char *drive;
        int         version;
    } cases[] = {
        /* SCSI-1, 0 according to the -75 and -77 manuals. */
        { "nec_25", 0 },
        { "nec_75", 0 },
        { "nec_77", 0 },
        /* SCSI-2. */
        { "nec_38", 2 },
        { "nec_211", 2 },
        { "nec_464", 2 },
        { "nec_900", 2 },
    };

    for (const auto &c : cases) {
        SCOPED_TRACE(c.drive);
        attach(c.drive);
        scsi_devices[0][0].buffer_length = -1;
        scsi_devices[0][0].command(reinterpret_cast<scsi_common_t *>(dev), cdb);
        ASSERT_EQ(dev->packet_status, PHASE_DATA_IN_DMA);
        EXPECT_EQ(dev->buffer[2], c.version);
    }
}

/* Sets up the raw TOC of the disc below: { session, point, start frame }. */
struct TocEntry {
    int      session;
    int      point;
    uint32_t frame;
};

std::vector<TocEntry> raw_toc;

void
discRawToc(const void *, int *num, uint8_t *rti)
{
    raw_track_info_t *out = reinterpret_cast<raw_track_info_t *>(rti);

    *num = static_cast<int>(raw_toc.size());
    for (const auto &e : raw_toc) {
        out->session = e.session;
        out->adr_ctl = 0x14;
        out->point   = e.point;
        out->pm      = e.frame / 4500;
        out->ps      = (e.frame / 75) % 60;
        out->pf      = e.frame % 75;
        out++;
    }
}

TEST_F(MediaTest, NecReadTocReportsTheLastSession)
{
    const uint8_t cdb[12] = { 0xde, 0x03, 0xb0 };
    const struct {
        const char            *what;
        std::vector<TocEntry>  toc;
        std::array<uint8_t, 4> reply; /* Bytes 14 to 17. */
    } cases[] = {
        { "one session",
          { { 1, 0xa0, 0 }, { 1, 0xa1, 0 }, { 1, 0xa2, 9150 }, { 1, 1, 150 }, { 1, 2, 4650 } },
          { 0x00, 0x00, 0x00, 0x00 } },
        /* Track 3 at LBA 108439, 24:05:64. */
        { "two sessions",
          { { 1, 0xa0, 0 }, { 1, 0xa1, 0 }, { 1, 0xa2, 97189 }, { 1, 1, 150 }, { 1, 2, 4650 },
            { 2, 0xa0, 0 }, { 2, 0xa1, 0 }, { 2, 0xa2, 162196 }, { 2, 3, 108589 }, { 2, 4, 150000 } },
          { 0xb0, 0x24, 0x05, 0x64 } },
        { "three sessions",
          { { 1, 0xa2, 9150 }, { 1, 1, 150 }, { 2, 0xa2, 30000 }, { 2, 2, 20550 },
            { 3, 0xa2, 60000 }, { 3, 3, 150 + 45074 } },
          { 0xb0, 0x10, 0x00, 0x74 } },
    };

    for (const auto &c : cases) {
        SCOPED_TRACE(c.what);
        attach("nec_900");
        drv->is_nec = 1;
        insert(kCd);
        ops.get_raw_track_info = discRawToc;
        raw_toc                = c.toc;

        /* Stale data must not get into the reply. */
        free(dev->buffer);
        dev->buffer    = static_cast<uint8_t *>(std::malloc(2048));
        dev->buffer_sz = 2048;
        std::memset(dev->buffer, 0xff, 2048);

        for (int i = 0; i < 2; i++) {
            scsi_devices[0][0].buffer_length = -1;
            scsi_devices[0][0].command(reinterpret_cast<scsi_common_t *>(dev), cdb);
            if (dev->packet_status != PHASE_ERROR)
                break;
        }
        ASSERT_EQ(dev->packet_status, PHASE_DATA_IN_DMA);
        EXPECT_EQ(scsi_devices[0][0].buffer_length, 22);
        for (int i = 0; i < 4; i++)
            EXPECT_EQ(dev->buffer[14 + i], c.reply[i]) << "byte " << (14 + i);
        for (int i = 3; i < 14; i++)
            EXPECT_EQ(dev->buffer[i], 0) << "byte " << i;
    }
}

TEST_F(MediaTest, ProfilesFollowTheTable)
{
    const struct {
        const char      *drive;
        std::vector<int> profiles;
    } cases[] = {
        { "86cd", { 0x08 } },
        { "86cdr", { 0x08, 0x09 } },
        { "86cdrw", { 0x08, 0x09, 0x0a } },
        { "86dvd", { 0x08, 0x10 } },
        { "86combo", { 0x08, 0x09, 0x0a, 0x10 } },
        { "86dvdram", { 0x08, 0x09, 0x0a, 0x10, 0x12 } },
        { "86hddvd", { 0x08, 0x10, 0x50 } },
        { "86bd", { 0x08, 0x10, 0x40 } },
        { "86ultra", { 0x08, 0x09, 0x0a, 0x10, 0x12, 0x50, 0x40 } },
        { "86pd", { 0x08 } },
        { "matshita_lf1000", { 0x08 } },
        { "hldtst_h10n", { 0x08, 0x10, 0x12, 0x40 } },
    };

    for (const auto &c : cases) {
        attach(c.drive);
        EXPECT_EQ(profiles(), c.profiles) << c.drive;
    }
}

TEST_F(MediaTest, HdReadFeaturesFollowTheTable)
{
    attach("86bd");
    EXPECT_TRUE(hasFeature(0x40));
    EXPECT_FALSE(hasFeature(0x50));
    attach("86hddvd");
    EXPECT_FALSE(hasFeature(0x40));
    EXPECT_TRUE(hasFeature(0x50));
    attach("86ultra");
    EXPECT_TRUE(hasFeature(0x40));
    EXPECT_TRUE(hasFeature(0x50));
    attach("86dvd");
    EXPECT_FALSE(hasFeature(0x40));
    EXPECT_FALSE(hasFeature(0x50));
}

TEST_F(MediaTest, DiscTypeComesFromTheBackendAndTheRecorder)
{
    const struct {
        const Disc *disc;
        int         media;
    } cases[] = {
        { &kCd, CDROM_MEDIA_CD_ROM },   { &kCdR, CDROM_MEDIA_CD_R },       { &kCdRw, CDROM_MEDIA_CD_RW },
        { &kMdsCdR, CDROM_MEDIA_CD_R }, { &kDvd, CDROM_MEDIA_DVD_ROM },    { &kDvdRam, CDROM_MEDIA_DVD_RAM },
        { &kHdDvd, CDROM_MEDIA_HDDVD_ROM }, { &kBd, CDROM_MEDIA_BD_ROM },
    };

    attach("86ultra");
    for (const auto &c : cases) {
        insert(*c.disc);
        EXPECT_EQ(drv->media_type, c.media);
        EXPECT_FALSE(rejected());
    }
}

TEST_F(MediaTest, ReadSubchannelAudioStatus)
{
    const struct {
        uint8_t status;
        uint8_t standard;
        uint8_t chinon;
    } cases[] = {
        { CD_STATUS_EMPTY,             0x13, 0x00 },
        { CD_STATUS_DATA_ONLY,         0x15, 0x00 },
        { CD_STATUS_DVD,               0x15, 0x00 },
        { CD_STATUS_HDDVD,             0x15, 0x00 },
        { CD_STATUS_BLURAY,            0x15, 0x00 },
        { CD_STATUS_PAUSED,            0x12, 0x15 },
        { CD_STATUS_PLAYING,           0x11, 0x11 },
        { CD_STATUS_STOPPED,           0x13, 0x00 },
        { CD_STATUS_PLAYING_COMPLETED, 0x13, 0x00 },
        { CD_STATUS_HOLD,              0x12, 0x15 },
        { CD_STATUS_DVD_REJECTED,      0x15, 0x00 },
        { CD_STATUS_HDDVD_REJECTED,    0x15, 0x00 },
        { CD_STATUS_BLURAY_REJECTED,   0x15, 0x00 },
    };

    for (const auto &c : cases) {
        for (const int flags : { 0, CD_STATUS_TRANSITION | CD_STATUS_MEDIUM_CHANGED }) {
            SCOPED_TRACE(c.status | flags);
            drv->cd_status = c.status | flags;
            drv->is_chinon = 0;
            EXPECT_EQ(cdrom_get_current_status(drv), c.standard);
            drv->is_chinon = 1;
            EXPECT_EQ(cdrom_get_current_status(drv), c.chinon);
        }
    }
}

TEST_F(MediaTest, DrivesRejectDiscTypesTheyDoNotRead)
{
    const struct {
        const char *drive;
        const Disc *disc;
        bool        rejected;
    } cases[] = {
        { "86cd", &kDvd, true },           { "86dvd", &kDvd, false },
        { "86dvd", &kHdDvd, true },        { "86hddvd", &kHdDvd, false },
        { "86hddvd", &kBd, true },         { "86bd", &kBd, false },
        { "86bd", &kHdDvd, true },         { "86ultra", &kHdDvd, false },
        { "86ultra", &kBd, false },        { "86dvd", &kDvdRam, false },
        { "asus_e616", &kDvdRam, true },   { "hitachi_7500", &kDvdRam, false },
        { "86cdr", &kCdRw, false },        { "86dvd", &kBigDvd, true },
        { "86ultra", &kBigBd, false },     { "86hddvd", &kBigDvd, false },
    };

    for (const auto &c : cases) {
        attach(c.drive);
        insert(*c.disc);
        EXPECT_EQ(rejected(), c.rejected) << c.drive << " disc " << c.disc->is_dvd;

        attach(c.drive, 0);
        insert(*c.disc);
        EXPECT_FALSE(rejected()) << c.drive << " disc " << c.disc->is_dvd << " unrestricted";
    }
}

TEST_F(MediaTest, CurrentProfileFallsBackToThePressedOne)
{
    const struct {
        const char *drive;
        const Disc *disc;
        int         profile;
    } cases[] = {
        { "86cd", &kCdRw, 0x08 },   { "86cdr", &kCdR, 0x09 },     { "86cdr", &kCdRw, 0x08 },
        { "86cdrw", &kCdRw, 0x0a }, { "86cdrw", &kMdsCdR, 0x09 }, { "86dvd", &kDvdRam, 0x10 },
        { "86dvdram", &kDvdRam, 0x12 }, { "86ultra", &kHdDvd, 0x50 }, { "86ultra", &kBd, 0x40 },
    };

    for (const auto &c : cases) {
        attach(c.drive);
        insert(*c.disc);
        EXPECT_EQ(currentProfile(), c.profile) << c.drive << " disc " << c.disc->is_dvd;
    }
}

TEST_F(MediaTest, ReadSpeedFollowsTheDisc)
{
    attach("yamaha_crw4416s");
    insert(kCd);
    EXPECT_EQ(cdrom_get_active_speed(drv), 16);
    insert(kCdR);
    EXPECT_EQ(cdrom_get_active_speed(drv), 16);
    insert(kCdRw);
    EXPECT_EQ(cdrom_get_active_speed(drv), 6);
    drv->cur_speed = 4;
    EXPECT_EQ(cdrom_get_active_speed(drv), 4);

    attach("hitachi_7500");
    insert(kDvd);
    EXPECT_EQ(cdrom_get_active_speed(drv), 12);
    insert(kDvdRam);
    EXPECT_EQ(cdrom_get_active_speed(drv), 2);

    attach("86dvd");
    insert(kDvd);
    EXPECT_EQ(cdrom_get_active_speed(drv), 6);
    insert(kDvdRam);
    EXPECT_EQ(cdrom_get_active_speed(drv), 6);

    attach("86ultra");
    insert(kHdDvd);
    EXPECT_EQ(cdrom_get_active_speed(drv), 2);

    /* Taken anyway, an HD DVD goes at the drive's Blu-ray speed. */
    attach("plextor_b900a", 0);
    insert(kHdDvd);
    EXPECT_EQ(cdrom_get_active_speed(drv), 2);

    /* A DVD-RAM taken anyway goes at the DVD speed. */
    attach("asus_e616", 0);
    insert(kDvdRam);
    EXPECT_EQ(cdrom_get_active_speed(drv), 16);
}

TEST_F(MediaTest, WriteSpeedFollowsTheDisc)
{
    attach("hldtst_4160");
    drv->cur_write_speed = 40;
    insert(kCdR);
    EXPECT_EQ(cdrom_get_active_write_speed(drv), 40);
    insert(kCdRw);
    EXPECT_EQ(cdrom_get_active_write_speed(drv), 24);
    drv->cur_write_speed = 16;
    EXPECT_EQ(cdrom_get_active_write_speed(drv), 16);
    insert(kDvdRam);
    EXPECT_EQ(cdrom_get_active_write_speed(drv), 5);

    /* DVD-RAM writing stays at 5x at most. */
    attach("hldtst_h42l");
    insert(kDvdRam);
    EXPECT_EQ(cdrom_get_active_write_speed(drv), 5);

    attach("86dvdram");
    drv->dvd_speed = 3;
    insert(kDvdRam);
    EXPECT_EQ(cdrom_get_active_write_speed(drv), 3);

    attach("86cdrw");
    drv->cur_write_speed = 52;
    insert(kCdRw);
    EXPECT_EQ(cdrom_get_active_write_speed(drv), 52);
}

/* A guest may ask for the 4-byte header alone; the whole structure is still built. */
TEST_F(MediaTest, ReadDvdStructureWithShortAllocation)
{
    attach("86dvd");
    insert(kDvd);

    const uint8_t cdb[12] = { 0xad, 0, 0, 0, 0, 0, 0, 0x00, 0x00, 0x04, 0, 0 };

    /* The second try is past the UNIT ATTENTION of the new disc. */
    for (int i = 0; i < 2; i++) {
        scsi_devices[0][0].buffer_length = -1;
        scsi_devices[0][0].command(reinterpret_cast<scsi_common_t *>(dev), cdb);
        if (dev->packet_status != PHASE_ERROR)
            break;
    }
    ASSERT_NE(dev->packet_status, PHASE_ERROR);
    ASSERT_NE(dev->buffer, nullptr);
    EXPECT_GE(dev->buffer_sz, 2048u + 4u);
    EXPECT_EQ((dev->buffer[0] << 8) | dev->buffer[1], 2048 + 2);
    EXPECT_EQ(dev->buffer[4], 0x01); /* DVD-ROM, part version 1. */
}

TEST_F(MediaTest, ReadTocLengthIgnoresAllocationLength)
{
    struct {
        uint8_t format;
        uint8_t start;
        int     size;
    } static const cases[] = {
        { CD_TOC_NORMAL,  0,    4 + (3 * 8)  },
        { CD_TOC_NORMAL,  2,    4 + (2 * 8)  },
        { CD_TOC_NORMAL,  0xaa, 4 + 8        },
        { CD_TOC_SESSION, 0,    4 + 8        },
        { CD_TOC_RAW,     1,    4 + (5 * 11) }
    };

    for (const int bus : { CDROM_BUS_SCSI, CDROM_BUS_ATAPI }) {
        for (const auto &c : cases) {
            for (const int len : { 4, 7, 12, 65535 }) {
                SCOPED_TRACE(std::to_string(bus) + " " + std::to_string(c.format) + " " +
                             std::to_string(c.start) + " " + std::to_string(len));
                ide_t         ide{};
                ide_tf_t      tf{};
                const uint8_t cdb[12] = { 0x43, 0, c.format, 0, 0, 0, c.start, static_cast<uint8_t>(len >> 8), static_cast<uint8_t>(len) };

                ide.tf        = &tf;
                ide_drives[0] = &ide;
                attach("86cd", 1, bus);
                insert(kCd);
                ops.get_raw_track_info = [](const void *, int *num, uint8_t *rti) {
                    static const raw_track_info_t tracks[] = {
                        { 1, 0x14, 0, 0xa0, 0, 0, 0, 0, 1,  0, 0 },
                        { 1, 0x14, 0, 0xa1, 0, 0, 0, 0, 2,  0, 0 },
                        { 1, 0x14, 0, 0xa2, 0, 0, 0, 0, 40, 0, 0 },
                        { 1, 0x14, 0, 1,    0, 0, 0, 0, 0,  2, 0 },
                        { 1, 0x14, 0, 2,    0, 0, 0, 0, 20, 0, 0 }
                    };

                    *num = 5;
                    std::memcpy(rti, tracks, sizeof(tracks));
                };

                /* The second try is past UNIT ATTENTION. */
                for (int i = 0; i < 2; i++) {
                    tf.request_length = 65534;
                    if (bus == CDROM_BUS_ATAPI)
                        ide.packet_command(ide.sc, cdb);
                    else {
                        scsi_devices[0][0].buffer_length = -1;
                        scsi_devices[0][0].command(reinterpret_cast<scsi_common_t *>(dev), cdb);
                    }
                    if (dev->packet_status != PHASE_ERROR)
                        break;
                }
                ide_drives[0] = nullptr;

                ASSERT_EQ(dev->packet_status, (bus == CDROM_BUS_SCSI) ? PHASE_DATA_IN_DMA : PHASE_DATA_IN);
                EXPECT_EQ((bus == CDROM_BUS_SCSI) ? scsi_devices[0][0].buffer_length : dev->packet_len, std::min(len, c.size));
                EXPECT_EQ((dev->buffer[0] << 8) | dev->buffer[1], c.size - 2);
            }
        }
    }
}
} // namespace

/* What the CD-ROM and SCSI code needs from the rest of the emulator. */
extern "C" {
uint64_t      TIMER_USEC = 1;
uint64_t      tsc        = 0;
ide_t        *ide_drives[IDE_NUM];
scsi_device_t scsi_devices[SCSI_BUS_MAX][SCSI_ID_MAX];

static char nvr_name[1024];

char *
nvr_path(char *str)
{
    /* Nowhere, so that no saved mode pages are read. */
    std::snprintf(nvr_name, sizeof(nvr_name), "86box-no-such-dir/%s", str);
    return nvr_name;
}

void ide_atapi_attach(ide_t *) {}
double ide_atapi_get_period(uint8_t) { return 1.0; }
ide_t *ide_get_drive(int channel) { return ide_drives[channel]; }
int ide_lpt_channel(int) { return 0; }
void ide_padstr(char *, const char *, int) {}
void ide_padstr8(uint8_t *, int, const char *) {}
void ide_set_callback(ide_t *, double) {}
void *image_open(void *, const char *) { return nullptr; }
void *wimage_open(void *, const char *, int) { return nullptr; }
void log_close(void *) {}
void log_fatal(void *, const char *, ...) { std::abort(); }
void *log_open(const char *) { return nullptr; }
FILE *plat_fopen(const char *path, const char *mode) { return std::fopen(path, mode); }
FILE *plat_fopen64(const char *path, const char *mode) { return std::fopen(path, mode); }
char *path_get_extension(char *s) { char *dot = std::strrchr(s, '.'); return (dot != nullptr) ? (dot + 1) : (s + std::strlen(s)); }
void ui_sb_update_icon(int, int) {}
void ui_sb_update_icon_write(int, int) {}
}
