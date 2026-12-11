#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <regex>
#include <string>
#include <system_error>
#include <vector>

#include <zlib.h>

extern "C" {
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/hdd.h>
#include <86box/qcow2.h>
}

namespace {

// Exercises the production QCOW2 backend with real files. Where qemu-img is
// available, images written here must also pass `qemu-img check` and read
// back identically through QEMU, and images written by QEMU (compressed,
// small clusters, odd refcount widths, internal snapshots, backing chains)
// must read back identically here.
class Qcow2 : public ::testing::Test {
protected:
    std::filesystem::path directory;

    void SetUp() override
    {
        std::memset(hdd, 0, sizeof(hdd));
        hdd_image_init();
        std::error_code error;
        const auto      root = std::filesystem::temp_directory_path(error);
        ASSERT_FALSE(error) << error.message();
        for (unsigned i = 0; i < 1024; ++i) {
            const auto candidate = root / ("86box-qcow2-test-" + std::to_string(i));
            if (std::filesystem::create_directory(candidate, error)) {
                directory = candidate;
                break;
            }
            ASSERT_TRUE(!error || error == std::errc::file_exists) << error.message();
        }
        ASSERT_FALSE(directory.empty()) << "No available QCOW2 test directory";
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

    std::string path(const char *name) const { return (directory / name).string(); }

    static std::vector<uint8_t> pattern(size_t size, unsigned seed)
    {
        std::vector<uint8_t> data(size);
        std::mt19937         rng(seed);
        for (auto &b : data)
            b = static_cast<uint8_t>(rng() | 1u);
        return data;
    }

    static void write_file(const std::string &file, const std::vector<uint8_t> &data)
    {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(out.is_open());
        out.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
        ASSERT_TRUE(out.good());
    }

    static std::vector<uint8_t> read_file(const std::string &file)
    {
        std::ifstream in(file, std::ios::binary);
        return { std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>() };
    }

    static void patch(const std::string &file, uint64_t offset, uint64_t value, unsigned bytes)
    {
        std::fstream f(file, std::ios::binary | std::ios::in | std::ios::out);
        ASSERT_TRUE(f.is_open());
        uint8_t b[8];
        for (unsigned i = 0; i < bytes; ++i)
            b[i] = static_cast<uint8_t>(value >> (8 * (bytes - 1 - i)));
        f.seekp(static_cast<std::streamoff>(offset));
        f.write(reinterpret_cast<const char *>(b), bytes);
        ASSERT_TRUE(f.good());
    }

    static uint64_t peek(const std::string &file, uint64_t offset, unsigned bytes)
    {
        const auto data  = read_file(file);
        uint64_t   value = 0;
        for (unsigned i = 0; i < bytes; ++i)
            value = (value << 8) | data.at(offset + i);
        return value;
    }

    static std::vector<uint8_t> read_all(qcow2_t *q)
    {
        std::vector<uint8_t> data(qcow2_get_size(q));
        EXPECT_EQ(qcow2_read(q, 0, data.data(), data.size()), QCOW2_OK);
        return data;
    }

    static std::vector<uint8_t> read_all(const std::string &file)
    {
        int      error = 0;
        qcow2_t *q     = qcow2_open(file.c_str(), 1, &error);
        if (!q) {
            ADD_FAILURE() << "Cannot open " << file << ": " << qcow2_strerror(error);
            return {};
        }
        auto data = read_all(q);
        qcow2_close(q);
        return data;
    }

    static void create(const std::string &file, uint64_t size, uint32_t cluster_size = 0, const char *backing = nullptr)
    {
        qcow2_create_params_t params = {};
        params.path                  = file.c_str();
        params.size                  = size;
        params.cluster_size          = cluster_size;
        params.backing_file          = backing;
        ASSERT_EQ(qcow2_create(&params), QCOW2_OK);
    }

#ifdef QEMU_IMG
    static int run(const std::string &args)
    {
        const std::string cmd = std::string(QEMU_IMG) + " " + args + " >/dev/null 2>&1";
        const int         rc  = std::system(cmd.c_str());
        return WIFEXITED(rc) ? WEXITSTATUS(rc) : -1;
    }

    static std::string output(const std::string &args)
    {
        const std::string cmd = std::string(QEMU_IMG) + " " + args + " 2>&1";
        std::string       out;
        FILE             *p = popen(cmd.c_str(), "r");
        if (!p)
            return out;
        char buf[4096];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof(buf), p)) > 0)
            out.append(buf, n);
        pclose(p);
        return out;
    }

    // An image must be free of corruptions and leaks.
    static void expect_clean(const std::string &file)
    {
        EXPECT_EQ(run("check -q " + file), 0) << output("check " + file);
    }

    std::vector<uint8_t> qemu_contents(const std::string &file)
    {
        const auto raw = path("qemu-contents.raw");
        std::filesystem::remove(raw);
        EXPECT_EQ(run("convert -q -O raw " + file + " " + raw), 0);
        auto data = read_file(raw);
        std::filesystem::remove(raw);
        return data;
    }
#endif
};

#ifdef QEMU_IMG
#    define REQUIRE_QEMU_IMG()
#else
#    define REQUIRE_QEMU_IMG() GTEST_SKIP() << "qemu-img is not installed"
#endif

