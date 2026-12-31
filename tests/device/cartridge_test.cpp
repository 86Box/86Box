#include <gtest/gtest.h>

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

extern "C" {
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/cartridge.h>
#include <86box/hdd.h>
#include <86box/mem.h>
#include <86box/ui.h>
#include <86box/plat.h>
#include <86box/media.h>
#include <86box/runctl.h>
}

extern "C" int machine_is_mindset_stub;

namespace {

// Only external cartridge mappings participate: no RAM, BIOS, paging, or CPU
// execution. Keep registration order and enable/set_addr semantics from mem.c;
// reads use the loader's real callback and instruction fetches its exec buffer.
std::vector<mem_mapping_t *> mappings;

mem_mapping_t *
mapping_at(uint32_t address)
{
    for (auto it = mappings.rbegin(); it != mappings.rend(); ++it) {
        auto *mapping = *it;
        if (mapping->enable && address >= mapping->base && address - mapping->base < mapping->size)
            return mapping;
    }
    return nullptr;
}

uint8_t
read_byte(uint32_t address)
{
    const auto *mapping = mapping_at(address);
    return mapping && mapping->read_b ? mapping->read_b(address, mapping->priv) : 0xff;
}

uint8_t
fetch_byte(uint32_t address)
{
    const auto *mapping = mapping_at(address);
    return mapping && mapping->exec ? mapping->exec[address - mapping->base] : 0xff;
}

std::vector<uint8_t>
payload(size_t size, uint8_t seed)
{
    std::vector<uint8_t> bytes(size);
    for (size_t i = 0; i < size; ++i)
        bytes[i] = static_cast<uint8_t>((seed + i * 37 + (i >> 8)) % 251);
    return bytes;
}

std::vector<uint8_t>
jrc_image(uint16_t segment, const std::vector<uint8_t> &bytes)
{
    std::vector<uint8_t> image(512, 0xa5);
    image[0x1ce] = static_cast<uint8_t>(segment);
    image[0x1cf] = static_cast<uint8_t>(segment >> 8);
    image.insert(image.end(), bytes.begin(), bytes.end());
    return image;
}

void
expect_rom(uint32_t base, const std::vector<uint8_t> &bytes)
{
    for (size_t i = 0; i < bytes.size(); ++i) {
        const auto address = base + static_cast<uint32_t>(i);
        ASSERT_EQ(read_byte(address), bytes[i]) << "Read address " << address;
        ASSERT_EQ(fetch_byte(address), bytes[i]) << "Fetch address " << address;
    }
}

void
expect_open_bus(uint32_t address)
{
    EXPECT_EQ(read_byte(address), 0xff) << "Read address " << address;
    EXPECT_EQ(fetch_byte(address), 0xff) << "Fetch address " << address;
}

std::vector<uint8_t>
cart_image(size_t size, size_t check_size, uint8_t seed)
{
    auto bytes = payload(size, seed);

    bytes[0] = 0x41;
    bytes[1] = 0x44;
    bytes[2] = 0x15;
    bytes[3] = 0x00;
    bytes[4] = (check_size == 0x4000) ? 0x04 : 0x20;
    bytes[5] = 0x00;
    bytes[6] = 0x00;
    bytes[7] = 0x00;
    bytes[check_size - 2] = 0x00;
    bytes[check_size - 1] = 0x00;

    uint32_t sum = 0;
    for (size_t i = 0; i < check_size; i += 2)
        sum += static_cast<uint32_t>(bytes[i]) | (static_cast<uint32_t>(bytes[i + 1]) << 8);
    const uint16_t fix = static_cast<uint16_t>(0u - (sum & 0xffff));
    bytes[check_size - 2] = static_cast<uint8_t>(fix & 0xff);
    bytes[check_size - 1] = static_cast<uint8_t>(fix >> 8);
    return bytes;
}

std::vector<uint8_t>
cart_image_version(size_t size, size_t check_size, uint8_t seed, const char *version)
{
    auto       bytes = cart_image(size, check_size, seed);
    const auto length = std::strlen(version);

    std::memcpy(bytes.data() + 0x100, version, length);
    bytes[check_size - 2] = 0x00;
    bytes[check_size - 1] = 0x00;

    uint32_t sum = 0;
    for (size_t i = 0; i < check_size; i += 2)
        sum += static_cast<uint32_t>(bytes[i]) | (static_cast<uint32_t>(bytes[i + 1]) << 8);
    const uint16_t fix = static_cast<uint16_t>(0u - (sum & 0xffff));
    bytes[check_size - 2] = static_cast<uint8_t>(fix & 0xff);
    bytes[check_size - 1] = static_cast<uint8_t>(fix >> 8);
    return bytes;
}

void
split_even_odd(const std::vector<uint8_t> &image, size_t offset, size_t length,
               std::vector<uint8_t> &even, std::vector<uint8_t> &odd)
{
    const size_t half = length / 2;
    even.resize(half);
    odd.resize(half);
    for (size_t i = 0; i < half; i++) {
        even[i] = image[offset + (i * 2)];
        odd[i]  = image[offset + (i * 2) + 1];
    }
}

class CartridgeTest : public ::testing::Test {
protected:
    std::filesystem::path directory;

