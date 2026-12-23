// Shared fixture of the QCOW2 tests: temporary directory, file helpers and
// the QEMU tools when they are installed.
#ifndef QCOW2_FIXTURE_HPP
#define QCOW2_FIXTURE_HPP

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
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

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

    // Images that the backend opens but does not create, made from closed
    // images that create() wrote (version 3, 16-bit reference counts).

    static uint64_t get_be(const std::vector<uint8_t> &img, uint64_t offset, unsigned bytes)
    {
        uint64_t value = 0;
        for (unsigned i = 0; i < bytes; ++i)
            value = (value << 8) | img.at(offset + i);
        return value;
    }

    static void put_be(std::vector<uint8_t> &img, uint64_t offset, uint64_t value, unsigned bytes)
    {
        for (unsigned i = 0; i < bytes; ++i)
            img.at(offset + i) = static_cast<uint8_t>(value >> (8 * (bytes - 1 - i)));
    }

    // Adds zeroed clusters with one reference each to the end of the image.
    static uint64_t append_clusters(std::vector<uint8_t> &img, uint64_t count)
    {
        const uint64_t cs    = 1ull << get_be(img, 20, 4);
        const uint64_t first = (img.size() + cs - 1) / cs;
        const uint64_t block = get_be(img, get_be(img, 48, 8), 8);
        img.resize((first + count) * cs, 0);
        for (uint64_t i = first; i < first + count; ++i) {
            if (i >= cs / 2)
                throw std::out_of_range("the first refcount block does not cover the cluster");
            put_be(img, block + i * 2, 1, 2);
        }
        return first * cs;
    }

    // As `qemu-img create -o compat=0.10`: a 72-byte header, followed by the
    // backing format extension if there is one.
    static void make_version2(const std::string &file)
    {
        auto                 img  = read_file(file);
        const uint64_t       ext  = get_be(img, 100, 4);
        const bool           keep = get_be(img, ext, 4) == 0xe2792aca;
        const uint64_t       len  = keep ? 8 + ((get_be(img, ext + 4, 4) + 7) & ~7ull) : 0;
        const uint64_t       end  = get_be(img, 8, 8) ? get_be(img, 8, 8) : 1ull << get_be(img, 20, 4);
        std::vector<uint8_t> format(img.begin() + static_cast<std::ptrdiff_t>(ext),
                                    img.begin() + static_cast<std::ptrdiff_t>(ext + len));
        std::fill(img.begin() + 72, img.begin() + static_cast<std::ptrdiff_t>(end), 0);
        std::copy(format.begin(), format.end(), img.begin() + 72);
        put_be(img, 4, 2, 4);
        write_file(file, img);
    }

    // Allocates every L2 table of an empty image up front.
    static void preallocate_l2_tables(const std::string &file)
    {
        auto           img    = read_file(file);
        const uint64_t cs     = 1ull << get_be(img, 20, 4);
        const uint64_t count  = get_be(img, 36, 4);
        const uint64_t l1     = get_be(img, 40, 8);
        const uint64_t tables = append_clusters(img, count);
        for (uint64_t i = 0; i < count; ++i)
            put_be(img, l1 + i * 8, (tables + i * cs) | (1ull << 63), 8);
        write_file(file, img);
    }

    struct NewBitmap {
        const char *name;
        unsigned    granularity_bits;
        bool        enabled;
    };

    // Gives an image without a backing file empty persistent bitmaps, as
    // `qemu-img bitmap --add` does.
    static void add_bitmaps(const std::string &file, const std::vector<NewBitmap> &bitmaps)
    {
        auto           img  = read_file(file);
        const uint64_t cs   = 1ull << get_be(img, 20, 4);
        const uint64_t size = get_be(img, 24, 8);
        const uint64_t dir  = append_clusters(img, 1);
        uint64_t       pos  = dir;
        for (const auto &b : bitmaps) {
            const uint64_t    bits    = (size + (1ull << b.granularity_bits) - 1) >> b.granularity_bits;
            const uint64_t    entries = (bits + cs * 8 - 1) / (cs * 8);
            const uint64_t    table   = append_clusters(img, (entries * 8 + cs - 1) / cs);
            const std::string name    = b.name;
            put_be(img, pos, table, 8);
            put_be(img, pos + 8, entries, 4);
            put_be(img, pos + 12, b.enabled ? 2 : 0, 4);
            img.at(pos + 16) = 1; // dirty tracking
            img.at(pos + 17) = static_cast<uint8_t>(b.granularity_bits);
            put_be(img, pos + 18, name.size(), 2);
            std::copy(name.begin(), name.end(), img.begin() + static_cast<std::ptrdiff_t>(pos + 24));
            pos += (24 + name.size() + 7) & ~7ull;
        }
        uint64_t ext = get_be(img, 100, 4);
        while (get_be(img, ext, 4))
            ext += 8 + ((get_be(img, ext + 4, 4) + 7) & ~7ull);
        put_be(img, ext, 0x23852875, 4);
        put_be(img, ext + 4, 24, 4);
        put_be(img, ext + 8, bitmaps.size(), 4);
        put_be(img, ext + 16, pos - dir, 8);
        put_be(img, ext + 24, dir, 8);
        put_be(img, 88, get_be(img, 88, 8) | 1, 8);
        write_file(file, img);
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

inline void
set_disk(int id, const std::string &file, uint32_t c, uint32_t h, uint32_t s)
{
    ASSERT_LT(file.size(), sizeof(hdd[id].fn));
    std::memcpy(hdd[id].fn, file.c_str(), file.size() + 1);
    hdd[id].tracks = c;
    hdd[id].hpc    = h;
    hdd[id].spt    = s;
}

} // namespace

#endif