TEST_F(Qcow2, NewImageIsEmptyAndValid)
{
    const auto file = path("new.qcow2");
    create(file, 4u << 20);

    int      error = 0;
    qcow2_t *q     = qcow2_open(file.c_str(), 0, &error);
    ASSERT_NE(q, nullptr) << qcow2_strerror(error);
    EXPECT_EQ(qcow2_get_size(q), 4u << 20);
    EXPECT_EQ(qcow2_get_version(q), 3);
    EXPECT_EQ(qcow2_get_cluster_size(q), QCOW2_DEFAULT_CLUSTER_SIZE);
    EXPECT_EQ(qcow2_get_read_only_reason(q), 0);
    const auto data = read_all(q);
    EXPECT_TRUE(std::all_of(data.begin(), data.end(), [](uint8_t b) { return b == 0; }));
    qcow2_close(q);

    // Five clusters: header, refcount table, refcount block, L1 table.
    EXPECT_EQ(std::filesystem::file_size(file), 4u * QCOW2_DEFAULT_CLUSTER_SIZE);

#ifdef QEMU_IMG
    expect_clean(file);
    EXPECT_NE(output("info " + file).find("virtual size: 4 MiB"), std::string::npos) << output("info " + file);
#endif
}

TEST_F(Qcow2, RandomWritesMatchModelAfterReopen)
{
    for (const uint32_t cluster : { 512u, 4096u, 65536u }) {
        SCOPED_TRACE(cluster);
        const auto     file = path(("random-" + std::to_string(cluster) + ".qcow2").c_str());
        const uint64_t size = 3u << 20;
        create(file, size, cluster);

        std::vector<uint8_t> model(size, 0);
        std::mt19937         rng(cluster);
        int                  error = 0;
        qcow2_t             *q     = qcow2_open(file.c_str(), 0, &error);
        ASSERT_NE(q, nullptr) << qcow2_strerror(error);

        for (int i = 0; i < 300; ++i) {
            const uint64_t len    = 1 + rng() % 70000;
            const uint64_t offset = rng() % (size - len);
            const auto     data   = pattern(len, rng());
            ASSERT_EQ(qcow2_write(q, offset, data.data(), len), QCOW2_OK);
            std::copy(data.begin(), data.end(), model.begin() + static_cast<std::ptrdiff_t>(offset));

            if ((i % 37) == 0) {
                const uint64_t zlen = 1 + rng() % 200000;
                const uint64_t zoff = rng() % (size - zlen);
                ASSERT_EQ(qcow2_write_zeroes(q, zoff, zlen), QCOW2_OK);
                std::fill_n(model.begin() + static_cast<std::ptrdiff_t>(zoff), zlen, 0);
            }
        }
        EXPECT_EQ(read_all(q), model);
        qcow2_close(q);

        EXPECT_EQ(read_all(file), model);
#ifdef QEMU_IMG
        expect_clean(file);
        EXPECT_EQ(qemu_contents(file), model);
#endif
    }
}

TEST_F(Qcow2, SmallClustersGrowRefcountTable)
{
    // With 512-byte clusters a refcount block covers 128 KiB and the first
    // refcount table 8 MiB of file: filling 12 MiB must move the table.
    const auto     file = path("small.qcow2");
    const uint64_t size = 12u << 20;
    create(file, size, 512);
    const uint64_t first_table = peek(file, 48, 8);

    const auto data  = pattern(size, 7);
    int        error = 0;
    qcow2_t   *q     = qcow2_open(file.c_str(), 0, &error);
    ASSERT_NE(q, nullptr) << qcow2_strerror(error);
    for (uint64_t off = 0; off < size; off += 65536)
        ASSERT_EQ(qcow2_write(q, off, data.data() + off, 65536), QCOW2_OK);
    qcow2_close(q);

    EXPECT_NE(peek(file, 48, 8), first_table) << "Refcount table was not moved";
    EXPECT_GT(peek(file, 56, 4), 1u);
    EXPECT_EQ(read_all(file), data);
#ifdef QEMU_IMG
    expect_clean(file);
    EXPECT_EQ(qemu_contents(file), data);
#endif
}

TEST_F(Qcow2, GrowRelocatesL1Table)
{
    // With 512-byte clusters each L1 entry maps 32 KiB; 1 MiB fits one L1
    // cluster, 4 MiB needs a larger table elsewhere.
    const auto file = path("grow.qcow2");
    create(file, 1u << 20, 512);
    const auto head  = pattern(1u << 20, 3);
    const auto tail  = pattern(3u << 20, 4);
    int        error = 0;
    qcow2_t   *q     = qcow2_open(file.c_str(), 0, &error);
    ASSERT_NE(q, nullptr) << qcow2_strerror(error);
    ASSERT_EQ(qcow2_write(q, 0, head.data(), head.size()), QCOW2_OK);
    EXPECT_EQ(qcow2_grow(q, 512), QCOW2_ERR_INVALID_PARAM) << "Shrinking must be refused";
    ASSERT_EQ(qcow2_grow(q, 4u << 20), QCOW2_OK);
    EXPECT_EQ(qcow2_get_size(q), 4u << 20);
    ASSERT_EQ(qcow2_write(q, 1u << 20, tail.data(), tail.size()), QCOW2_OK);
    qcow2_close(q);

    auto expected = head;
    expected.insert(expected.end(), tail.begin(), tail.end());
    EXPECT_EQ(read_all(file), expected);
#ifdef QEMU_IMG
    expect_clean(file);
    EXPECT_EQ(qemu_contents(file), expected);
#endif
}

