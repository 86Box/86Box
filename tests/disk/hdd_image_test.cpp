#include <gtest/gtest.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

#ifdef _WIN32
#    include <windows.h>
#endif

extern "C" {
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/hdd.h>
#include <86box/path.h>
#include <86box/plat.h>
extern int qcow2_test_syncs;
}

namespace {

// Exercise the production image loader and real file I/O. Only platform
// services are adapted; the image sizing and writes are not mocked.
class HddImage : public ::testing::Test {
protected:
    static constexpr size_t cylinder_bytes = 4 * 17 * 512;
    std::filesystem::path directory;
    std::filesystem::path image_path;

    void SetUp() override
    {
        std::memset(hdd, 0, sizeof(hdd));
        hdd_image_init();
        std::error_code error;
        const auto root = std::filesystem::temp_directory_path(error);
        ASSERT_FALSE(error) << error.message();
        for (unsigned i = 0; i < 1024; ++i) {
            const auto candidate = root / ("86box-hdd-image-test-" + std::to_string(i));
            if (std::filesystem::create_directory(candidate, error)) {
                directory = candidate;
                break;
            }
            ASSERT_TRUE(!error || error == std::errc::file_exists) << error.message();
        }
        ASSERT_FALSE(directory.empty()) << "No available HDD image test directory";
        image_path = directory / "disk.img";
        const auto filename = image_path.string();
        ASSERT_LT(filename.size(), sizeof(hdd[0].fn));
        std::memcpy(hdd[0].fn, filename.c_str(), filename.size() + 1);
        hdd[0].spt = 17;
        hdd[0].hpc = 4;
        hdd[0].tracks = 4;
    }

    void TearDown() override
    {
        hdd_image_close(0);
        if (!directory.empty()) {
            std::error_code error;
            std::filesystem::remove_all(directory, error);
            EXPECT_FALSE(error) << error.message();
        }
    }

    static std::vector<uint8_t> pattern(size_t size)
    {
        std::vector<uint8_t> data(size);
        for (size_t i = 0; i < size; ++i)
            data[i] = static_cast<uint8_t>(1 + (i + i / 512) % 251);
        return data;
    }

