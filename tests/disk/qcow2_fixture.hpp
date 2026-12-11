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