    void SetUp() override
    {
        // Atomic directory creation isolates concurrent test processes while
        // filenames and image contents remain deterministic.
        std::error_code error;
        const auto      root = std::filesystem::temp_directory_path(error);
        ASSERT_FALSE(error) << error.message();
        for (unsigned i = 0; i < 1024; ++i) {
            const auto candidate = root / ("86box-cartridge-test-" + std::to_string(i));
            if (std::filesystem::create_directory(candidate, error)) {
                directory = candidate;
                break;
            }
            ASSERT_TRUE(!error || error == std::errc::file_exists) << error.message();
        }
        ASSERT_FALSE(directory.empty()) << "No available cartridge test directory";
        cart_fns[0][0] = cart_fns[1][0] = 0;
        memset(cart_fns[1], 0, sizeof(cart_fns[1]));
        memset(cart_fns[0], 0, sizeof(cart_fns[0]));
        mappings.clear(); // A machine hard reset discards mappings before cart_reset.
        std::memset(hdd, 0, sizeof(hdd));
        machine_is_mindset_stub = 0;
        cart_reset();
    }

    void TearDown() override
    {
        cart_close(1);
        cart_close(0);
        mappings.clear();
        std::memset(hdd, 0, sizeof(hdd));
        machine_is_mindset_stub = 0;
        if (!directory.empty()) {
            std::error_code error;
            std::filesystem::remove_all(directory, error);
            EXPECT_FALSE(error) << error.message();
        }
    }

    void use_mindset()
    {
        cart_close(1);
        cart_close(0);
        mappings.clear();
        machine_is_mindset_stub = 1;
        cart_reset();
    }