    void write_image(const std::vector<uint8_t> &data)
    {
        std::ofstream file(image_path, std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(file.is_open());
        file.write(reinterpret_cast<const char *>(data.data()),
                   static_cast<std::streamsize>(data.size()));
        file.close();
        ASSERT_TRUE(file.good());
    }

    std::vector<uint8_t> read_image()
    {
        std::ifstream file(image_path, std::ios::binary);
        if (!file.is_open()) {
            ADD_FAILURE() << "Cannot reopen backing image";
            return {};
        }
        std::vector<uint8_t> data { std::istreambuf_iterator<char>(file),
                                    std::istreambuf_iterator<char>() };
        EXPECT_FALSE(file.bad());
        return data;
    }
};

TEST_F(HddImage, NewRawImageHasConfiguredCapacityAndZeroFilledContents)
{
    ASSERT_EQ(hdd_image_load(0), 1);
    EXPECT_EQ(hdd_image_get_last_sector(0), 4 * 4 * 17 - 1u);
    hdd_image_close(0);

    const auto actual = read_image();
    ASSERT_EQ(actual.size(), 4 * cylinder_bytes);
    EXPECT_TRUE(std::all_of(actual.begin(), actual.end(), [](uint8_t b) { return b == 0; }));
}

TEST_F(HddImage, DvdRamSlotAbove255DoesNotAliasFirstDisk)
{
    constexpr int slot = HDD_DVDRAM_SLOT(80);
    const auto filename = (directory / "disc.dvdram").string();
    ASSERT_LT(filename.size(), sizeof(hdd[slot].fn));
    std::memcpy(hdd[slot].fn, filename.c_str(), filename.size() + 1);
    hdd[slot].spt = 4;
    hdd[slot].hpc = 1;
    hdd[slot].tracks = 8;

    ASSERT_EQ(hdd_image_load(0), 1);
    ASSERT_EQ(hdd_image_load(slot), 1);
    EXPECT_EQ(hdd_image_get_last_sector(slot), 31u);
    auto data = pattern(2048);
    std::vector<uint8_t> buffer(data.size());
    EXPECT_EQ(hdd_image_write(slot, 0, 4, data.data()), 0);
    EXPECT_EQ(hdd_image_read(slot, 0, 4, buffer.data()), 0);
    EXPECT_EQ(buffer, data);
    hdd_image_close(slot);

    EXPECT_TRUE(hdd_image_is_loaded(0));
    EXPECT_EQ(hdd_image_get_last_sector(0), 4 * 4 * 17 - 1u);
    EXPECT_EQ(hdd_image_read(0, 0, 4, buffer.data()), 0);
    EXPECT_TRUE(std::all_of(buffer.begin(), buffer.end(), [](uint8_t b) { return b == 0; }));
}

// Every allocation mode gives the full size with a zero-filled data area
// after the header; a sparse image on Windows carries the sparse attribute.
static void
check_raw_alloc(const std::filesystem::path &path, int format, int alloc, uint64_t header)
{
    const auto                path_str = path.string();
    hdd_image_create_params_t params   = {};
    params.path                        = path_str.c_str();
    params.format                      = format;
    params.cylinders                   = 64;
    params.heads                       = 16;
    params.spt                         = 63;
    params.sector_size                 = 512;
    params.raw_alloc                   = alloc;
    ASSERT_EQ(hdd_image_create(&params), HDD_IMAGE_OK);

    const uint64_t data_size = 64ULL * 16 * 63 * 512;
    ASSERT_EQ(std::filesystem::file_size(path), header + data_size);

    std::ifstream        file(path, std::ios::binary);
    std::vector<uint8_t> data { std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
    ASSERT_EQ(data.size(), header + data_size);
    EXPECT_TRUE(std::all_of(data.begin() + static_cast<std::ptrdiff_t>(header), data.end(), [](uint8_t b) { return b == 0; }));

#ifdef _WIN32
    const DWORD attrs = GetFileAttributesA(path_str.c_str());
    ASSERT_NE(attrs, INVALID_FILE_ATTRIBUTES);
    EXPECT_EQ((attrs & FILE_ATTRIBUTE_SPARSE_FILE) != 0, alloc == HDD_IMAGE_ALLOC_SPARSE);

    /* What the file takes on disk: nothing when sparse, all of it otherwise. */
    DWORD          high      = 0;
    const DWORD    low       = GetCompressedFileSizeA(path_str.c_str(), &high);
    const uint64_t allocated = (static_cast<uint64_t>(high) << 32) | low;
    if (alloc == HDD_IMAGE_ALLOC_SPARSE)
        EXPECT_LT(allocated, 1048576u);
    else
        EXPECT_GE(allocated, header + data_size);
#endif
}

TEST_F(HddImage, CreateRawSparsePreallocatedAndZeroed)
{
    check_raw_alloc(directory / "sparse.img", IMG_FMT_RAW, HDD_IMAGE_ALLOC_SPARSE, 0);
    check_raw_alloc(directory / "zero.img", IMG_FMT_RAW, HDD_IMAGE_ALLOC_ZERO, 0);
    check_raw_alloc(directory / "prealloc.img", IMG_FMT_RAW, HDD_IMAGE_ALLOC_PREALLOC, 0);
    check_raw_alloc(directory / "prealloc.hdi", IMG_FMT_HDI, HDD_IMAGE_ALLOC_PREALLOC, 0x1000);
    check_raw_alloc(directory / "sparse.hdi", IMG_FMT_HDI, HDD_IMAGE_ALLOC_SPARSE, 0x1000);
    check_raw_alloc(directory / "sparse.hdx", IMG_FMT_HDX, HDD_IMAGE_ALLOC_SPARSE, 0x28);
}

#ifdef _WIN32
// Small images happened to stay sparse even when zeros were written: check
// a large one, which would take most of its size.
TEST_F(HddImage, LargeSparseRawTakesNoSpace)
{
    const auto                path     = directory / "large.img";
    const auto                path_str = path.string();
    hdd_image_create_params_t params   = {};
    params.path                        = path_str.c_str();
    params.format                      = IMG_FMT_RAW;
    params.cylinders                   = 2080;
    params.heads                       = 16;
    params.spt                         = 63;
    params.sector_size                 = 512;
    params.raw_alloc                   = HDD_IMAGE_ALLOC_SPARSE;
    ASSERT_EQ(hdd_image_create(&params), HDD_IMAGE_OK);
    ASSERT_EQ(std::filesystem::file_size(path), 2080ULL * 16 * 63 * 512);

    DWORD       high = 0;
    const DWORD low  = GetCompressedFileSizeA(path_str.c_str(), &high);
    EXPECT_LT((static_cast<uint64_t>(high) << 32) | low, 1048576u);
}
#endif

// A guest's cache flush is a sync point only with safe writes; otherwise
// it just hands the writes to the operating system.
TEST_F(HddImage, GuestFlushSyncsOnlyWithSafeWrites)
{
    const auto data = pattern(512);
    for (const int safe : { 0, 1 }) {
        SCOPED_TRACE(safe);
        hdd[0].safe_writes = static_cast<uint8_t>(safe);
        ASSERT_EQ(hdd_image_load(0), 1);
        ASSERT_EQ(hdd_image_write(0, 3, 1, const_cast<uint8_t *>(data.data())), 0);
        qcow2_test_syncs = 0;
        ASSERT_EQ(hdd_image_flush(0), 0);
        EXPECT_EQ(qcow2_test_syncs, safe);
        const auto contents = read_image();
        ASSERT_GE(contents.size(), 4 * 512u);
        EXPECT_TRUE(std::equal(data.begin(), data.end(), contents.begin() + 3 * 512)) << "the write reached the file";
        hdd_image_close(0);
    }
}

TEST_F(HddImage, ExistingRawImageMatchingGeometryKeepsAllContents)
{
    const auto original = pattern(4 * cylinder_bytes);
    ASSERT_NO_FATAL_FAILURE(write_image(original));
    ASSERT_EQ(hdd_image_load(0), 1);
    hdd_image_close(0);

    EXPECT_EQ(read_image(), original);
}

TEST_F(HddImage, IncreasingRawImageGeometryPreservesDataAndZeroFillsAddedCapacity)
{
    // A user adds an existing raw image and increases Cylinders from 3 to 4
    // in the hard disk dialog. Loading it must extend the file without losing
    // the original partition/filesystem bytes, including the final sector.
    const auto original = pattern(3 * cylinder_bytes);
    ASSERT_NO_FATAL_FAILURE(write_image(original));
    ASSERT_EQ(hdd_image_load(0), 1);
    hdd_image_close(0);

    const auto actual = read_image();
    EXPECT_EQ(actual.size(), 4 * cylinder_bytes) << "Configured image capacity";
    ASSERT_GE(actual.size(), original.size()) << "Loading erased existing image bytes";
    EXPECT_TRUE(std::equal(original.begin(), original.end(), actual.begin()))
        << "Existing disk contents changed";
    EXPECT_TRUE(std::all_of(actual.begin() + original.size(), actual.end(),
                           [](uint8_t b) { return b == 0; }))
        << "Added capacity must contain zero-filled sectors";
}

TEST_F(HddImage, CreateProbeAndSasiReadWrite256ByteHdi)
{
    const auto hdi_path = directory / "sasi256.hdi";
    const auto hdi_str  = hdi_path.string();

    hdd_image_create_params_t params = {};
    params.path        = hdi_str.c_str();
    params.format      = IMG_FMT_HDI;
    params.cylinders   = 10;
    params.heads       = 4;
    params.spt         = 33;
    params.sector_size = 256;
    ASSERT_EQ(hdd_image_create(&params), HDD_IMAGE_OK);

    hdd_image_info_t info = {};
    ASSERT_EQ(hdd_image_probe(hdi_str.c_str(), &info), HDD_IMAGE_OK);
    EXPECT_EQ(info.type, HDD_IMAGE_HDI);
    EXPECT_EQ(info.sector_size, 256u);
    EXPECT_EQ(info.cylinders, 10u);
    EXPECT_EQ(info.heads, 4u);
    EXPECT_EQ(info.spt, 33u);
    EXPECT_EQ(info.base, 0x1000u);

    std::memcpy(hdd[0].fn, hdi_str.c_str(), hdi_str.size() + 1);
    hdd[0].bus_type     = HDD_BUS_SASI;
    hdd[0].sasi_channel = 0;
    ASSERT_EQ(hdd_image_load(0), 1);
    EXPECT_EQ(hdd_image_get_type(0), HDD_IMAGE_HDI);
    EXPECT_EQ(hdd_image_get_sector_size(0), 256u);
    EXPECT_EQ(hdd_image_get_last_sector(0), 10u * 4u * 33u - 1u);
    EXPECT_EQ(hdd_image_sasi_blocks(0, 33), 10u * 4u * 33u);

    std::vector<uint8_t> wr(512), rd(512, 0);
    for (size_t i = 0; i < wr.size(); ++i)
        wr[i] = static_cast<uint8_t>((i * 7 + 3) & 0xff);
    ASSERT_EQ(hdd_image_sasi_write(0, 32, 2, 33, wr.data()), 1);
    ASSERT_EQ(hdd_image_sasi_read(0, 32, 2, 33, rd.data()), 1);
    EXPECT_EQ(wr, rd);
    hdd_image_close(0);
}

TEST_F(HddImage, CreateProbeAndSasiReadWriteNhd256And512)
{
    const auto nhd_path = directory / "disk256.nhd";
    const auto nhd_str  = nhd_path.string();

    hdd_image_create_params_t params = {};
    params.path        = nhd_str.c_str();
    params.format      = IMG_FMT_NHD;
    params.cylinders   = 8;
    params.heads       = 4;
    params.spt         = 33;
    params.sector_size = 256;
    ASSERT_EQ(hdd_image_create(&params), HDD_IMAGE_OK);

    hdd_image_info_t info = {};
    ASSERT_EQ(hdd_image_probe(nhd_str.c_str(), &info), HDD_IMAGE_OK);
    EXPECT_EQ(info.type, HDD_IMAGE_NHD);
    EXPECT_EQ(info.sector_size, 256u);
    EXPECT_EQ(info.base, 0x120u);

    // Also verify NHD signature detection under an .hdi filename.
    const auto renamed_path = directory / "renamed_nhd.hdi";
    std::filesystem::copy_file(nhd_path, renamed_path);
    const auto renamed_str = renamed_path.string();
    ASSERT_EQ(hdd_image_probe(renamed_str.c_str(), &info), HDD_IMAGE_OK);
    EXPECT_EQ(info.type, HDD_IMAGE_NHD);
    EXPECT_EQ(info.sector_size, 256u);

    // 512-byte NHD on SASI (linear 512 -> 256-byte SASI block view).
    const auto nhd512_path = directory / "disk512.nhd";
    const auto nhd512_str  = nhd512_path.string();
    params.path        = nhd512_str.c_str();
    params.format      = IMG_FMT_NHD;
    params.cylinders   = 8;
    params.heads       = 4;
    params.spt         = 17;
    params.sector_size = 512;
    ASSERT_EQ(hdd_image_create(&params), HDD_IMAGE_OK);

    std::memcpy(hdd[0].fn, nhd512_str.c_str(), nhd512_str.size() + 1);
    hdd[0].bus_type     = HDD_BUS_SASI;
    hdd[0].sasi_channel = 0;
    ASSERT_EQ(hdd_image_load(0), 1);
    EXPECT_EQ(hdd_image_get_type(0), HDD_IMAGE_NHD);
    EXPECT_EQ(hdd_image_get_sector_size(0), 512u);
    EXPECT_EQ(hdd_image_sasi_blocks(0, 33), 8u * 4u * 33u);

    std::vector<uint8_t> blk(256, 0x5a), blk_rd(256, 0);
    ASSERT_EQ(hdd_image_sasi_write(0, 33, 1, 33, blk.data()), 1);
    ASSERT_EQ(hdd_image_sasi_read(0, 33, 1, 33, blk_rd.data()), 1);
    EXPECT_EQ(blk, blk_rd);
    hdd_image_close(0);
}

TEST_F(HddImage, NonSasiRejects256ByteHdi)
{
    const auto hdi_path = directory / "bad_ide.hdi";
    const auto hdi_str  = hdi_path.string();

    hdd_image_create_params_t params = {};
    params.path        = hdi_str.c_str();
    params.format      = IMG_FMT_HDI;
    params.cylinders   = 4;
    params.heads       = 4;
    params.spt         = 33;
    params.sector_size = 256;
    ASSERT_EQ(hdd_image_create(&params), HDD_IMAGE_OK);

    std::memcpy(hdd[0].fn, hdi_str.c_str(), hdi_str.size() + 1);
    hdd[0].bus_type = HDD_BUS_IDE;
    EXPECT_EQ(hdd_image_load(0), 1);
    EXPECT_EQ(hdd[0].fn[0], '\0');
    hdd_image_close(0);
}

TEST_F(HddImage, Pc98IdeFlagLoads256ByteHdiAs512)
{
    const auto hdi_path = directory / "pc98_ide_256.hdi";
    const auto hdi_str  = hdi_path.string();

    hdd_image_create_params_t params = {};
    params.path        = hdi_str.c_str();
    params.format      = IMG_FMT_HDI;
    params.cylinders   = 10;
    params.heads       = 4;
    params.spt         = 33;
    params.sector_size = 256;
    ASSERT_EQ(hdd_image_create(&params), HDD_IMAGE_OK);

    /* Without the flag, IDE still rejects 256-byte HDI. */
    std::memcpy(hdd[0].fn, hdi_str.c_str(), hdi_str.size() + 1);
    hdd[0].bus_type = HDD_BUS_IDE;
    EXPECT_EQ(hdd_image_load_ex(0, 0), 1);
    EXPECT_EQ(hdd[0].fn[0], '\0');
    hdd_image_close(0);

    /* With HDD_LOAD_PC98_IDE_256B, IDE accepts the 256-byte HDI as 512-byte sectors. */
    std::memcpy(hdd[0].fn, hdi_str.c_str(), hdi_str.size() + 1);
    hdd[0].bus_type = HDD_BUS_IDE;
    ASSERT_EQ(hdd_image_load_ex(0, HDD_LOAD_PC98_IDE_256B), 1);
    EXPECT_STREQ(hdd[0].fn, hdi_str.c_str());
    EXPECT_EQ(hdd_image_get_type(0), HDD_IMAGE_HDI);
    EXPECT_EQ(hdd_image_get_sector_size(0), 512u);
    EXPECT_EQ(hdd[0].spt, 17u);
    EXPECT_EQ(hdd[0].hpc, 4u);
    EXPECT_EQ(hdd[0].tracks, (10u * 4u * 33u / 2u) / (17u * 4u));
    EXPECT_EQ(hdd_image_get_last_sector(0), (10u * 4u * 33u / 2u) - 1u);

    std::vector<uint8_t> wr(512), rd(512, 0);
    for (size_t i = 0; i < wr.size(); ++i)
        wr[i] = static_cast<uint8_t>((i * 11 + 5) & 0xff);
    ASSERT_EQ(hdd_image_write(0, 1, 1, wr.data()), 0);
    ASSERT_EQ(hdd_image_read(0, 1, 1, rd.data()), 0);
    EXPECT_EQ(wr, rd);
    hdd_image_close(0);
}

TEST_F(HddImage, Pc98Scsi256ByteHdiKeepsItsSectors)
{
    const auto hdi_path = directory / "pc98_scsi_256.hdi";
    const auto hdi_str  = hdi_path.string();

    hdd_image_create_params_t params = {};
    params.path        = hdi_str.c_str();
    params.format      = IMG_FMT_HDI;
    params.cylinders   = 10;
    params.heads       = 4;
    params.spt         = 33;
    params.sector_size = 256;
    ASSERT_EQ(hdd_image_create(&params), HDD_IMAGE_OK);

    std::memcpy(hdd[0].fn, hdi_str.c_str(), hdi_str.size() + 1);
    hdd[0].bus_type = HDD_BUS_SCSI;
    ASSERT_EQ(hdd_image_load(0), 1);
    EXPECT_STREQ(hdd[0].fn, hdi_str.c_str());
    EXPECT_EQ(hdd_image_get_sector_size(0), 256u);
    EXPECT_EQ(hdd[0].spt, 33u);
    EXPECT_EQ(hdd[0].hpc, 4u);
    EXPECT_EQ(hdd[0].tracks, 10u);
    EXPECT_EQ(hdd_image_get_last_sector(0), (10u * 4u * 33u) - 1u);

    std::vector<uint8_t> wr(256), rd(256, 0);
    for (size_t i = 0; i < wr.size(); ++i)
        wr[i] = static_cast<uint8_t>((i * 11 + 5) & 0xff);
    const uint32_t last = hdd_image_get_last_sector(0);
    ASSERT_EQ(hdd_image_write(0, last, 1, wr.data()), 0);
    ASSERT_EQ(hdd_image_read(0, last, 1, rd.data()), 0);
    EXPECT_EQ(wr, rd);
    hdd_image_close(0);

    /* The write landed at the end of the file, which did not grow. */
    EXPECT_EQ(std::filesystem::file_size(hdi_path), 4096u + 10u * 4u * 33u * 256u);
}

TEST_F(HddImage, Linear512RawImageSupportsSasiBlockAccess)
{
    ASSERT_EQ(hdd_image_load(0), 1);
    EXPECT_EQ(hdd_image_sasi_blocks(0, 33), 2u * 4u * 4u * 17u);

    std::vector<uint8_t> blk(256, 0xa3), rd(256, 0);
    ASSERT_EQ(hdd_image_sasi_write(0, 1, 1, 33, blk.data()), 1);
    ASSERT_EQ(hdd_image_sasi_read(0, 1, 1, 33, rd.data()), 1);
    EXPECT_EQ(blk, rd);
}

// Data I/O through hdd_image_read/write must match a flat model for every
// format, including multi-sector runs that cross VHD block boundaries and mix
// allocated and never-written sectors.
class HddImageIo : public HddImage {
protected:
    static constexpr uint32_t sectors = 4 * 4 * 17 * 8; /* hdd[0] below */

    void configure(const std::filesystem::path &path, uint32_t vhd_blocksize = 0)
    {
        const auto filename = path.string();
        ASSERT_LT(filename.size(), sizeof(hdd[0].fn));
        std::memcpy(hdd[0].fn, filename.c_str(), filename.size() + 1);
        hdd[0].spt           = 17;
        hdd[0].hpc           = 4;
        hdd[0].tracks        = 4 * 8;
        hdd[0].vhd_blocksize = vhd_blocksize;
    }

    static void fill(std::vector<uint8_t> &buf, uint32_t sector, uint32_t count, uint8_t salt)
    {
        for (uint32_t s = 0; s < count; ++s)
            for (uint32_t i = 0; i < 512; ++i)
                buf[s * 512 + i] = static_cast<uint8_t>((sector + s) * 31 + i * 7 + salt);
    }

    // Write a fixed pattern of runs (single sectors, block-crossing runs,
    // overlapping rewrites) and mirror them into the model.
    void write_runs(std::vector<uint8_t> &model, uint8_t salt)
    {
        static const struct {
            uint32_t sector, count;
        } runs[] = {
            { 0, 1 }, { 5, 3 }, { 100, 40 }, { 120, 200 }, /* crosses 128-sector blocks */
            { 383, 2 }, { 1000, 1 }, { 1001, 128 }, { 2000, 175 }, { sectors - 3, 3 },
        };
        for (const auto &r : runs) {
            std::vector<uint8_t> buf(r.count * 512);
            fill(buf, r.sector, r.count, salt);
            ASSERT_EQ(hdd_image_write(0, r.sector, r.count, buf.data()), 0)
                << "write " << r.sector << "+" << r.count;
            std::memcpy(model.data() + static_cast<size_t>(r.sector) * 512, buf.data(), buf.size());
        }
    }

    void expect_matches(const std::vector<uint8_t> &model)
    {
        // Whole disk in one call, then odd-sized chunks.
        std::vector<uint8_t> all(model.size(), 0xcc);
        ASSERT_EQ(hdd_image_read(0, 0, sectors, all.data()), 0);
        ASSERT_TRUE(all == model) << "whole-disk read differs";

        for (uint32_t s = 0; s < sectors;) {
            const uint32_t n = std::min<uint32_t>(sectors - s, 1 + (s * 13) % 300);
            std::vector<uint8_t> buf(n * 512, 0xcc);
            ASSERT_EQ(hdd_image_read(0, s, n, buf.data()), 0);
            ASSERT_TRUE(std::equal(buf.begin(), buf.end(), model.begin() + static_cast<size_t>(s) * 512))
                << "chunk read differs at " << s << "+" << n;
            s += n;
        }
    }

    void round_trip(const std::filesystem::path &path, uint32_t vhd_blocksize)
    {
        configure(path, vhd_blocksize);
        ASSERT_EQ(hdd_image_load(0), 1);
        ASSERT_EQ(hdd_image_get_last_sector(0), sectors - 1);

        std::vector<uint8_t> model(static_cast<size_t>(sectors) * 512, 0);
        ASSERT_NO_FATAL_FAILURE(write_runs(model, 0x11));
        ASSERT_NO_FATAL_FAILURE(expect_matches(model));
        ASSERT_NO_FATAL_FAILURE(write_runs(model, 0x5a)); /* rewrite allocated sectors */
        ASSERT_EQ(hdd_image_zero(0, 130, 20), 0);
        std::memset(model.data() + 130 * 512, 0, 20 * 512);
        ASSERT_NO_FATAL_FAILURE(expect_matches(model));

        // Everything must have reached the file, not just a buffer.
        hdd_image_close(0);
        configure(path, vhd_blocksize);
        ASSERT_EQ(hdd_image_load(0), 1);
        ASSERT_NO_FATAL_FAILURE(expect_matches(model));
        hdd_image_close(0);
    }
};

TEST_F(HddImageIo, RawRoundTrip)
{
    round_trip(directory / "io.img", 0);
}

TEST_F(HddImageIo, HdiRoundTrip)
{
    const auto path = directory / "io.hdi";
    hdd_image_create_params_t params = {};
    const auto path_str = path.string();
    params.path        = path_str.c_str();
    params.format      = IMG_FMT_HDI;
    params.cylinders   = 4 * 8;
    params.heads       = 4;
    params.spt         = 17;
    params.sector_size = 512;
    ASSERT_EQ(hdd_image_create(&params), HDD_IMAGE_OK);
    round_trip(path, 0);
}

TEST_F(HddImageIo, FixedVhdRoundTrip)
{
    round_trip(directory / "io_fixed.vhd", 0);
}

TEST_F(HddImageIo, DynamicVhdRoundTripSmallBlocks)
{
    // 128-sector blocks would be the smallest real case; use the 86Box small
    // block size, and the write runs still cross block boundaries.
    round_trip(directory / "io_dyn.vhd", HDD_VHD_BLOCK_SMALL);
}

TEST_F(HddImageIo, DynamicVhdRoundTripLargeBlocks)
{
    round_trip(directory / "io_dyn_large.vhd", HDD_VHD_BLOCK_LARGE);
}

TEST_F(HddImageIo, DifferencingVhdMergesParentAndChild)
{
    const auto parent = directory / "parent.vhd";
    const auto child  = directory / "child.vhd";

    configure(parent, HDD_VHD_BLOCK_SMALL);
    ASSERT_EQ(hdd_image_load(0), 1);
    std::vector<uint8_t> model(static_cast<size_t>(sectors) * 512, 0);
    ASSERT_NO_FATAL_FAILURE(write_runs(model, 0x21));
    hdd_image_close(0);

    hdd_image_create_params_t params = {};
    const auto child_str  = child.string();
    const auto parent_str = parent.string();
    params.path           = child_str.c_str();
    params.format         = IMG_FMT_VHD_DIFF;
    params.vhd_parent     = parent_str.c_str();
    params.vhd_blocksize  = HDD_VHD_BLOCK_SMALL;
    ASSERT_EQ(hdd_image_create(&params), HDD_IMAGE_OK);

    configure(child, HDD_VHD_BLOCK_SMALL);
    ASSERT_EQ(hdd_image_load(0), 1);
    ASSERT_NO_FATAL_FAILURE(expect_matches(model));

    // Child writes that partially cover parent runs and empty areas.
    static const struct {
        uint32_t sector, count;
    } runs[] = { { 4, 2 }, { 110, 30 }, { 500, 600 }, { 2100, 3 } };
    for (const auto &r : runs) {
        std::vector<uint8_t> buf(r.count * 512);
        fill(buf, r.sector, r.count, 0x77);
        ASSERT_EQ(hdd_image_write(0, r.sector, r.count, buf.data()), 0);
        std::memcpy(model.data() + static_cast<size_t>(r.sector) * 512, buf.data(), buf.size());
    }
    ASSERT_NO_FATAL_FAILURE(expect_matches(model));
    hdd_image_close(0);

    configure(child, HDD_VHD_BLOCK_SMALL);
    ASSERT_EQ(hdd_image_load(0), 1);
    ASSERT_NO_FATAL_FAILURE(expect_matches(model));
    hdd_image_close(0);
}

// Host-side timing of the image I/O paths. Disabled by default; run with
//   hdd_image_tests --gtest_also_run_disabled_tests --gtest_filter=*Benchmark*
class HddImageBenchmark : public HddImage {
protected:
    static constexpr uint32_t bench_sectors = 63 * 16 * 130; /* ~64 MiB */

    void configure(const std::filesystem::path &path, uint32_t vhd_blocksize)
    {
        const auto filename = path.string();
        std::memcpy(hdd[0].fn, filename.c_str(), filename.size() + 1);
        hdd[0].spt           = 63;
        hdd[0].hpc           = 16;
        hdd[0].tracks        = 130;
        hdd[0].vhd_blocksize = vhd_blocksize;
    }

    template <typename F>
    static double seconds(F &&f)
    {
        const auto t0 = std::chrono::steady_clock::now();
        f();
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    }

    static void report(const char *image, const char *what, double s, double mib)
    {
        std::printf("[bench] %-8s %-34s %8.3f s %9.1f MiB/s\n", image, what, s, mib / s);
    }

    void run(const char *name, const std::filesystem::path &path, uint32_t vhd_blocksize)
    {
        std::vector<uint8_t> buf(128 * 512);
        fill_buffer(buf);
        const double mib = bench_sectors / 2048.0;

        configure(path, vhd_blocksize);
        ASSERT_EQ(hdd_image_load(0), 1);

        report(name, "first write, 128-sector calls", seconds([&] {
                   for (uint32_t s = 0; s + 128 <= bench_sectors; s += 128)
                       ASSERT_EQ(hdd_image_write(0, s, 128, buf.data()), 0);
               }), mib);
        report(name, "rewrite, 1-sector calls", seconds([&] {
                   for (uint32_t s = 0; s < bench_sectors; s++)
                       ASSERT_EQ(hdd_image_write(0, s, 1, buf.data()), 0);
               }), mib);
        report(name, "rewrite, 128-sector calls", seconds([&] {
                   for (uint32_t s = 0; s + 128 <= bench_sectors; s += 128)
                       ASSERT_EQ(hdd_image_write(0, s, 128, buf.data()), 0);
               }), mib);
        report(name, "read, 1-sector calls", seconds([&] {
                   for (uint32_t s = 0; s < bench_sectors; s++)
                       ASSERT_EQ(hdd_image_read(0, s, 1, buf.data()), 0);
               }), mib);
        report(name, "read, 128-sector calls", seconds([&] {
                   for (uint32_t s = 0; s + 128 <= bench_sectors; s += 128)
                       ASSERT_EQ(hdd_image_read(0, s, 128, buf.data()), 0);
               }), mib);

        uint32_t   rng   = 12345;
        const int  ops   = 20000;
        const auto next  = [&rng] { rng = rng * 1103515245u + 12345u; return rng >> 8; };
        report(name, "random 4K writes", seconds([&] {
                   for (int i = 0; i < ops; i++)
                       ASSERT_EQ(hdd_image_write(0, (next() % (bench_sectors / 8)) * 8, 8, buf.data()), 0);
               }), ops * 4.0 / 1024.0);
        report(name, "random 4K reads", seconds([&] {
                   for (int i = 0; i < ops; i++)
                       ASSERT_EQ(hdd_image_read(0, (next() % (bench_sectors / 8)) * 8, 8, buf.data()), 0);
               }), ops * 4.0 / 1024.0);

        hdd_image_close(0);
    }

    static void fill_buffer(std::vector<uint8_t> &buf)
    {
        for (size_t i = 0; i < buf.size(); ++i)
            buf[i] = static_cast<uint8_t>(i * 13 + 1);
    }
};

TEST_F(HddImageBenchmark, DISABLED_Raw)
{
    run("raw", directory / "bench.img", 0);
}

TEST_F(HddImageBenchmark, DISABLED_DynamicVhd)
{
    run("dyn-vhd", directory / "bench.vhd", HDD_VHD_BLOCK_LARGE);
}

} // namespace

extern "C" {
hard_disk_t hdd[HDD_SLOTS];

FILE *
plat_fopen(const char *path, const char *mode)
{
    return std::fopen(path, mode);
}

char *
path_get_extension(char *path)
{
    char *dot = std::strrchr(path, '.');
    return dot ? dot + 1 : path + std::strlen(path);
}

void path_normalize(char *) {}
void plat_remove(char *path) { std::remove(path); }
int plat_is_block_device(const char *) { return 0; }
int64_t plat_get_block_device_size(const char *) { return -1; }
plat_device_vol_locked_t *plat_lock_volumes(FILE *) { return nullptr; }
void plat_unlock_volumes(plat_device_vol_locked_t *) {}
void pclog(const char *, ...) {}
void pclog_toggle_suppr(void) {}

void
fatal(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    std::vfprintf(stderr, format, args);
    va_end(args);
    std::abort();
}
}

namespace {

// Write a PC-98 container: header bytes, then data_bytes of patterned data.
void
write_pc98_image(const std::filesystem::path &path, const std::vector<uint8_t> &header, size_t data_bytes)
{
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char *>(header.data()), static_cast<std::streamsize>(header.size()));
    for (size_t i = 0; i < data_bytes; ++i)
        out.put(static_cast<char>((i / 256) & 0xff));
}

void
put16(std::vector<uint8_t> &h, size_t off, uint32_t v)
{
    h[off]     = static_cast<uint8_t>(v);
    h[off + 1] = static_cast<uint8_t>(v >> 8);
}

void
put32(std::vector<uint8_t> &h, size_t off, uint32_t v)
{
    put16(h, off, v & 0xffff);
    put16(h, off + 2, v >> 16);
}

} // namespace

TEST_F(HddImage, ThdProbeAndSasiLoad)
{
    const auto path = directory / "disk.thd";
    const auto str  = path.string();

    std::vector<uint8_t> hdr(0x100, 0);
    put16(hdr, 0, 153); // 5 MB: 153 cylinders, 8 heads fixed, 33 x 256
    write_pc98_image(path, hdr, 153u * 8u * 33u * 256u);

    hdd_image_info_t info = {};
    ASSERT_EQ(hdd_image_probe(str.c_str(), &info), HDD_IMAGE_OK);
    EXPECT_EQ(info.type, HDD_IMAGE_THD);
    EXPECT_EQ(info.base, 0x100u);
    EXPECT_EQ(info.sector_size, 256u);
    EXPECT_EQ(info.cylinders, 153u);
    EXPECT_EQ(info.heads, 8u);
    EXPECT_EQ(info.spt, 33u);

    std::memcpy(hdd[0].fn, str.c_str(), str.size() + 1);
    hdd[0].bus_type = HDD_BUS_SASI;
    ASSERT_EQ(hdd_image_load(0), 1);
    EXPECT_EQ(hdd_image_get_type(0), HDD_IMAGE_THD);
    EXPECT_EQ(hdd_image_get_last_sector(0), 153u * 8u * 33u - 1u);

    std::vector<uint8_t> buf(256, 0);
    ASSERT_EQ(hdd_image_read(0, 5, 1, buf.data()), 0);
    EXPECT_EQ(buf[0], 5u); // sector 5 starts right after the header

    std::vector<uint8_t> wr(256, 0xa5);
    ASSERT_EQ(hdd_image_write(0, 7, 1, wr.data()), 0);
    ASSERT_EQ(hdd_image_read(0, 7, 1, buf.data()), 0);
    EXPECT_EQ(buf, wr);
    hdd_image_close(0);

    // A truncated image is refused.
    std::filesystem::resize_file(path, 0x100 + 1000);
    EXPECT_EQ(hdd_image_probe(str.c_str(), &info), HDD_IMAGE_ERR_TRUNCATED);
}

TEST_F(HddImage, SlhProbe)
{
    const auto path = directory / "disk.slh";
    const auto str  = path.string();

    std::vector<uint8_t> hdr(0x200, 0);
    std::memcpy(hdr.data(), "HDIM", 4);
    put32(hdr, 0x0c, 512); // sector size
    put32(hdr, 0x10, 20);  // cylinders
    put32(hdr, 0x14, 4);   // heads
    put32(hdr, 0x18, 17);  // sectors
    write_pc98_image(path, hdr, 20u * 4u * 17u * 512u);

    hdd_image_info_t info = {};
    ASSERT_EQ(hdd_image_probe(str.c_str(), &info), HDD_IMAGE_OK);
    EXPECT_EQ(info.type, HDD_IMAGE_SLH);
    EXPECT_EQ(info.base, 0x200u);
    EXPECT_EQ(info.sector_size, 512u);
    EXPECT_EQ(info.cylinders, 20u);
    EXPECT_EQ(info.heads, 4u);
    EXPECT_EQ(info.spt, 17u);

    std::memcpy(hdd[0].fn, str.c_str(), str.size() + 1);
    hdd[0].bus_type = HDD_BUS_IDE;
    ASSERT_EQ(hdd_image_load(0), 1);
    EXPECT_EQ(hdd_image_get_type(0), HDD_IMAGE_SLH);
    std::vector<uint8_t> buf(512, 0);
    ASSERT_EQ(hdd_image_read(0, 1, 1, buf.data()), 0);
    EXPECT_EQ(buf[0], 2u); // second 512-byte sector = 256-byte block 2
    hdd_image_close(0);

    hdr[0] = 'X';
    write_pc98_image(path, hdr, 20u * 4u * 17u * 512u);
    EXPECT_EQ(hdd_image_probe(str.c_str(), &info), HDD_IMAGE_ERR_UNSUPPORTED);
}

TEST_F(HddImage, Virtual98ProbeAndRawHddFallback)
{
    const auto path = directory / "disk.hdd";
    const auto str  = path.string();

    std::vector<uint8_t> hdr(0xdc, 0);
    std::memcpy(hdr.data(), "VHD1.00", 7);
    put16(hdr, 0x8e, 512); // sector size
    hdr[0x90] = 32;        // sectors
    hdr[0x91] = 8;         // heads
    put16(hdr, 0x92, 10);  // cylinders
    put32(hdr, 0x94, 10u * 8u * 32u);
    write_pc98_image(path, hdr, 10u * 8u * 32u * 512u);

    hdd_image_info_t info = {};
    ASSERT_EQ(hdd_image_probe(str.c_str(), &info), HDD_IMAGE_OK);
    EXPECT_EQ(info.type, HDD_IMAGE_V98);
    EXPECT_EQ(info.base, 0xdcu);
    EXPECT_EQ(info.sector_size, 512u);
    EXPECT_EQ(info.cylinders, 10u);
    EXPECT_EQ(info.heads, 8u);
    EXPECT_EQ(info.spt, 32u);
    EXPECT_EQ(info.size_bytes, 10ull * 8 * 32 * 512);

    std::memcpy(hdd[0].fn, str.c_str(), str.size() + 1);
    hdd[0].bus_type = HDD_BUS_SCSI;
    ASSERT_EQ(hdd_image_load(0), 1);
    EXPECT_EQ(hdd_image_get_type(0), HDD_IMAGE_V98);
    EXPECT_EQ(hdd_image_get_last_sector(0), 10u * 8u * 32u - 1u);
    hdd_image_close(0);

    // A shorter total-sector count than the geometry ends the image there.
    put32(hdr, 0x94, 2000);
    write_pc98_image(path, hdr, 2000u * 512u);
    ASSERT_EQ(hdd_image_probe(str.c_str(), &info), HDD_IMAGE_OK);
    EXPECT_EQ(info.size_bytes, 2000ull * 512);

    // Without the signature, .hdd stays a raw image.
    const auto raw_path = directory / "raw.hdd";
    const auto raw_str  = raw_path.string();
    {
        std::ofstream out(raw_path, std::ios::binary);
        std::vector<char> zeros(4 * 17 * 512 * 4, 0);
        out.write(zeros.data(), static_cast<std::streamsize>(zeros.size()));
    }
    ASSERT_EQ(hdd_image_probe(raw_str.c_str(), &info), HDD_IMAGE_OK);
    EXPECT_EQ(info.type, HDD_IMAGE_RAW);
}

/* Two users of one image. The lock belongs to the open file, so a second opening
   in this process stands for another program. */
namespace {

class HddImageLock : public HddImage {
protected:
    static FILE *open_elsewhere(const std::filesystem::path &path, const char *mode, int *in_use)
    {
        return hdd_file_open_locked(path.string().c_str(), mode, in_use);
    }