TEST_F(Qcow2, BackingFileReadsAndCopyOnWrite)
{
    const auto base = path("base.qcow2");
    const auto top  = path("top.qcow2");
    const auto data = pattern(2u << 20, 11);
    create(base, data.size(), 4096);
    {
        int      error = 0;
        qcow2_t *q     = qcow2_open(base.c_str(), 0, &error);
        ASSERT_NE(q, nullptr) << qcow2_strerror(error);
        ASSERT_EQ(qcow2_write(q, 0, data.data(), data.size()), QCOW2_OK);
        qcow2_close(q);
    }
    const auto base_bytes = read_file(base);

    // A relative name is resolved against the overlay's directory, and the
    // overlay inherits the virtual size.
    create(top, 0, 0, "base.qcow2");
    int      error = 0;
    qcow2_t *q     = qcow2_open(top.c_str(), 0, &error);
    ASSERT_NE(q, nullptr) << qcow2_strerror(error);
    EXPECT_STREQ(qcow2_get_backing_name(q), "base.qcow2");
    EXPECT_EQ(qcow2_get_backing_path(q), base);
    EXPECT_EQ(read_all(q), data);

    auto       model = data;
    const auto patch1 = pattern(1000, 12);
    ASSERT_EQ(qcow2_write(q, 70000, patch1.data(), patch1.size()), QCOW2_OK);
    std::copy(patch1.begin(), patch1.end(), model.begin() + 70000);
    ASSERT_EQ(qcow2_write_zeroes(q, 65536 * 3, 65536), QCOW2_OK);
    std::fill_n(model.begin() + 65536 * 3, 65536, 0);
    ASSERT_EQ(qcow2_write_zeroes(q, 300000, 777), QCOW2_OK);
    std::fill_n(model.begin() + 300000, 777, 0);

    // Growing past the backing file reads zeroes there.
    ASSERT_EQ(qcow2_grow(q, data.size() + 65536), QCOW2_OK);
    model.resize(data.size() + 65536, 0);
    EXPECT_EQ(read_all(q), model);
    qcow2_close(q);

    EXPECT_EQ(read_file(base), base_bytes) << "The backing file must not change";
    EXPECT_EQ(read_all(top), model);
#ifdef QEMU_IMG
    expect_clean(top);
    EXPECT_EQ(qemu_contents(top), model);
#endif
}

TEST_F(Qcow2, RawBackingFile)
{
    const auto base = path("base.raw");
    const auto top  = path("top.qcow2");
    // Not a multiple of 512: the overlay rounds the size up and reads the
    // missing tail as zeroes.
    const auto data = pattern(100000, 21);
    write_file(base, data);
    create(top, 0, 0, base.c_str());

    auto model = data;
    model.resize(100352, 0);
    EXPECT_EQ(read_all(top), model);

    int      error = 0;
    qcow2_t *q     = qcow2_open(top.c_str(), 0, &error);
    ASSERT_NE(q, nullptr) << qcow2_strerror(error);
    const auto patch1 = pattern(512, 22);
    ASSERT_EQ(qcow2_write(q, 99840, patch1.data(), patch1.size()), QCOW2_OK);
    std::copy(patch1.begin(), patch1.end(), model.begin() + 99840);
    qcow2_close(q);

    EXPECT_EQ(read_file(base), data);
    EXPECT_EQ(read_all(top), model);
#ifdef QEMU_IMG
    expect_clean(top);
    EXPECT_EQ(qemu_contents(top), model);
#endif
}

TEST_F(Qcow2, RejectsBackingLoopsAndRemoteBackingFiles)
{
    const auto a = path("a.qcow2");
    create(a, 1u << 20);
    // Point the image at itself through a fake backing name in the header
    // cluster's free space.
    const uint64_t name_offset = 4000;
    patch(a, name_offset, 0x612e71636f773200ull >> 8, 7); // "a.qcow2"
    patch(a, 8, name_offset, 8);
    patch(a, 16, 7, 4);
    int error = 0;
    EXPECT_EQ(qcow2_open(a.c_str(), 1, &error), nullptr);
    EXPECT_EQ(error, QCOW2_ERR_BACKING);

    const auto b = path("b.qcow2");
    create(b, 1u << 20);
    patch(b, name_offset, 0x6e62643a2f2f68ull, 7); // "nbd://h"
    patch(b, 8, name_offset, 8);
    patch(b, 16, 7, 4);
    EXPECT_EQ(qcow2_open(b.c_str(), 1, &error), nullptr);
    EXPECT_EQ(error, QCOW2_ERR_UNSUPPORTED);
}