    void write_image(const char *name, const std::vector<uint8_t> &bytes)
    {
        std::ofstream file(directory / name, std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(file.is_open());
        file.write(reinterpret_cast<const char *>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
        file.close();
        ASSERT_TRUE(file.good()) << "Could not write " << name;
    }

    void load(int slot, const char *name)
    {
        auto filename = (directory / name).string();
        cart_load(slot, filename.data());
    }
};

TEST_F(CartridgeTest, RawSlotsRelocateWhenReplacedWith32KiBImages)
{
    const auto small = payload(0x2000, 17);
    const auto large = payload(0x8000, 93);
    ASSERT_NO_FATAL_FAILURE(write_image("small.bin", small));
    ASSERT_NO_FATAL_FAILURE(write_image("large.bin", large));
    load(0, "small.bin");
    load(1, "small.bin");
    ASSERT_NO_FATAL_FAILURE(expect_rom(0xd0000, small));
    ASSERT_NO_FATAL_FAILURE(expect_rom(0xe0000, small));
    expect_open_bus(0xcffff);
    expect_open_bus(0xd2000);
    expect_open_bus(0xdffff);
    expect_open_bus(0xe2000);

    load(0, "large.bin");
    load(1, "large.bin");
    ASSERT_NO_FATAL_FAILURE(expect_rom(0xd8000, large));
    ASSERT_NO_FATAL_FAILURE(expect_rom(0xe8000, large));
    expect_open_bus(0xd0000);
    expect_open_bus(0xd7fff);
    expect_open_bus(0xe0000);
    expect_open_bus(0xe7fff);
    expect_open_bus(0xf0000);
}

TEST_F(CartridgeTest, JrcUsesLittleEndianSegmentAndExcludesHeader)
{
    const auto bytes = payload(0x1000, 29);
    ASSERT_NO_FATAL_FAILURE(write_image("header.jrc", jrc_image(0xc100, bytes)));
    load(0, "header.jrc");
    ASSERT_NO_FATAL_FAILURE(expect_rom(0xc1000, bytes));
    expect_open_bus(0xc0fff);
    expect_open_bus(0xc2000);
    expect_open_bus(0xd0000);
}

TEST_F(CartridgeTest, MissingFileReplacementRemovesOldRom)
{
    const auto bytes = payload(0x2000, 41);
    ASSERT_NO_FATAL_FAILURE(write_image("original.bin", bytes));
    load(0, "original.bin");
    ASSERT_NO_FATAL_FAILURE(expect_rom(0xd0000, bytes));

    // Deliberately do not cart_close first: failed direct API replacement must
    // eject the previous image rather than leave an invisible cartridge active.
    load(0, "missing.bin");
    EXPECT_EQ(cart_fns[0][0], '\0');
    expect_open_bus(0xd0000);
    expect_open_bus(0xd1fff);
}

TEST_F(CartridgeTest, MisalignedPayloadIsRejectedWithoutDisturbingOtherSlot)
{
    const auto first     = payload(0x2000, 53);
    auto       malformed = jrc_image(0xc100, payload(0x1000, 67));
    malformed.push_back(0x42);
    ASSERT_NO_FATAL_FAILURE(write_image("first.bin", first));
    ASSERT_NO_FATAL_FAILURE(write_image("misaligned.jrc", malformed));
    load(0, "first.bin");
    load(1, "misaligned.jrc");
    EXPECT_EQ(cart_fns[1][0], '\0');
    expect_open_bus(0xc1000);
    expect_open_bus(0xc2000);
    ASSERT_NO_FATAL_FAILURE(expect_rom(0xd0000, first));
}

TEST_F(CartridgeTest, Exact20BitEndIsAcceptedButOverflowingReplacementIsRejected)
{
    const auto bytes = payload(0x1000, 79);
    ASSERT_NO_FATAL_FAILURE(write_image("last-page.jrc", jrc_image(0xff00, bytes)));
    ASSERT_NO_FATAL_FAILURE(write_image("overflow.jrc", jrc_image(0xff01, bytes)));
    load(0, "last-page.jrc");
    ASSERT_NO_FATAL_FAILURE(expect_rom(0xff000, bytes));
    expect_open_bus(0xfefff);
    expect_open_bus(0x100000);

    load(0, "overflow.jrc");
    EXPECT_EQ(cart_fns[0][0], '\0');
    expect_open_bus(0xff000);
    expect_open_bus(0xff010);
    expect_open_bus(0xfffff);
    expect_open_bus(0x100000);
}

TEST_F(CartridgeTest, RawPayloadCannotExtendPast20BitAddressSpace)
{
    ASSERT_NO_FATAL_FAILURE(write_image("oversized.bin", payload(0x40000, 101)));
    load(0, "oversized.bin");
    EXPECT_EQ(cart_fns[0][0], '\0');
    expect_open_bus(0xd0000);
    expect_open_bus(0xfffff);
    expect_open_bus(0x100000);
}

TEST_F(CartridgeTest, OverlappingSecondCartridgeIsRejectedButAdjacentOneIsAccepted)
{
    const auto first    = payload(0x2000, 113);
    const auto adjacent = payload(0x1000, 127);
    ASSERT_NO_FATAL_FAILURE(write_image("first.bin", first));
    ASSERT_NO_FATAL_FAILURE(write_image("overlap.jrc", jrc_image(0xcf00, payload(0x3000, 139))));
    ASSERT_NO_FATAL_FAILURE(write_image("adjacent.jrc", jrc_image(0xd200, adjacent)));
    load(0, "first.bin");
    load(1, "overlap.jrc");
    EXPECT_EQ(cart_fns[1][0], '\0');
    expect_open_bus(0xcf000);
    ASSERT_NO_FATAL_FAILURE(expect_rom(0xd0000, first));

    load(1, "adjacent.jrc");
    ASSERT_NO_FATAL_FAILURE(expect_rom(0xd0000, first));
    ASSERT_NO_FATAL_FAILURE(expect_rom(0xd2000, adjacent));
    expect_open_bus(0xd3000);
    cart_close(1);
    expect_open_bus(0xd2000);
    ASSERT_NO_FATAL_FAILURE(expect_rom(0xd0000, first));
}

TEST_F(CartridgeTest, HardResetReloadsBothSlotsAfterMappingsAreDiscarded)
{
    const auto first  = payload(0x2000, 151);
    const auto second = payload(0x8000, 163);
    ASSERT_NO_FATAL_FAILURE(write_image("first.bin", first));
    ASSERT_NO_FATAL_FAILURE(write_image("second.bin", second));
    load(0, "first.bin");
    load(1, "second.bin");
    mappings.clear();
    cart_reset();
    ASSERT_NO_FATAL_FAILURE(expect_rom(0xd0000, first));
    ASSERT_NO_FATAL_FAILURE(expect_rom(0xe8000, second));
    cart_close(0);
    expect_open_bus(0xd0000);
    ASSERT_NO_FATAL_FAILURE(expect_rom(0xe8000, second));
}

TEST_F(CartridgeTest, MindsetHardDiskRomInterleavesLooseHiLo)
{
    use_mindset();
    const auto image = cart_image(0x4000, 0x4000, 17);
    std::vector<uint8_t> lo, hi;
    split_even_odd(image, 0, 0x4000, lo, hi);
    ASSERT_NO_FATAL_FAILURE(write_image("LO.bin", lo));
    ASSERT_NO_FATAL_FAILURE(write_image("HI.bin", hi));

    load(0, "HI.bin");
    ASSERT_NO_FATAL_FAILURE(expect_rom(0x80000, image));
    expect_open_bus(0x84000);

    cart_close(0);
    load(0, "LO.bin");
    ASSERT_NO_FATAL_FAILURE(expect_rom(0x80000, image));
}

TEST_F(CartridgeTest, MindsetVideoTitlerRequiresFullRomSet)
{
    use_mindset();
    const auto image = cart_image(0x20000, 0x10000, 29);
    std::vector<uint8_t> rom1, rom3, rom2, rom4;
    split_even_odd(image, 0x00000, 0x10000, rom2, rom4);
    split_even_odd(image, 0x10000, 0x10000, rom1, rom3);
    ASSERT_NO_FATAL_FAILURE(write_image("rom1_27256.bin", rom1));
    ASSERT_NO_FATAL_FAILURE(write_image("rom2_27256.bin", rom2));
    ASSERT_NO_FATAL_FAILURE(write_image("rom3_27256.bin", rom3));
    ASSERT_NO_FATAL_FAILURE(write_image("rom4_27256.bin", rom4));

    load(1, "rom1_27256.bin");
    ASSERT_NO_FATAL_FAILURE(expect_rom(0xc0000, image));

    cart_close(1);
    ASSERT_TRUE(std::filesystem::remove(directory / "rom4_27256.bin"));
    load(1, "rom1_27256.bin");
    EXPECT_EQ(cart_fns[1][0], '\0');
    expect_open_bus(0xc0000);
}

TEST_F(CartridgeTest, MindsetGenericCompleteImagesLoadInBothSlots)
{
    use_mindset();
    const auto hd = cart_image(0x4000, 0x4000, 41);
    const auto vt = cart_image(0x20000, 0x10000, 43);
    ASSERT_NO_FATAL_FAILURE(write_image("hd16.bin", hd));
    ASSERT_NO_FATAL_FAILURE(write_image("vt128.bin", vt));

    load(1, "hd16.bin");
    ASSERT_NO_FATAL_FAILURE(expect_rom(0xc0000, hd));
    expect_open_bus(0xc4000);

    cart_close(1);
    load(0, "vt128.bin");
    ASSERT_NO_FATAL_FAILURE(expect_rom(0x80000, vt));
    expect_open_bus(0xa0000);
}

TEST_F(CartridgeTest, MindsetSplitWhitelistsStayInTheirSlots)
{
    use_mindset();
    const auto hd = cart_image(0x4000, 0x4000, 47);
    std::vector<uint8_t> lo, hi;
    split_even_odd(hd, 0, 0x4000, lo, hi);
    ASSERT_NO_FATAL_FAILURE(write_image("LO.bin", lo));
    ASSERT_NO_FATAL_FAILURE(write_image("HI.bin", hi));

    load(1, "HI.bin");
    EXPECT_EQ(cart_fns[1][0], '\0');
    expect_open_bus(0xc0000);

    const auto vt = cart_image(0x20000, 0x10000, 59);
    std::vector<uint8_t> rom1, rom3, rom2, rom4;
    split_even_odd(vt, 0x00000, 0x10000, rom2, rom4);
    split_even_odd(vt, 0x10000, 0x10000, rom1, rom3);
    ASSERT_NO_FATAL_FAILURE(write_image("rom1_27256.bin", rom1));
    ASSERT_NO_FATAL_FAILURE(write_image("rom2_27256.bin", rom2));
    ASSERT_NO_FATAL_FAILURE(write_image("rom3_27256.bin", rom3));
    ASSERT_NO_FATAL_FAILURE(write_image("rom4_27256.bin", rom4));

    load(0, "rom1_27256.bin");
    EXPECT_EQ(cart_fns[0][0], '\0');
    expect_open_bus(0x80000);
}

TEST_F(CartridgeTest, MindsetAccepts64KCompleteImagesInBothSlots)
{
    use_mindset();
    const auto image = cart_image(0x10000, 0x10000, 53);
    ASSERT_NO_FATAL_FAILURE(write_image("rom64.bin", image));

    load(0, "rom64.bin");
    ASSERT_NO_FATAL_FAILURE(expect_rom(0x80000, image));
    expect_open_bus(0x90000);

    cart_close(0);
    load(1, "rom64.bin");
    ASSERT_NO_FATAL_FAILURE(expect_rom(0xc0000, image));
    expect_open_bus(0xd0000);
}

TEST_F(CartridgeTest, MindsetHdRomVersionRejectsUnsupportedSasiGeometry)
{
    use_mindset();
    const auto hd = cart_image_version(0x4000, 0x4000, 61, "Version 1.02");
    std::vector<uint8_t> lo, hi;
    split_even_odd(hd, 0, 0x4000, lo, hi);
    ASSERT_NO_FATAL_FAILURE(write_image("LO.bin", lo));
    ASSERT_NO_FATAL_FAILURE(write_image("HI.bin", hi));

    /* Version 1.02 provides 841/8/17, not the x1.27 306/8/17 type. */
    hdd[0].bus_type     = HDD_BUS_SASI;
    hdd[0].sasi_channel = 0;
    hdd[0].tracks       = 306;
    hdd[0].hpc          = 8;
    hdd[0].spt          = 17;
    load(0, "HI.bin");
    EXPECT_EQ(cart_fns[0][0], '\0');
    expect_open_bus(0x80000);

    /* A geometry provided by version 1.02 is accepted. */
    hdd[0].tracks = 841;
    hdd[0].hpc    = 8;
    hdd[0].spt    = 17;
    load(0, "LO.bin");
    ASSERT_NO_FATAL_FAILURE(expect_rom(0x80000, hd));
    cart_close(0);

    /* One unsupported SASI disk rejects the cartridge for the whole module. */
    hdd[0].tracks       = 612;
    hdd[0].hpc          = 4;
    hdd[0].spt          = 17;
    hdd[1].bus_type     = HDD_BUS_SASI;
    hdd[1].sasi_channel = 1;
    hdd[1].tracks       = 306;
    hdd[1].hpc          = 8;
    hdd[1].spt          = 17;
    load(0, "LO.bin");
    EXPECT_EQ(cart_fns[0][0], '\0');
    expect_open_bus(0x80000);
}

TEST_F(CartridgeTest, MindsetHdRomVersionAcceptsSupportedSasiGeometry)
{
    use_mindset();
    const auto hd = cart_image_version(0x4000, 0x4000, 67, "Version x1.27");
    std::vector<uint8_t> lo, hi;
    split_even_odd(hd, 0, 0x4000, lo, hi);
    ASSERT_NO_FATAL_FAILURE(write_image("LO.bin", lo));
    ASSERT_NO_FATAL_FAILURE(write_image("HI.bin", hi));

    hdd[0].bus_type     = HDD_BUS_SASI;
    hdd[0].sasi_channel = 0;
    hdd[0].tracks       = 306;
    hdd[0].hpc          = 8;
    hdd[0].spt          = 17;
    load(0, "HI.bin");
    ASSERT_NO_FATAL_FAILURE(expect_rom(0x80000, hd));
    cart_close(0);

    /* A disk whose geometry matches no x1.27 type is rejected. */
    hdd[0].hpc = 6;
    load(0, "LO.bin");
    EXPECT_EQ(cart_fns[0][0], '\0');
    expect_open_bus(0x80000);
}

TEST_F(CartridgeTest, MindsetHdRomUnknownVersionAndNoDiskLoad)
{
    use_mindset();
    const auto hd = cart_image(0x4000, 0x4000, 71);
    std::vector<uint8_t> lo, hi;
    split_even_odd(hd, 0, 0x4000, lo, hi);
    ASSERT_NO_FATAL_FAILURE(write_image("LO.bin", lo));
    ASSERT_NO_FATAL_FAILURE(write_image("HI.bin", hi));

    /* Without a SASI disk there is no geometry to reject. */
    load(0, "HI.bin");
    ASSERT_NO_FATAL_FAILURE(expect_rom(0x80000, hd));
    cart_close(0);

    /* An unknown ROM version has no whitelist to enforce. */
    hdd[0].bus_type     = HDD_BUS_SASI;
    hdd[0].sasi_channel = 0;
    hdd[0].tracks       = 306;
    hdd[0].hpc          = 6;
    hdd[0].spt          = 17;
    load(0, "LO.bin");
    ASSERT_NO_FATAL_FAILURE(expect_rom(0x80000, hd));
}

} // namespace

extern "C" {

int machine = 0;
hard_disk_t hdd[HDD_SLOTS];

int
machine_has_cartridge(int)
{
    return 1;
}

// These loader tests use PCjr mappings; the JX decoder has separate board tests.
int
machine_is_pcjx(int)
{
    return 0;
}

FILE *
plat_fopen(const char *path, const char *mode)
{
    return std::fopen(path, mode);
}

// CPU reset and status-bar notification have no host side effects here. Hard
// resets are exercised explicitly above, in the emulator's mem_reset order.
void
resetx86(void)
{
}
void ui_sb_update_icon_state(int, int) {}
void runctl_sync_pause(void) {}
void runctl_sync_resume(void) {}
void media_changed(media_kind_t kind, int) { EXPECT_EQ(kind, MEDIA_CARTRIDGE); }

int machine_is_mindset_stub = 0;

int
machine_is_mindset(int)
{
    return machine_is_mindset_stub;
}

int
plat_dir_list_files(const char *path, char ***names)
{
    std::error_code          error;
    std::vector<std::string> list;

    *names = nullptr;
    std::filesystem::directory_iterator it(path, error);
    if (error)
        return -1;
    for (const auto &entry : it) {
        if (!entry.is_regular_file(error)) {
            error.clear();
            continue;
        }
        list.push_back(entry.path().filename().string());
    }
    if (list.empty())
        return 0;
    *names = (char **) std::malloc(list.size() * sizeof(char *));
    if (*names == nullptr)
        return -1;
    for (size_t i = 0; i < list.size(); i++) {
        const size_t len = list[i].size() + 1;
        (*names)[i] = (char *) std::malloc(len);
        if ((*names)[i] == nullptr) {
            for (size_t j = 0; j < i; j++)
                std::free((*names)[j]);
            std::free(*names);
            *names = nullptr;
            return -1;
        }
        std::memcpy((*names)[i], list[i].c_str(), len);
    }
    return (int) list.size();
}

void
plat_dir_free_list(char **names, int count)
{
    for (int i = 0; i < count; i++)
        std::free(names[i]);
    std::free(names);
}

void(pclog_ex)(const char *format, va_list args)
{
    std::vfprintf(stderr, format, args);
}

void
fatal(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    std::vfprintf(stderr, format, args);
    va_end(args);
    std::abort();
}

void
mem_mapping_add(mem_mapping_t *mapping, uint32_t base, uint32_t size,
                uint8_t (*read_b)(uint32_t, void *),
                uint16_t (*read_w)(uint32_t, void *),
                uint32_t (*read_l)(uint32_t, void *),
                void (*write_b)(uint32_t, uint8_t, void *),
                void (*write_w)(uint32_t, uint16_t, void *),
                void (*write_l)(uint32_t, uint32_t, void *),
                uint8_t *exec, uint32_t flags, void *priv)
{
    *mapping         = {};
    mapping->enable  = size != 0;
    mapping->base    = base;
    mapping->size    = size;
    mapping->read_b  = read_b;
    mapping->read_w  = read_w;
    mapping->read_l  = read_l;
    mapping->write_b = write_b;
    mapping->write_w = write_w;
    mapping->write_l = write_l;
    mapping->exec    = exec;
    mapping->flags   = flags;
    mapping->priv    = priv;
    mappings.push_back(mapping);
}

void
mem_mapping_set_addr(mem_mapping_t *mapping, uint32_t base, uint32_t size)
{
    mapping->base   = base;
    mapping->size   = size;
    mapping->enable = 1;
}

void
mem_mapping_set_exec(mem_mapping_t *mapping, uint8_t *exec)
{
    mapping->exec = exec;
}

void
mem_mapping_set_p(mem_mapping_t *mapping, void *priv)
{
    mapping->priv = priv;
}

void
mem_mapping_disable(mem_mapping_t *mapping)
{
    mapping->enable = 0;
}

} // extern "C"