    static void expect_in_use(const std::filesystem::path &path, const char *mode)
    {
        int   in_use = 0;
        FILE *file   = open_elsewhere(path, mode, &in_use);
        EXPECT_EQ(file, nullptr);
        EXPECT_EQ(in_use, 1);
        if (file)
            std::fclose(file);
    }

    static bool readable_together(const std::filesystem::path &path)
    {
        int   in_use = 0;
        FILE *file   = open_elsewhere(path, "rb", &in_use);
        if (file)
            std::fclose(file);
        return file != nullptr;
    }

    void use_image(const std::filesystem::path &path, int wp = 0)
    {
        const auto name = path.string();
        hdd_image_close(0);
        ASSERT_LT(name.size(), sizeof(hdd[0].fn));
        std::memcpy(hdd[0].fn, name.c_str(), name.size() + 1);
        hdd[0].wp = wp;
    }

    void create(const std::filesystem::path &path, int format, const char *parent = nullptr)
    {
        hdd_image_create_params_t params = {};
        const auto                name   = path.string();
        params.path          = name.c_str();
        params.format        = format;
        params.cylinders     = 64;
        params.heads         = 16;
        params.spt           = 63;
        params.sector_size   = 512;
        params.vhd_blocksize = HDD_VHD_BLOCK_LARGE;
        params.vhd_parent    = parent;
        ASSERT_EQ(hdd_image_create(&params), HDD_IMAGE_OK);
    }