TEST_F(Qcow2, HeaderFeatureHandling)
{
    const auto file = path("features.qcow2");
    int        error;

    auto fresh = [&]() { std::filesystem::remove(file); create(file, 1u << 20); };

    fresh();
    patch(file, 32, 1, 4); // AES encryption, and no passphrase to give
    EXPECT_EQ(qcow2_open(file.c_str(), 1, &error), nullptr);
    EXPECT_EQ(error, QCOW2_ERR_PASSPHRASE);

    fresh();
    patch(file, 32, 3, 4); // No such encryption method
    EXPECT_EQ(qcow2_open(file.c_str(), 1, &error), nullptr);
    EXPECT_EQ(error, QCOW2_ERR_UNSUPPORTED);

    fresh();
    patch(file, 72, 1ull << 2, 8); // External data file without a name
    EXPECT_EQ(qcow2_open(file.c_str(), 0, &error), nullptr);
    EXPECT_EQ(error, QCOW2_ERR_DATA_FILE);

    for (const unsigned bit : { 5u, 40u }) {
        SCOPED_TRACE(bit);
        fresh();
        patch(file, 72, 1ull << bit, 8);
        EXPECT_EQ(qcow2_open(file.c_str(), 0, &error), nullptr);
        EXPECT_EQ(error, QCOW2_ERR_UNSUPPORTED);
    }

    fresh();
    patch(file, 72, 1ull << 3, 8); // zstd bit with deflate compression type
    EXPECT_EQ(qcow2_open(file.c_str(), 1, &error), nullptr);
    EXPECT_EQ(error, QCOW2_ERR_CORRUPT);

    fresh();
    patch(file, 4, 1, 4);
    EXPECT_EQ(qcow2_open(file.c_str(), 1, &error), nullptr);
    EXPECT_EQ(error, QCOW2_ERR_UNSUPPORTED);

    fresh();
    patch(file, 20, 22, 4); // 4 MiB clusters
    EXPECT_EQ(qcow2_open(file.c_str(), 1, &error), nullptr);
    EXPECT_EQ(error, QCOW2_ERR_UNSUPPORTED);

    fresh();
    patch(file, 0, 0x514649fa, 4);
    EXPECT_EQ(qcow2_open(file.c_str(), 1, &error), nullptr);
    EXPECT_EQ(error, QCOW2_ERR_NOT_QCOW2);

    fresh();
    patch(file, 24, 1ull << 40, 8); // larger than the L1 table maps
    EXPECT_EQ(qcow2_open(file.c_str(), 1, &error), nullptr);
    EXPECT_EQ(error, QCOW2_ERR_CORRUPT);

    // Corrupt images are readable but not writable.
    {
        fresh();
        patch(file, 72, 1ull << 1, 8);
        qcow2_t *q = qcow2_open(file.c_str(), 0, &error);
        ASSERT_NE(q, nullptr) << qcow2_strerror(error);
        EXPECT_EQ(qcow2_get_read_only_reason(q), QCOW2_RO_CORRUPT);
        uint8_t sector[512] = { 1 };
        EXPECT_EQ(qcow2_write(q, 0, sector, sizeof(sector)), QCOW2_ERR_READ_ONLY);
        EXPECT_EQ(qcow2_read(q, 0, sector, sizeof(sector)), QCOW2_OK);
        EXPECT_EQ(sector[0], 0);
        qcow2_close(q);
    }

    // A dirty image is repaired by a writable open, and left alone by a
    // read-only one.
    {
        fresh();
        patch(file, 72, 1ull << 0, 8);
        qcow2_t *q = qcow2_open(file.c_str(), 1, &error);
        ASSERT_NE(q, nullptr) << qcow2_strerror(error);
        qcow2_close(q);
        EXPECT_EQ(peek(file, 72, 8), 1u);
        q = qcow2_open(file.c_str(), 0, &error);
        ASSERT_NE(q, nullptr) << qcow2_strerror(error);
        EXPECT_EQ(qcow2_get_read_only_reason(q), 0);
        uint8_t sector[512] = { 1 };
        EXPECT_EQ(qcow2_write(q, 0, sector, sizeof(sector)), QCOW2_OK);
        qcow2_close(q);
        EXPECT_EQ(peek(file, 72, 8), 0u);
    }

    // Subclusters with clusters below 16 KiB are invalid.
    fresh();
    std::filesystem::remove(file);
    create(file, 1u << 20, 4096);
    patch(file, 72, 1ull << 4, 8);
    EXPECT_EQ(qcow2_open(file.c_str(), 1, &error), nullptr);
    EXPECT_EQ(error, QCOW2_ERR_CORRUPT);

    // Unknown autoclear bits are cleared by a writable open only.
    fresh();
    patch(file, 88, 0x3, 8);
    qcow2_t *q = qcow2_open(file.c_str(), 1, &error);
    ASSERT_NE(q, nullptr);
    qcow2_close(q);
    EXPECT_EQ(peek(file, 88, 8), 0x3u);
    q = qcow2_open(file.c_str(), 0, &error);
    ASSERT_NE(q, nullptr);
    qcow2_close(q);
    EXPECT_EQ(peek(file, 88, 8), 0u);
}

TEST_F(Qcow2, CorruptMappingIsReportedNotFollowed)
{
    const auto file = path("corrupt.qcow2");
    create(file, 1u << 20);
    int      error = 0;
    qcow2_t *q     = qcow2_open(file.c_str(), 0, &error);
    ASSERT_NE(q, nullptr);
    const auto data = pattern(4096, 5);
    ASSERT_EQ(qcow2_write(q, 0, data.data(), data.size()), QCOW2_OK);
    qcow2_close(q);

    const uint64_t l1_offset = peek(file, 40, 8);
    const uint64_t l1_entry  = peek(file, l1_offset, 8);
    patch(file, l1_offset, l1_entry + 512, 8); // L2 table not cluster aligned

    // An error in the guest's request does not mark the image.
    q = qcow2_open(file.c_str(), 0, &error);
    ASSERT_NE(q, nullptr);
    std::vector<uint8_t> buf(512);
    EXPECT_EQ(qcow2_read(q, 1u << 20, buf.data(), 1), QCOW2_ERR_RANGE);
    EXPECT_EQ(qcow2_get_read_only_reason(q), 0);

    // Corrupt metadata in a writable image marks it corrupt and read-only,
    // so that no write can follow the bad pointer.
    EXPECT_EQ(qcow2_read(q, 0, buf.data(), buf.size()), QCOW2_ERR_CORRUPT);
    EXPECT_EQ(qcow2_get_read_only_reason(q), QCOW2_RO_CORRUPT);
    EXPECT_EQ(qcow2_write(q, 0, buf.data(), buf.size()), QCOW2_ERR_READ_ONLY);
    qcow2_close(q);
    EXPECT_EQ(peek(file, 72, 8) & 2, 2u);

    q = qcow2_open(file.c_str(), 0, &error);
    ASSERT_NE(q, nullptr);
    EXPECT_EQ(qcow2_get_read_only_reason(q), QCOW2_RO_CORRUPT);
    qcow2_close(q);

#ifdef QEMU_IMG
    // Once the pointer is fixed by hand, QEMU's repair clears the bit.
    patch(file, l1_offset, l1_entry, 8);
    EXPECT_EQ(run("check -q -r all " + file), 0) << output("check " + file);
    EXPECT_EQ(peek(file, 72, 8) & 2, 0u);
    EXPECT_EQ(read_all(file), [&] {
        std::vector<uint8_t> model(1u << 20, 0);
        std::copy(data.begin(), data.end(), model.begin());
        return model;
    }());
#endif
}