    /* The disk is refused while somebody writes the image, keeps its path, and works once they are gone. */
    void expect_refused_while_used(const std::filesystem::path &loaded, const std::filesystem::path &used)
    {
        int   in_use = 0;
        FILE *other  = open_elsewhere(used, "rb+", &in_use);
        ASSERT_NE(other, nullptr);
        use_image(loaded);
        EXPECT_EQ(hdd_image_load(0), 0);
        EXPECT_FALSE(hdd_image_is_loaded(0));
        EXPECT_EQ(loaded.string(), hdd[0].fn);
        std::fclose(other);
        EXPECT_EQ(hdd_image_load(0), 1);
        EXPECT_TRUE(hdd_image_is_loaded(0));
        hdd_image_close(0);
    }
};

TEST_F(HddImageLock, LoadedImageIsLockedUntilItIsClosed)
{
    ASSERT_EQ(hdd_image_load(0), 1);
    expect_in_use(image_path, "rb+");
    expect_in_use(image_path, "rb");
    /* Looking at it without a lock still works, as Settings does. */
    EXPECT_EQ(read_image().size(), 4 * cylinder_bytes);
    /* A hard reset loads it again. */
    EXPECT_EQ(hdd_image_load(0), 1);
    hdd_image_close(0);

    int   in_use = 1;
    FILE *file   = open_elsewhere(image_path, "rb+", &in_use);
    ASSERT_NE(file, nullptr);
    EXPECT_EQ(in_use, 0);
    std::fclose(file);
}

TEST_F(HddImageLock, RawImageInUseIsRefusedAndKeepsItsPath)
{
    write_image(pattern(4 * cylinder_bytes));
    expect_refused_while_used(image_path, image_path);
    EXPECT_EQ(read_image(), pattern(4 * cylinder_bytes));
}

TEST_F(HddImageLock, WriteProtectedImageIsSharedWithReadersOnly)
{
    write_image(pattern(4 * cylinder_bytes));
    use_image(image_path, 1);
    ASSERT_EQ(hdd_image_load(0), 1);
    expect_in_use(image_path, "rb+");
    EXPECT_TRUE(readable_together(image_path));
}

TEST_F(HddImageLock, MissingFileIsNotInUse)
{
    int in_use = 1;
    EXPECT_EQ(open_elsewhere(directory / "missing.img", "rb+", &in_use), nullptr);
    EXPECT_EQ(in_use, 0);
    EXPECT_EQ(errno, ENOENT);
}

TEST_F(HddImageLock, VhdInUseIsRefused)
{
    const auto path = directory / "disk.vhd";
    create(path, IMG_FMT_VHD_DYNAMIC);
    expect_refused_while_used(path, path);
    use_image(path);
    ASSERT_EQ(hdd_image_load(0), 1);
    expect_in_use(path, "rb+");
}

TEST_F(HddImageLock, WriteProtectedVhdIsShared)
{
    const auto path = directory / "disk.vhd";
    create(path, IMG_FMT_VHD_DYNAMIC);
    use_image(path, 1);
    ASSERT_EQ(hdd_image_load(0), 1);
    EXPECT_TRUE(readable_together(path));
}

TEST_F(HddImageLock, VhdParentIsSharedButNotWritten)
{
    const auto base  = directory / "base.vhd";
    const auto child = directory / "child.vhd";
    create(base, IMG_FMT_VHD_DYNAMIC);
    create(child, IMG_FMT_VHD_DIFF, base.string().c_str());
    expect_refused_while_used(child, base);
    use_image(child);
    ASSERT_EQ(hdd_image_load(0), 1);
    expect_in_use(base, "rb+");
    EXPECT_TRUE(readable_together(base));
}

TEST_F(HddImageLock, Qcow2AndItsBackingFileAreLocked)
{
    const auto base  = directory / "base.qcow2";
    const auto child = directory / "child.qcow2";
    create(base, IMG_FMT_QCOW2);
    create(child, IMG_FMT_QCOW2_DIFF, base.string().c_str());
    expect_refused_while_used(base, base);
    expect_refused_while_used(child, child);
    expect_refused_while_used(child, base);
    use_image(child);
    ASSERT_EQ(hdd_image_load(0), 1);
    expect_in_use(child, "rb+");
    expect_in_use(base, "rb+");
    EXPECT_TRUE(readable_together(base));
}

} // namespace