// Builds deflate-compressed clusters by hand: one that decodes to a full
// cluster and one that decodes to half a cluster, which must be rejected.
TEST_F(Qcow2, CompressedClusterMustDecodeToWholeCluster)
{
    const auto     file    = path("handmade.qcow2");
    const uint32_t cluster = QCOW2_DEFAULT_CLUSTER_SIZE;
    create(file, 1u << 20);
    {
        int      error = 0;
        qcow2_t *q     = qcow2_open(file.c_str(), 0, &error);
        ASSERT_NE(q, nullptr);
        const uint8_t one = 1;
        ASSERT_EQ(qcow2_write(q, 2 * cluster, &one, 1), QCOW2_OK); // allocates the L2 table
        qcow2_close(q);
    }
    const uint64_t l2_offset = peek(file, peek(file, 40, 8), 8) & 0x00fffffffffffe00ull;

    auto deflate_raw = [](const std::vector<uint8_t> &in) {
        std::vector<uint8_t> out(compressBound(static_cast<uLong>(in.size())) + 64);
        z_stream             strm = {};
        EXPECT_EQ(deflateInit2(&strm, Z_BEST_COMPRESSION, Z_DEFLATED, -12, 9, Z_DEFAULT_STRATEGY), Z_OK);
        strm.next_in   = const_cast<Bytef *>(in.data());
        strm.avail_in  = static_cast<uInt>(in.size());
        strm.next_out  = out.data();
        strm.avail_out = static_cast<uInt>(out.size());
        EXPECT_EQ(deflate(&strm, Z_FINISH), Z_STREAM_END);
        out.resize(strm.total_out);
        deflateEnd(&strm);
        return out;
    };

    std::vector<uint8_t> whole(cluster);
    for (size_t i = 0; i < whole.size(); ++i)
        whole[i] = static_cast<uint8_t>(i / 100);
    const std::vector<uint8_t> half(whole.begin(), whole.begin() + cluster / 2);

    // Append both streams; the first one starts mid-sector to exercise the
    // sector arithmetic of compressed descriptors.
    auto           bytes    = read_file(file);
    const uint64_t good_off = bytes.size() + 100;
    const auto     good     = deflate_raw(whole);
    bytes.resize(good_off, 0);
    bytes.insert(bytes.end(), good.begin(), good.end());
    const uint64_t bad_off = (bytes.size() + 511) & ~511ull;
    const auto     bad     = deflate_raw(half);
    bytes.resize(bad_off, 0);
    bytes.insert(bytes.end(), bad.begin(), bad.end());
    bytes.resize((bytes.size() + 511) & ~511ull, 0);
    write_file(file, bytes);

    auto descriptor = [](uint64_t off, size_t len) {
        const uint64_t sectors = ((off & 511) + len + 511) / 512;
        return (1ull << 62) | off | ((sectors - 1) << 54);
    };
    patch(file, l2_offset + 0, descriptor(good_off, good.size()), 8);
    patch(file, l2_offset + 8, descriptor(bad_off, bad.size()), 8);

    int      error = 0;
    qcow2_t *q     = qcow2_open(file.c_str(), 1, &error);
    ASSERT_NE(q, nullptr);
    std::vector<uint8_t> rd(cluster);
    ASSERT_EQ(qcow2_read(q, 0, rd.data(), rd.size()), QCOW2_OK);
    EXPECT_EQ(rd, whole);
    EXPECT_EQ(qcow2_read(q, cluster, rd.data(), 512), QCOW2_ERR_CORRUPT);
    qcow2_close(q);
}

TEST_F(Qcow2, QemuImagesWithEveryRefcountWidth)
{
    REQUIRE_QEMU_IMG();
#ifdef QEMU_IMG
    for (const unsigned bits : { 1u, 2u, 4u, 8u, 16u, 32u, 64u }) {
        SCOPED_TRACE(bits);
        const auto file = path(("rc" + std::to_string(bits) + ".qcow2").c_str());
        ASSERT_EQ(run("create -q -f qcow2 -o cluster_size=4096,refcount_bits=" + std::to_string(bits) + " " + file + " 4M"), 0);

        std::vector<uint8_t> model(4u << 20, 0);
        std::mt19937         rng(bits);
        int                  error = 0;
        qcow2_t             *q     = qcow2_open(file.c_str(), 0, &error);
        ASSERT_NE(q, nullptr) << qcow2_strerror(error);
        for (int i = 0; i < 60; ++i) {
            const uint64_t len = 1 + rng() % 20000, off = rng() % (model.size() - len);
            const auto     d   = pattern(len, rng());
            ASSERT_EQ(qcow2_write(q, off, d.data(), len), QCOW2_OK);
            std::copy(d.begin(), d.end(), model.begin() + static_cast<std::ptrdiff_t>(off));
        }
        qcow2_close(q);
        expect_clean(file);
        EXPECT_EQ(qemu_contents(file), model);
    }
#endif
}

TEST_F(Qcow2, QemuCompressedImages)
{
    REQUIRE_QEMU_IMG();
#ifdef QEMU_IMG
    // Compressible data with some incompressible clusters.
    std::vector<uint8_t> raw(3u << 20);
    for (size_t i = 0; i < raw.size(); ++i)
        raw[i] = static_cast<uint8_t>((i / 512) * 7 + (i % 13));
    const auto noise = pattern(200000, 9);
    std::copy(noise.begin(), noise.end(), raw.begin() + 500000);
    const auto raw_file = path("src.raw");
    write_file(raw_file, raw);

    for (const char *type : { "zlib", "zstd" }) {
        SCOPED_TRACE(type);
        const auto file = path((std::string("compressed-") + type + ".qcow2").c_str());
        ASSERT_EQ(run("convert -q -c -O qcow2 -o compression_type=" + std::string(type) + " " + raw_file + " " + file), 0);
        ASSERT_NE(output("info " + file).find(std::string("compression type: ") + type), std::string::npos);

        EXPECT_EQ(read_all(file), raw);

        // Partial writes into compressed clusters copy them out and release
        // the compressed extents.
        auto     model = raw;
        int      error = 0;
        qcow2_t *q     = qcow2_open(file.c_str(), 0, &error);
        ASSERT_NE(q, nullptr) << qcow2_strerror(error);
        const auto d = pattern(3000, 10);
        for (const uint64_t off : { 100ull, 65536ull * 5 + 4000, 600000ull }) {
            ASSERT_EQ(qcow2_write(q, off, d.data(), d.size()), QCOW2_OK);
            std::copy(d.begin(), d.end(), model.begin() + static_cast<std::ptrdiff_t>(off));
        }
        ASSERT_EQ(qcow2_write_zeroes(q, 65536 * 10, 65536 * 2), QCOW2_OK);
        std::fill_n(model.begin() + 65536 * 10, 65536 * 2, 0);
        EXPECT_EQ(read_all(q), model);
        qcow2_close(q);

        expect_clean(file);
        EXPECT_EQ(qemu_contents(file), model);
    }
#endif
}

TEST_F(Qcow2, InternalSnapshotsKeepTheirContents)
{
    REQUIRE_QEMU_IMG();
#ifdef QEMU_IMG
    const auto file = path("snap.qcow2");
    ASSERT_EQ(run("create -q -f qcow2 -o cluster_size=4096 " + file + " 2M"), 0);

    const auto before = pattern(2u << 20, 31);
    int        error  = 0;
    qcow2_t   *q      = qcow2_open(file.c_str(), 0, &error);
    ASSERT_NE(q, nullptr) << qcow2_strerror(error);
    ASSERT_EQ(qcow2_write(q, 0, before.data(), before.size()), QCOW2_OK);
    qcow2_close(q);
    ASSERT_EQ(run("snapshot -c first " + file), 0);

    // Shared L2 tables and data clusters must be copied, not overwritten.
    auto after = before;
    q          = qcow2_open(file.c_str(), 0, &error);
    ASSERT_NE(q, nullptr) << qcow2_strerror(error);
    EXPECT_EQ(qcow2_get_snapshot_count(q), 1u);
    const auto d = pattern(10000, 32);
    for (const uint64_t off : { 0ull, 123456ull, 1500000ull }) {
        ASSERT_EQ(qcow2_write(q, off, d.data(), d.size()), QCOW2_OK);
        std::copy(d.begin(), d.end(), after.begin() + static_cast<std::ptrdiff_t>(off));
    }
    ASSERT_EQ(qcow2_write_zeroes(q, 4096 * 100, 4096 * 3), QCOW2_OK);
    std::fill_n(after.begin() + 4096 * 100, 4096 * 3, 0);
    qcow2_close(q);

    expect_clean(file);
    EXPECT_EQ(qemu_contents(file), after);
    ASSERT_EQ(run("snapshot -a first " + file), 0);
    EXPECT_EQ(qemu_contents(file), before);
    EXPECT_EQ(read_all(file), before);
#endif
}

TEST_F(Qcow2, QemuBackingChainsAndVersion2Images)
{
    REQUIRE_QEMU_IMG();
#ifdef QEMU_IMG
    const auto base = path("v2base.qcow2");
    const auto top  = path("v2top.qcow2");
    const auto data = pattern(1u << 20, 41);
    ASSERT_EQ(run("create -q -f qcow2 -o compat=0.10 " + base + " 1M"), 0);
    {
        int      error = 0;
        qcow2_t *q     = qcow2_open(base.c_str(), 0, &error);
        ASSERT_NE(q, nullptr) << qcow2_strerror(error);
        EXPECT_EQ(qcow2_get_version(q), 2);
        ASSERT_EQ(qcow2_write(q, 0, data.data(), data.size()), QCOW2_OK);
        qcow2_close(q);
    }
    expect_clean(base);
    ASSERT_EQ(run("create -q -f qcow2 -o compat=0.10 -b v2base.qcow2 -F qcow2 " + top), 0);

    // Version 2 has no zero clusters: zeroes over backing data are written.
    auto     model = data;
    int      error = 0;
    qcow2_t *q     = qcow2_open(top.c_str(), 0, &error);
    ASSERT_NE(q, nullptr) << qcow2_strerror(error);
    ASSERT_EQ(qcow2_write_zeroes(q, 65536, 65536 + 1000), QCOW2_OK);
    std::fill_n(model.begin() + 65536, 65536 + 1000, 0);
    EXPECT_EQ(read_all(q), model);
    qcow2_close(q);

    expect_clean(top);
    EXPECT_EQ(qemu_contents(top), model);
#endif
}

// The hard disk image layer on top of the backend.

void
set_disk(int id, const std::string &file, uint32_t c, uint32_t h, uint32_t s)
{
    ASSERT_LT(file.size(), sizeof(hdd[id].fn));
    std::memcpy(hdd[id].fn, file.c_str(), file.size() + 1);
    hdd[id].tracks = c;
    hdd[id].hpc    = h;
    hdd[id].spt    = s;
}

// QEMU with lazy refcounts that dies leaves the dirty bit and a data
// cluster without a reference count; writing could reuse that cluster. A
// writable open rebuilds the reference counts first.
TEST_F(Qcow2, QemuDirtyImageIsRepaired)
{
#if !defined(QEMU_IMG) || !defined(QEMU_IO)
    GTEST_SKIP() << "qemu-img or qemu-io is not installed";
#else
    const auto file = path("dirty.qcow2");
    ASSERT_EQ(run("create -q -f qcow2 -o lazy_refcounts=on " + file + " 1M"), 0);
    const std::string cmd = std::string(QEMU_IO) + " -c 'write -P 0x5a 0 512' -c 'sigraise 9' " + file + " >/dev/null 2>&1";
    (void) std::system(cmd.c_str());
    ASSERT_EQ(peek(file, 72, 8) & 1, 1u) << "qemu-io did not leave the image dirty";
    ASSERT_NE(run("check -q " + file), 0) << "The refcounts were expected to be stale";

    const auto copy = path("dirty-copy.qcow2");
    std::filesystem::copy_file(file, copy);

    // Read-only: readable as it is, and untouched.
    int      error = 0;
    qcow2_t *q     = qcow2_open(file.c_str(), 1, &error);
    ASSERT_NE(q, nullptr) << qcow2_strerror(error);
    qcow2_check_result_t result = {};
    ASSERT_EQ(qcow2_check(q, 0, &result), QCOW2_OK);
    EXPECT_GT(result.corruptions, 0u);
    qcow2_close(q);
    EXPECT_EQ(peek(file, 72, 8) & 1, 1u);

    q = qcow2_open(file.c_str(), 0, &error);
    ASSERT_NE(q, nullptr) << qcow2_strerror(error);
    EXPECT_EQ(qcow2_get_read_only_reason(q), 0);
    EXPECT_EQ(peek(file, 72, 8) & 1, 0u);
    std::vector<uint8_t> sector(512);
    ASSERT_EQ(qcow2_read(q, 0, sector.data(), sector.size()), QCOW2_OK);
    EXPECT_TRUE(std::all_of(sector.begin(), sector.end(), [](uint8_t b) { return b == 0x5a; }));
    // New data must not land on the cluster that had no reference count.
    const auto more = pattern(65536 * 3, 77);
    ASSERT_EQ(qcow2_write(q, 65536, more.data(), more.size()), QCOW2_OK);
    ASSERT_EQ(qcow2_read(q, 0, sector.data(), sector.size()), QCOW2_OK);
    EXPECT_TRUE(std::all_of(sector.begin(), sector.end(), [](uint8_t b) { return b == 0x5a; }));
    qcow2_close(q);
    expect_clean(file);
    auto model = qemu_contents(file);
    EXPECT_TRUE(std::equal(more.begin(), more.end(), model.begin() + 65536));
    EXPECT_EQ(model[0], 0x5a);

    // Through the image layer the repaired disk is writable.
    set_disk(0, copy, 2, 16, 32);
    ASSERT_EQ(hdd_image_load(0), 1);
    EXPECT_EQ(hdd_image_get_type(0), HDD_IMAGE_QCOW2);
    EXPECT_EQ(hdd_image_is_read_only(0), 0);
    hdd_image_close(0);
    expect_clean(copy);
#endif
}

TEST_F(Qcow2, HddImageCreateProbeLoadAndSectorIo)
{
    const auto file = path("disk.qcow2");

    hdd_image_create_params_t params = {};
    params.path                      = file.c_str();
    params.format                    = IMG_FMT_QCOW2;
    params.cylinders                 = 20;
    params.heads                     = 16;
    params.spt                       = 63;
    params.sector_size               = 512;
    ASSERT_EQ(hdd_image_create(&params), HDD_IMAGE_OK);

    hdd_image_info_t info = {};
    ASSERT_EQ(hdd_image_probe(file.c_str(), &info), HDD_IMAGE_OK);
    EXPECT_EQ(info.type, HDD_IMAGE_QCOW2);
    EXPECT_EQ(info.sector_size, 512u);
    EXPECT_EQ(info.size_bytes, 20u * 16u * 63u * 512u);
    EXPECT_EQ(info.cylinders, 20u);
    EXPECT_EQ(info.heads, 16u);
    EXPECT_EQ(info.spt, 63u);

    set_disk(0, file, 20, 16, 63);
    ASSERT_EQ(hdd_image_load(0), 1);
    EXPECT_EQ(hdd_image_get_type(0), HDD_IMAGE_QCOW2);
    EXPECT_EQ(hdd_image_get_last_sector(0), 20u * 16u * 63u - 1u);
    EXPECT_EQ(hdd_image_is_read_only(0), 0);

    const auto d = pattern(512 * 300, 51);
    ASSERT_EQ(hdd_image_write(0, 1000, 300, const_cast<uint8_t *>(d.data())), 0);
    std::vector<uint8_t> rd(d.size());
    ASSERT_EQ(hdd_image_read(0, 1000, 300, rd.data()), 0);
    EXPECT_EQ(rd, d);
    EXPECT_EQ(hdd_image_get_pos(0), 1300u);
    ASSERT_EQ(hdd_image_zero(0, 1100, 50), 0);
    ASSERT_EQ(hdd_image_read(0, 1100, 50, rd.data()), 0);
    EXPECT_TRUE(std::all_of(rd.begin(), rd.begin() + 50 * 512, [](uint8_t b) { return b == 0; }));
    EXPECT_EQ(hdd_image_read_ex(0, hdd_image_get_last_sector(0), 2, rd.data()), 1) << "Partial transfer at the end";
    hdd_image_close(0);

    auto expected = std::vector<uint8_t>(20u * 16u * 63u * 512u, 0);
    std::copy(d.begin(), d.end(), expected.begin() + 1000 * 512);
    std::fill_n(expected.begin() + 1100 * 512, 50 * 512, 0);
    EXPECT_EQ(read_all(file), expected);
#ifdef QEMU_IMG
    expect_clean(file);
#endif
}

TEST_F(Qcow2, HddImageGrowsForLargerGeometryAndHonoursWriteProtect)
{
    const auto file = path("grow.qcow2");
    create(file, 10u * 16u * 63u * 512u);

    set_disk(0, file, 30, 16, 63);
    ASSERT_EQ(hdd_image_load(0), 1);
    EXPECT_EQ(hdd_image_get_last_sector(0), 30u * 16u * 63u - 1u);
    hdd_image_close(0);
    EXPECT_EQ(read_all(file).size(), 30u * 16u * 63u * 512u);

    // A write-protected disk keeps the image's size and refuses writes.
    std::memset(hdd, 0, sizeof(hdd));
    set_disk(0, file, 40, 16, 63);
    hdd[0].wp = 1;
    ASSERT_EQ(hdd_image_load(0), 1);
    EXPECT_EQ(hdd_image_get_last_sector(0), 30u * 16u * 63u - 1u);
    EXPECT_EQ(hdd[0].tracks, 30u);
    uint8_t sector[512] = { 0 };
    EXPECT_EQ(hdd_image_write(0, 0, 1, sector), -1);
    hdd_image_close(0);
}

TEST_F(Qcow2, HddImageCreatesMissingImagesAndDifferencingImages)
{
    const auto file = path("auto.qcow2");
    set_disk(0, file, 8, 16, 63);
    ASSERT_EQ(hdd_image_load(0), 1);
    EXPECT_EQ(hdd_image_get_type(0), HDD_IMAGE_QCOW2);
    const auto d = pattern(512 * 8, 61);
    ASSERT_EQ(hdd_image_write(0, 0, 8, const_cast<uint8_t *>(d.data())), 0);
    hdd_image_close(0);
    EXPECT_TRUE(qcow2_file_is_qcow2(file.c_str()));

    // A differencing image next to its parent names it relatively.
    const auto child = path("child.qcow2");
    hdd_image_create_params_t params = {};
    params.path                      = child.c_str();
    params.format                    = IMG_FMT_QCOW2_DIFF;
    params.vhd_parent                = file.c_str();
    params.sector_size               = 512;
    ASSERT_EQ(hdd_image_create(&params), HDD_IMAGE_OK);
    EXPECT_EQ(params.cylinders, 8u);
    EXPECT_EQ(params.heads, 16u);
    EXPECT_EQ(params.spt, 63u);
    {
        int      error = 0;
        qcow2_t *q     = qcow2_open(child.c_str(), 1, &error);
        ASSERT_NE(q, nullptr);
        EXPECT_STREQ(qcow2_get_backing_name(q), "auto.qcow2");
        qcow2_close(q);
    }

    std::memset(hdd, 0, sizeof(hdd));
    set_disk(0, child, 8, 16, 63);
    ASSERT_EQ(hdd_image_load(0), 1);
    EXPECT_EQ(std::string(hdd[0].vhd_parent), file);
    std::vector<uint8_t> rd(d.size());
    ASSERT_EQ(hdd_image_read(0, 0, 8, rd.data()), 0);
    EXPECT_EQ(rd, d);
    hdd_image_close(0);

    // A missing child is recreated on top of the remembered parent.
    std::filesystem::remove(child);
    ASSERT_EQ(hdd_image_load(0), 1);
    std::fill(rd.begin(), rd.end(), 0);
    ASSERT_EQ(hdd_image_read(0, 0, 8, rd.data()), 0);
    EXPECT_EQ(rd, d);
    hdd_image_close(0);

    // Containers with headers of their own cannot be backing files.
    const auto vhd_parent = path("parent.vhd");
    write_file(vhd_parent, pattern(4096, 62));
    const auto bad    = path("bad.qcow2");
    params.path       = bad.c_str();
    params.vhd_parent = vhd_parent.c_str();
    EXPECT_EQ(hdd_image_create(&params), HDD_IMAGE_ERR_UNSUPPORTED);
}

TEST_F(Qcow2, HddImageDetectsQcow2ByExtensionOnly)
{
    // A guest can write a QCOW2 header into a raw disk; the host must keep
    // treating that file as raw.
    const auto real = path("real.qcow2");
    create(real, 1u << 20);
    const auto disguised = path("disk.img");
    std::filesystem::copy_file(real, disguised);

    hdd_image_info_t info = {};
    ASSERT_EQ(hdd_image_probe(disguised.c_str(), &info), HDD_IMAGE_OK);
    EXPECT_EQ(info.type, HDD_IMAGE_RAW);
    ASSERT_EQ(hdd_image_probe(real.c_str(), &info), HDD_IMAGE_OK);
    EXPECT_EQ(info.type, HDD_IMAGE_QCOW2);
    EXPECT_FALSE(image_is_qcow2(disguised.c_str(), 1));
}

TEST_F(Qcow2, HddImageRefusesUnsupportedImagesWithoutCrashing)
{
    const auto file = path("encrypted.qcow2");
    create(file, 1u << 20);
    patch(file, 32, 2, 4); // LUKS

    hdd_image_info_t info = {};
    EXPECT_EQ(hdd_image_probe(file.c_str(), &info), HDD_IMAGE_ERR_UNSUPPORTED);

    set_disk(0, file, 2, 16, 63);
    hdd[0].bus_type = HDD_BUS_IDE;
    EXPECT_EQ(hdd_image_load(0), 1);
    EXPECT_EQ(hdd[0].fn[0], '\0') << "A disk that cannot be opened is detached";
}

} // namespace
