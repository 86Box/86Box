// Tests of the QCOW2 features beyond plain reading and writing: snapshots,
// repair, corruption marking, subclusters, external data files, discard and
// free space, compressed writes, durability, dirty bitmaps, VHD parents,
// commit, relink and creation options. Where QEMU's tools are
// installed, every image written here must pass `qemu-img check` and read
// back identically through QEMU.

#include "qcow2_fixture.hpp"

#include <map>
#include <regex>
#include <sys/stat.h>

extern "C" {
#include "../../src/disk/minivhd/minivhd.h"
extern int qcow2_test_writes_left;
extern int qcow2_test_syncs;
extern int qcow2_test_punches;
extern int qcow2_test_unsynced_punches;
}

namespace {

class Qcow2Features : public Qcow2 {
protected:
    qcow2_t *open_rw(const std::string &file)
    {
        int      error = 0;
        qcow2_t *q     = qcow2_open(file.c_str(), 0, &error);
        EXPECT_NE(q, nullptr) << file << ": " << qcow2_strerror(error);
        return q;
    }

    static void write(qcow2_t *q, std::vector<uint8_t> &model, uint64_t offset, const std::vector<uint8_t> &data)
    {
        ASSERT_EQ(qcow2_write(q, offset, data.data(), data.size()), QCOW2_OK);
        std::copy(data.begin(), data.end(), model.begin() + static_cast<std::ptrdiff_t>(offset));
    }

    // 86Box's own check: no corruption, and no leak unless allowed.
    static void self_check(qcow2_t *q, bool leaks_allowed = false)
    {
        qcow2_check_result_t r = {};
        ASSERT_EQ(qcow2_check(q, 0, &r), QCOW2_OK);
        EXPECT_EQ(r.corruptions, 0u);
        if (!leaks_allowed) {
            EXPECT_EQ(r.leaks, 0u);
        }
    }

    static void self_check(const std::string &file, bool leaks_allowed = false)
    {
        int      error = 0;
        qcow2_t *q     = qcow2_open(file.c_str(), 1, &error);
        ASSERT_NE(q, nullptr) << qcow2_strerror(error);
        self_check(q, leaks_allowed);
        qcow2_close(q);
    }

    static uint64_t file_size(const std::string &file) { return std::filesystem::file_size(file); }

#ifdef QEMU_IMG
    // Runs qemu-img in the test directory, so that relative names stay bare.
    int run_here(const std::string &args) { return run_sh("cd '" + directory.string() + "' && " + QEMU_IMG + " " + args); }

    static int run_sh(const std::string &cmd)
    {
        const int rc = std::system((cmd + " >/dev/null 2>&1").c_str());
        return WIFEXITED(rc) ? WEXITSTATUS(rc) : -1;
    }

    // Exit status of qemu-img check: 0 clean, 3 leaks only.
    static int check_status(const std::string &file) { return run("check -q " + file); }
#endif
};

#ifdef QEMU_IO
#    define REQUIRE_QEMU_IO()
#else
#    define REQUIRE_QEMU_IO() GTEST_SKIP() << "qemu-io is not installed"
#endif

// Snapshots.

TEST_F(Qcow2Features, SnapshotsTakeRevertDelete)
{
    const auto file = path("snaps.qcow2");
    create(file, 2u << 20, 4096);

    std::vector<uint8_t> model(2u << 20, 0);
    qcow2_t             *q = open_rw(file);
    ASSERT_NE(q, nullptr);
    write(q, model, 0, pattern(1u << 20, 1));
    const auto first = model;

    ASSERT_EQ(qcow2_snapshot_create(q, "first"), QCOW2_OK);
    EXPECT_EQ(qcow2_snapshot_create(q, "first"), QCOW2_ERR_INVALID_PARAM) << "names are unique";
    self_check(q);
    write(q, model, 4096 * 3, pattern(5000, 2));
    write(q, model, 1500000, pattern(70000, 3));
    ASSERT_EQ(qcow2_write_zeroes(q, 4096 * 40, 4096 * 2), QCOW2_OK);
    std::fill_n(model.begin() + 4096 * 40, 4096 * 2, 0);
    const auto second = model;
    ASSERT_EQ(qcow2_snapshot_create(q, "second"), QCOW2_OK);
    write(q, model, 0, pattern(9000, 4));
    self_check(q);

    ASSERT_EQ(qcow2_snapshot_count(q), 2);
    qcow2_snapshot_info_t info = {};
    ASSERT_EQ(qcow2_snapshot_get(q, 0, &info), QCOW2_OK);
    EXPECT_STREQ(info.id, "1");
    EXPECT_STREQ(info.name, "first");
    EXPECT_EQ(info.disk_size, 2u << 20);
    EXPECT_GT(info.date_sec, 0u);
    ASSERT_EQ(qcow2_snapshot_get(q, 1, &info), QCOW2_OK);
    EXPECT_STREQ(info.id, "2");
    qcow2_close(q);

#ifdef QEMU_IMG
    expect_clean(file);
    const auto list = output("snapshot -l " + file);
    EXPECT_NE(list.find("first"), std::string::npos) << list;
    EXPECT_NE(list.find("second"), std::string::npos) << list;
    EXPECT_EQ(qemu_contents(file), model);
#endif

    q = open_rw(file);
    ASSERT_NE(q, nullptr);
    EXPECT_EQ(qcow2_snapshot_revert(q, "nonesuch"), QCOW2_ERR_NOT_FOUND);
    ASSERT_EQ(qcow2_snapshot_revert(q, "1"), QCOW2_OK); // by ID
    EXPECT_EQ(read_all(q), first);
    self_check(q);
    write(q, model = first, 70000, pattern(3000, 5));
    ASSERT_EQ(qcow2_snapshot_revert(q, "second"), QCOW2_OK);
    EXPECT_EQ(read_all(q), second);
    ASSERT_EQ(qcow2_snapshot_delete(q, "first"), QCOW2_OK);
    self_check(q);
    EXPECT_EQ(read_all(q), second);
    qcow2_close(q);

#ifdef QEMU_IMG
    expect_clean(file);
    EXPECT_EQ(qemu_contents(file), second);
    ASSERT_EQ(run("snapshot -a second " + file), 0);
    EXPECT_EQ(qemu_contents(file), second);
#endif

    // Deleting the last snapshot clears the header fields; the freed space
    // is reused.
    q = open_rw(file);
    ASSERT_NE(q, nullptr);
    ASSERT_EQ(qcow2_snapshot_delete(q, "second"), QCOW2_OK);
    EXPECT_EQ(qcow2_snapshot_count(q), 0);
    self_check(q);
    qcow2_close(q);
    EXPECT_EQ(peek(file, 60, 4), 0u);
    EXPECT_EQ(peek(file, 64, 8), 0u);
    EXPECT_EQ(read_all(file), second);
#ifdef QEMU_IMG
    expect_clean(file);
#endif
}

TEST_F(Qcow2Features, QemuSnapshotsRevertedAndDeletedHere)
{
    REQUIRE_QEMU_IMG();
#ifdef QEMU_IMG
    const auto file = path("qsnap.qcow2");
    ASSERT_EQ(run("create -q -f qcow2 -o cluster_size=4096 " + file + " 1M"), 0);
    std::vector<uint8_t> model(1u << 20, 0);
    qcow2_t             *q = open_rw(file);
    ASSERT_NE(q, nullptr);
    write(q, model, 0, pattern(600000, 11));
    qcow2_close(q);
    const auto before = model;
    ASSERT_EQ(run("snapshot -c qemu " + file), 0);

    q = open_rw(file);
    ASSERT_NE(q, nullptr);
    write(q, model, 1000, pattern(300000, 12));
    ASSERT_EQ(qcow2_snapshot_revert(q, "qemu"), QCOW2_OK);
    EXPECT_EQ(read_all(q), before);
    ASSERT_EQ(qcow2_snapshot_delete(q, "qemu"), QCOW2_OK);
    qcow2_close(q);
    expect_clean(file);
    EXPECT_EQ(qemu_contents(file), before);
    EXPECT_EQ(output("snapshot -l " + file).find("qemu"), std::string::npos);
#endif
}

TEST_F(Qcow2Features, SnapshotsKeepTheirSizeWhenTheImageGrowsOrShrinks)
{
    const auto file = path("sizes.qcow2");
    create(file, 1u << 20, 4096);
    std::vector<uint8_t> model(1u << 20, 0);
    qcow2_t             *q = open_rw(file);
    ASSERT_NE(q, nullptr);
    write(q, model, 0, pattern(1u << 20, 21));
    const auto small = model;
    ASSERT_EQ(qcow2_snapshot_create(q, "small"), QCOW2_OK);

    ASSERT_EQ(qcow2_grow(q, 3u << 20), QCOW2_OK);
    model.resize(3u << 20, 0);
    write(q, model, (2u << 20) + 5, pattern(100000, 22));
    ASSERT_EQ(qcow2_snapshot_create(q, "large"), QCOW2_OK);
    const auto large = model;
    self_check(q);

    ASSERT_EQ(qcow2_snapshot_revert(q, "small"), QCOW2_OK);
    EXPECT_EQ(qcow2_get_size(q), 1u << 20);
    EXPECT_EQ(read_all(q), small);
    ASSERT_EQ(qcow2_snapshot_revert(q, "large"), QCOW2_OK);
    EXPECT_EQ(qcow2_get_size(q), 3u << 20);
    EXPECT_EQ(read_all(q), large);

    ASSERT_EQ(qcow2_shrink(q, 2u << 20), QCOW2_OK);
    EXPECT_EQ(read_all(q), std::vector<uint8_t>(large.begin(), large.begin() + (2u << 20)));
    self_check(q);
    qcow2_close(q);

#ifdef QEMU_IMG
    expect_clean(file);
    ASSERT_EQ(run("snapshot -a small " + file), 0);
    EXPECT_EQ(qemu_contents(file), small);
#endif
}

// Every interrupted snapshot operation leaves an image that has at most
// leaks and holds either the old or the new state.
TEST_F(Qcow2Features, InterruptedSnapshotOperationsLeaveConsistentImages)
{
    const auto base = path("fault-base.qcow2");
    create(base, 512u << 10, 4096);
    std::vector<uint8_t> model(512u << 10, 0);
    {
        qcow2_t *q = open_rw(base);
        ASSERT_NE(q, nullptr);
        write(q, model, 0, pattern(300000, 31));
        ASSERT_EQ(qcow2_snapshot_create(q, "s"), QCOW2_OK);
        write(q, model, 5000, pattern(20000, 32));
        qcow2_close(q);
    }
    const auto snap_state = [&] {
        auto m = model;
        auto p = pattern(300000, 31);
        std::fill(m.begin(), m.end(), 0);
        std::copy(p.begin(), p.end(), m.begin());
        return m;
    }();

    enum { TAKE, REVERT, DELETE };
    for (const int op : { TAKE, REVERT, DELETE }) {
        SCOPED_TRACE(op);
        bool done = false;
        for (int n = 0; !done && (n < 5000); ++n) {
            const auto file = path("fault.qcow2");
            std::filesystem::remove(file);
            std::filesystem::copy_file(base, file);
            qcow2_t *q = open_rw(file);
            ASSERT_NE(q, nullptr);
            qcow2_test_writes_left = n;
            int ret                = QCOW2_OK;
            switch (op) {
                case TAKE:
                    ret = qcow2_snapshot_create(q, "t");
                    break;
                case REVERT:
                    ret = qcow2_snapshot_revert(q, "s");
                    break;
                default:
                    ret = qcow2_snapshot_delete(q, "s");
                    break;
            }
            qcow2_test_writes_left = -1;
            done                   = (ret == QCOW2_OK);
            qcow2_close(q);

            SCOPED_TRACE(n);
            // Either consistent but for leaks, or still dirty: then the next
            // writable open repairs it.
            if (peek(file, 72, 8) & 1) {
                qcow2_t *r = open_rw(file);
                ASSERT_NE(r, nullptr);
                EXPECT_EQ(qcow2_get_read_only_reason(r), 0);
                qcow2_close(r);
                EXPECT_EQ(peek(file, 72, 8) & 1, 0u);
                self_check(file);
            } else
                self_check(file, true);
            const auto now = read_all(file);
            if (op == REVERT) {
                EXPECT_TRUE((now == model) || (now == snap_state));
            } else {
                EXPECT_EQ(now, model);
            }
            if (::testing::Test::HasFailure())
                return;
        }
        EXPECT_TRUE(done);
    }
}

// Repair of stale reference counts.

TEST_F(Qcow2Features, StaleReferenceCountsAreRebuilt)
{
    const auto file = path("stale.qcow2");
    create(file, 1u << 20, 4096);
    std::vector<uint8_t> model(1u << 20, 0);
    qcow2_t             *q = open_rw(file);
    ASSERT_NE(q, nullptr);
    write(q, model, 0, pattern(200000, 41));
    ASSERT_EQ(qcow2_snapshot_create(q, "s"), QCOW2_OK);
    write(q, model, 8192, pattern(4096, 42));
    qcow2_close(q);

    // Zero every reference count and set the dirty bit.
    const uint64_t rt  = peek(file, 48, 8);
    const uint64_t rb0 = peek(file, rt, 8);
    std::vector<uint8_t> zeroes(4096, 0);
    {
        auto bytes = read_file(file);
        std::copy(zeroes.begin(), zeroes.end(), bytes.begin() + static_cast<std::ptrdiff_t>(rb0));
        write_file(file, bytes);
    }
    patch(file, 72, 1, 8);

    q = open_rw(file);
    ASSERT_NE(q, nullptr);
    EXPECT_EQ(qcow2_get_read_only_reason(q), 0);
    self_check(q);
    EXPECT_EQ(read_all(q), model);
    ASSERT_EQ(qcow2_snapshot_revert(q, "s"), QCOW2_OK);
    qcow2_close(q);
#ifdef QEMU_IMG
    expect_clean(file);
#endif
}

TEST_F(Qcow2Features, InterruptedRepairIsRetried)
{
    const auto base = path("repair-base.qcow2");
    create(base, 512u << 10, 4096);
    std::vector<uint8_t> model(512u << 10, 0);
    {
        qcow2_t *q = open_rw(base);
        ASSERT_NE(q, nullptr);
        write(q, model, 0, pattern(200000, 43));
        qcow2_close(q);
    }
    // A data cluster without its reference.
    const uint64_t rb0 = peek(base, peek(base, 48, 8), 8);
    patch(base, rb0 + 2 * 20, 0, 2);
    patch(base, 72, 1, 8);

    bool repaired = false;
    for (int n = 0; !repaired && (n < 2000); ++n) {
        SCOPED_TRACE(n);
        const auto file = path("repair.qcow2");
        std::filesystem::remove(file);
        std::filesystem::copy_file(base, file);
        qcow2_test_writes_left = n;
        int      error         = 0;
        qcow2_t *q             = qcow2_open(file.c_str(), 0, &error);
        qcow2_test_writes_left = -1;
        if (q) {
            repaired = (qcow2_get_read_only_reason(q) == 0);
            qcow2_close(q);
        }
        // Whatever happened, the image reads the same and a later open
        // repairs it.
        EXPECT_EQ(read_all(file), model);
        q = open_rw(file);
        ASSERT_NE(q, nullptr);
        EXPECT_EQ(qcow2_get_read_only_reason(q), 0);
        self_check(q);
        qcow2_close(q);
        if (::testing::Test::HasFailure())
            return;
    }
    EXPECT_TRUE(repaired);
}

TEST_F(Qcow2Features, RepairThatWouldOverflowLeavesImageReadOnly)
{
    const auto file = path("overflow.qcow2");
    qcow2_create_params_t params = {};
    params.path                  = file.c_str();
    params.size                  = 1u << 20;
    params.cluster_size          = 4096;
    params.refcount_bits         = 1;
    ASSERT_EQ(qcow2_create(&params), QCOW2_OK);
    std::vector<uint8_t> model(1u << 20, 0);
    qcow2_t             *q = open_rw(file);
    ASSERT_NE(q, nullptr);
    write(q, model, 0, pattern(8192, 44));
    qcow2_close(q);

    // Two guest clusters on one host cluster need a count of 2.
    const uint64_t l2 = peek(file, peek(file, 40, 8), 8) & 0x00fffffffffffe00ull;
    patch(file, l2 + 8, peek(file, l2, 8), 8);
    patch(file, 72, 1, 8);
    int error = 0;
    q         = qcow2_open(file.c_str(), 0, &error);
    ASSERT_NE(q, nullptr) << qcow2_strerror(error);
    EXPECT_EQ(qcow2_get_read_only_reason(q), QCOW2_RO_DIRTY);
    qcow2_close(q);
    EXPECT_EQ(peek(file, 72, 8) & 1, 1u);
}

// Subclusters.

TEST_F(Qcow2Features, SubclustersOverBackingFile)
{
    REQUIRE_QEMU_IMG();
#ifdef QEMU_IMG
    const auto base_data = pattern(4u << 20, 51);
    const auto base      = path("sc-base.raw");
    write_file(base, base_data);
    const auto file = path("sc.qcow2");
    ASSERT_EQ(run_here("create -q -f qcow2 -o extended_l2=on,cluster_size=65536 -b sc-base.raw -F raw sc.qcow2"), 0);

    // One 512-byte write over the backing file stores one 2 KiB subcluster.
    auto     model = base_data;
    qcow2_t *q     = open_rw(file);
    ASSERT_NE(q, nullptr);
    write(q, model, 4096, pattern(512, 52));
    qcow2_close(q);
    const auto map = output("map --output=json " + file);
    EXPECT_TRUE(std::regex_search(map, std::regex("\"start\": 4096, \"length\": 2048, \"depth\": 0")))
        << map;
    expect_clean(file);
    EXPECT_EQ(qemu_contents(file), model);

    // Random partial writes and zeroing against a model.
    std::mt19937 rng(53);
    q = open_rw(file);
    ASSERT_NE(q, nullptr);
    for (int i = 0; i < 300; ++i) {
        const uint64_t len = 1 + rng() % 9000;
        const uint64_t off = rng() % (model.size() - len);
        if (i % 7 == 0) {
            ASSERT_EQ(qcow2_write_zeroes(q, off, len), QCOW2_OK);
            std::fill_n(model.begin() + static_cast<std::ptrdiff_t>(off), len, 0);
        } else if (i % 11 == 0) {
            ASSERT_EQ(qcow2_discard(q, off, len), QCOW2_OK);
            // Whole subclusters now read as zeroes (backing file present).
            const uint64_t first = (off + 2047) & ~2047ull, last = (off + len) & ~2047ull;
            if (last > first)
                std::fill_n(model.begin() + static_cast<std::ptrdiff_t>(first), last - first, 0);
        } else
            write(q, model, off, pattern(len, static_cast<unsigned>(i)));
    }
    EXPECT_EQ(read_all(q), model);
    self_check(q);
    qcow2_close(q);
    expect_clean(file);
    EXPECT_EQ(qemu_contents(file), model);
#endif
}

TEST_F(Qcow2Features, SubclusterImagesCreatedHere)
{
    const auto            file   = path("sc-own.qcow2");
    qcow2_create_params_t params = {};
    params.path                  = file.c_str();
    params.size                  = 2u << 20;
    params.cluster_size          = 32768;
    params.extended_l2           = 1;
    ASSERT_EQ(qcow2_create(&params), QCOW2_OK);

    std::vector<uint8_t> model(2u << 20, 0);
    std::mt19937         rng(54);
    qcow2_t             *q = open_rw(file);
    ASSERT_NE(q, nullptr);
    for (int i = 0; i < 200; ++i) {
        const uint64_t len = 1 + rng() % 5000;
        const uint64_t off = rng() % (model.size() - len);
        write(q, model, off, pattern(len, static_cast<unsigned>(i)));
        if (i % 9 == 0) {
            ASSERT_EQ(qcow2_write_zeroes(q, off / 2, len), QCOW2_OK);
            std::fill_n(model.begin() + static_cast<std::ptrdiff_t>(off / 2), len, 0);
        }
    }
    ASSERT_EQ(qcow2_snapshot_create(q, "s"), QCOW2_OK);
    write(q, model, 100, pattern(70000, 55));
    EXPECT_EQ(read_all(q), model);
    self_check(q);
    qcow2_close(q);
#ifdef QEMU_IMG
    expect_clean(file);
    EXPECT_EQ(qemu_contents(file), model);
#endif
}

// External data files.

static int
allow_all(void *, const char *, const char *)
{
    return 1;
}

TEST_F(Qcow2Features, ExternalDataFiles)
{
    REQUIRE_QEMU_IMG();
#ifdef QEMU_IMG
    for (const bool raw : { true, false }) {
        SCOPED_TRACE(raw);
        const auto file = path(raw ? "df-raw.qcow2" : "df.qcow2");
        const auto data = path(raw ? "df-raw.data" : "df.data");
        ASSERT_EQ(run_here(std::string("create -q -f qcow2 -o data_file=") + (raw ? "df-raw.data" : "df.data")
                           + ",data_file_raw=" + (raw ? "on " : "off ") + (raw ? "df-raw.qcow2" : "df.qcow2") + " 2M"),
                  0);

        std::vector<uint8_t> model(2u << 20, 0);
        std::mt19937         rng(61);
        qcow2_t             *q = open_rw(file);
        ASSERT_NE(q, nullptr);
        for (int i = 0; i < 100; ++i) {
            const uint64_t len = 1 + rng() % 30000;
            const uint64_t off = rng() % (model.size() - len);
            write(q, model, off, pattern(len, static_cast<unsigned>(i)));
        }
        ASSERT_EQ(qcow2_write_zeroes(q, 65536 * 3, 65536 * 2), QCOW2_OK);
        std::fill_n(model.begin() + 65536 * 3, 65536 * 2, 0);
        EXPECT_EQ(qcow2_snapshot_create(q, "x"), QCOW2_ERR_UNSUPPORTED);
        EXPECT_EQ(qcow2_write_compressed(q, 0, model.data(), 65536), QCOW2_ERR_UNSUPPORTED);
        EXPECT_EQ(read_all(q), model);
        qcow2_info_t info;
        qcow2_get_info(q, &info);
        EXPECT_EQ(info.data_file_raw, raw ? 1 : 0);
        ASSERT_NE(info.data_file, nullptr);
        EXPECT_EQ(std::string(info.data_file), data);
        qcow2_close(q);

        // QEMU resolves a relative data file name against its working
        // directory, 86Box against the image's directory.
        const std::string name = raw ? "df-raw.qcow2" : "df.qcow2";
        EXPECT_EQ(run_here("check -q " + name), 0);
        std::filesystem::remove(path("df-out.raw"));
        ASSERT_EQ(run_here("convert -q -O raw " + name + " df-out.raw"), 0);
        EXPECT_EQ(read_file(path("df-out.raw")), model);
        if (raw) {
            // The data file is the disk itself.
            auto contents = read_file(data);
            contents.resize(model.size(), 0);
            EXPECT_EQ(contents, model);
            EXPECT_EQ(peek(file, 88, 8) & 2, 2u) << "the raw data bit stays set";
        }
    }

#ifdef QEMU_IO
    // A discard over a zero cluster without a host offset, which QEMU makes
    // in a raw data file, leaves the rest of the data file alone.
    {
        ASSERT_EQ(run_here("create -q -f qcow2 -o data_file=dz.data,data_file_raw=on dz.qcow2 1M"), 0);
        ASSERT_EQ(run_sh("cd '" + directory.string() + "' && " + QEMU_IO
                         + " -c 'write -P 0xab 0 64k' -c 'write -z -u 128k 64k' dz.qcow2"),
                  0);
        std::vector<uint8_t> model(1u << 20, 0);
        std::fill_n(model.begin(), 65536, 0xab);
        qcow2_t *q = open_rw(path("dz.qcow2"));
        ASSERT_NE(q, nullptr);
        ASSERT_EQ(qcow2_discard(q, 131072, 65536), QCOW2_OK);
        EXPECT_EQ(read_all(q), model);
        qcow2_close(q);
        auto contents = read_file(path("dz.data"));
        contents.resize(model.size(), 0);
        EXPECT_EQ(contents, model) << "the data file still holds guest cluster 0";
        EXPECT_EQ(run_here("check -q dz.qcow2"), 0);
    }
#endif

    // A data file outside the image's directory needs consent.
    std::filesystem::create_directory(directory / "elsewhere");
    const auto file = path("far.qcow2");
    ASSERT_EQ(run_here("create -q -f qcow2 -o data_file=elsewhere/far.data far.qcow2 1M"), 0);
    int error = 0;
    EXPECT_EQ(qcow2_open(file.c_str(), 0, &error), nullptr);
    EXPECT_EQ(error, QCOW2_ERR_DATA_FILE);
    // Probing or describing it asks nothing: the question comes only when
    // a disk uses it.
    hdd_image_info_t probed = {};
    EXPECT_EQ(hdd_image_probe(file.c_str(), &probed), HDD_IMAGE_OK);
    EXPECT_EQ(probed.size_bytes, 1u << 20);
    char description[1024];
    ASSERT_TRUE(hdd_image_describe(file.c_str(), description, sizeof(description)));
    EXPECT_NE(std::string(description).find("Data file:"), std::string::npos) << description;
    qcow2_open_options_t options = {};
    options.allow_data_file      = allow_all;
    qcow2_t *q                   = qcow2_open_ex(file.c_str(), &options, &error);
    ASSERT_NE(q, nullptr) << qcow2_strerror(error);
    const auto d = pattern(4096, 62);
    EXPECT_EQ(qcow2_write(q, 0, d.data(), d.size()), QCOW2_OK);
    qcow2_close(q);
    EXPECT_EQ(run_here("check -q far.qcow2"), 0);
#endif
}

// Free space, discard, shrink.

TEST_F(Qcow2Features, DiscardFreesAndFreedSpaceIsReused)
{
    const auto file = path("discard.qcow2");
    create(file, 16u << 20);
    std::vector<uint8_t> model(16u << 20, 0);
    qcow2_t             *q = open_rw(file);
    ASSERT_NE(q, nullptr);
    write(q, model, 0, pattern(4u << 20, 71));
    qcow2_close(q);
    const uint64_t full = file_size(file);

    q = open_rw(file);
    ASSERT_NE(q, nullptr);
    ASSERT_EQ(qcow2_discard(q, 0, 4u << 20), QCOW2_OK);
    std::fill_n(model.begin(), 4u << 20, 0);
    EXPECT_EQ(read_all(q), model);
    self_check(q);
#ifdef __linux__
    ASSERT_EQ(qcow2_sync(q), QCOW2_OK);
    struct stat st = {};
    ASSERT_EQ(stat(file.c_str(), &st), 0);
    EXPECT_LT(static_cast<uint64_t>(st.st_blocks) * 512, full / 2) << "freed clusters become holes once synced";
#endif
    write(q, model, 8u << 20, pattern(4u << 20, 72));
    qcow2_close(q);
    EXPECT_LE(file_size(file), full + 65536) << "the freed clusters are reused";
#ifdef QEMU_IMG
    expect_clean(file);
    EXPECT_EQ(qemu_contents(file), model);
#endif

    // A discard over a backing file leaves zeroes in version 3 and nothing
    // in version 2, which has no zero clusters.
    const auto base = path("discard-base.raw");
    const auto data = pattern(1u << 20, 73);
    write_file(base, data);
    for (const int version : { 3, 2 }) {
        SCOPED_TRACE(version);
        const auto            top    = path(version == 3 ? "d3.qcow2" : "d2.qcow2");
        qcow2_create_params_t params = {};
        params.path                  = top.c_str();
        params.backing_file          = "discard-base.raw";
        params.version               = version;
        ASSERT_EQ(qcow2_create(&params), QCOW2_OK);
        q = open_rw(top);
        ASSERT_NE(q, nullptr);
        ASSERT_EQ(qcow2_discard(q, 65536, 65536 * 2), QCOW2_OK);
        auto expected = data;
        if (version == 3)
            std::fill_n(expected.begin() + 65536, 65536 * 2, 0);
        EXPECT_EQ(read_all(q), expected);
        self_check(q);
        qcow2_close(q);
#ifdef QEMU_IMG
        expect_clean(top);
        EXPECT_EQ(qemu_contents(top), expected);
#endif
    }
}

TEST_F(Qcow2Features, RewritingCompressedImageReusesItsSpace)
{
    REQUIRE_QEMU_IMG();
#ifdef QEMU_IMG
    std::vector<uint8_t> raw(4u << 20);
    for (size_t i = 0; i < raw.size(); ++i)
        raw[i] = static_cast<uint8_t>((i / 4096) + (i % 7));
    const auto raw_file = path("c.raw");
    write_file(raw_file, raw);
    const auto file = path("c.qcow2");
    ASSERT_EQ(run("convert -q -c -O qcow2 " + raw_file + " " + file), 0);

    // Rewrite every cluster twice; freed compressed extents and copies are
    // reused, so the file ends up about the size of the data.
    qcow2_t *q = open_rw(file);
    ASSERT_NE(q, nullptr);
    for (int pass = 0; pass < 2; ++pass) {
        for (uint64_t off = 0; off < raw.size(); off += 65536)
            ASSERT_EQ(qcow2_write(q, off + 100, raw.data() + off + 100, 1000), QCOW2_OK);
    }
    qcow2_close(q);
    EXPECT_LE(file_size(file), raw.size() + (512u << 10));
    expect_clean(file);
    EXPECT_EQ(qemu_contents(file), raw);
#endif
}

TEST_F(Qcow2Features, ShrinkDropsDataPastTheEnd)
{
    const auto file = path("shrink.qcow2");
    create(file, 8u << 20);
    std::vector<uint8_t> model(8u << 20, 0);
    qcow2_t             *q = open_rw(file);
    ASSERT_NE(q, nullptr);
    write(q, model, 0, pattern(8u << 20, 74));
    EXPECT_EQ(qcow2_shrink(q, 9u << 20), QCOW2_ERR_INVALID_PARAM);
    ASSERT_EQ(qcow2_shrink(q, (3u << 20) + 512), QCOW2_OK);
    model.resize((3u << 20) + 512);
    EXPECT_EQ(read_all(q), model);
    self_check(q);
    qcow2_close(q);
    EXPECT_LT(file_size(file), 4u << 20);
#ifdef QEMU_IMG
    expect_clean(file);
    EXPECT_EQ(qemu_contents(file), model);
#endif
    q = open_rw(file);
    ASSERT_NE(q, nullptr);
    ASSERT_EQ(qcow2_grow(q, 8u << 20), QCOW2_OK);
    model.resize(8u << 20, 0);
    EXPECT_EQ(read_all(q), model) << "regrown space reads as zeroes";
    qcow2_close(q);
}

// Compressed writes.

TEST_F(Qcow2Features, CompressedWrites)
{
    for (const int type : { 0, 1 }) {
        SCOPED_TRACE(type);
        const auto            file   = path(type ? "cw-zstd.qcow2" : "cw.qcow2");
        qcow2_create_params_t params = {};
        params.path                  = file.c_str();
        params.size                  = (1u << 20) + 4096;
        params.compression_type      = type;
        const int created            = qcow2_create(&params);
        if (type && (created == QCOW2_ERR_INVALID_PARAM))
            GTEST_SKIP() << "built without zstd";
        ASSERT_EQ(created, QCOW2_OK);

        std::vector<uint8_t> model(params.size, 0);
        std::vector<uint8_t> cluster(65536);
        qcow2_t             *q = open_rw(file);
        ASSERT_NE(q, nullptr);
        for (unsigned c = 0; c < 16; ++c) {
            for (size_t i = 0; i < cluster.size(); ++i)
                cluster[i] = static_cast<uint8_t>((i / (c + 1)) & 0x3f);
            ASSERT_EQ(qcow2_write_compressed(q, c * 65536ull, cluster.data(), cluster.size()), QCOW2_OK);
            std::copy(cluster.begin(), cluster.end(), model.begin() + c * 65536);
        }
        // The last, partial cluster; and incompressible data stored plainly.
        ASSERT_EQ(qcow2_write_compressed(q, 16 * 65536ull, cluster.data(), 4096), QCOW2_OK);
        std::copy(cluster.begin(), cluster.begin() + 4096, model.begin() + 16 * 65536);
        const auto noise = pattern(65536, 81);
        ASSERT_EQ(qcow2_write_compressed(q, 3 * 65536ull, noise.data(), noise.size()), QCOW2_OK);
        std::copy(noise.begin(), noise.end(), model.begin() + 3 * 65536);
        EXPECT_EQ(qcow2_write_compressed(q, 100, cluster.data(), 512), QCOW2_ERR_INVALID_PARAM);
        // Overwrite a compressed cluster partly, and compress it again.
        write(q, model, 5 * 65536 + 10, pattern(100, 82));
        ASSERT_EQ(qcow2_write_compressed(q, 6 * 65536ull, model.data() + 6 * 65536, 65536), QCOW2_OK);
        EXPECT_EQ(read_all(q), model);
        self_check(q);
        qcow2_close(q);
        EXPECT_LT(file_size(file), 600000u) << "the clusters were compressed";
#ifdef QEMU_IMG
        expect_clean(file);
        EXPECT_EQ(qemu_contents(file), model);
        EXPECT_NE(output("map --output=json " + file).find("\"compressed\": true"), std::string::npos);
#endif
    }
}

// Durability.

TEST_F(Qcow2Features, SyncsAndSafeWrites)
{
    const auto file = path("sync.qcow2");
    create(file, 4u << 20);
    const auto d = pattern(4096, 91);

    qcow2_t *q        = open_rw(file);
    qcow2_test_syncs  = 0;
    ASSERT_EQ(qcow2_write(q, 0, d.data(), d.size()), QCOW2_OK);
    EXPECT_EQ(qcow2_test_syncs, 0) << "plain writes do not sync";
    ASSERT_EQ(qcow2_sync(q), QCOW2_OK);
    EXPECT_GE(qcow2_test_syncs, 1);
    qcow2_close(q);

    // Sync points reach the host disk only in builds that ask for it.
#ifdef QCOW2_SYNC_TO_DISK
    EXPECT_EQ(qcow2_syncs_to_disk(), 1);
#else
    EXPECT_EQ(qcow2_syncs_to_disk(), 0);
#endif

    qcow2_open_options_t options = {};
    options.safe_writes          = 1;
    int error                    = 0;
    q                            = qcow2_open_ex(file.c_str(), &options, &error);
    ASSERT_NE(q, nullptr);
    qcow2_test_syncs = 0;
    ASSERT_EQ(qcow2_write(q, 1u << 20, d.data(), d.size()), QCOW2_OK);
    EXPECT_GE(qcow2_test_syncs, 2) << "barriers around the data of an allocating write";
    qcow2_test_syncs = 0;
    ASSERT_EQ(qcow2_write(q, 1u << 20, d.data(), d.size()), QCOW2_OK);
    EXPECT_EQ(qcow2_test_syncs, 0) << "rewriting allocated data needs no barrier";
    qcow2_close(q);
}

// A freed cluster becomes a hole only after a sync point that follows the
// metadata which stopped naming it; once sync points reach the host disk,
// a host crash cannot leave, say, the header naming an old L1 table that
// already reads as zeroes.
TEST_F(Qcow2Features, FreedClustersArePunchedOnlyAfterASync)
{
    for (const int safe : { 1, 0 }) {
        SCOPED_TRACE(safe);
        const auto file = path(safe ? "punch-safe.qcow2" : "punch.qcow2");
        create(file, 1u << 20, 512);
        std::vector<uint8_t> model(1u << 20, 0);

        qcow2_open_options_t options = {};
        options.safe_writes          = safe;
        int      error               = 0;
        qcow2_t *q                   = qcow2_open_ex(file.c_str(), &options, &error);
        ASSERT_NE(q, nullptr) << qcow2_strerror(error);
        qcow2_test_punches          = 0;
        qcow2_test_unsynced_punches = 0;

        write(q, model, 0, pattern(256u << 10, 101));
        // Growing moves the L1 table; the old one is freed.
        ASSERT_EQ(qcow2_grow(q, 64u << 20), QCOW2_OK);
        model.resize(64u << 20, 0);
        // Compressed clusters rewritten, and compressed again.
        std::vector<uint8_t> text(512);
        for (size_t i = 0; i < text.size(); ++i)
            text[i] = static_cast<uint8_t>("compressible "[i % 13]);
        for (uint64_t c = 0; c < 64; ++c) {
            ASSERT_EQ(qcow2_write_compressed(q, (1u << 20) + c * 512, text.data(), text.size()), QCOW2_OK);
            std::copy(text.begin(), text.end(), model.begin() + static_cast<std::ptrdiff_t>((1u << 20) + c * 512));
        }
        write(q, model, (1u << 20) + 1000, pattern(8000, 102));
        // Discards, snapshots, bitmaps and compaction free clusters too.
        ASSERT_EQ(qcow2_discard(q, 64u << 10, 64u << 10), QCOW2_OK);
        std::fill_n(model.begin() + (64 << 10), 64 << 10, 0);
        ASSERT_EQ(qcow2_snapshot_create(q, "s"), QCOW2_OK);
        write(q, model, 0, pattern(32u << 10, 103));
        ASSERT_EQ(qcow2_snapshot_delete(q, "s"), QCOW2_OK);
        qcow2_compact_options_t o = {};
        ASSERT_EQ(qcow2_compact(q, &o, nullptr), QCOW2_OK);
        EXPECT_EQ(read_all(q), model);
        self_check(q);
        qcow2_close(q);

        // Bitmap changes, in an image whose first cluster has room for them.
        const auto bm = path(safe ? "punch-bm-safe.qcow2" : "punch-bm.qcow2");
        create(bm, 4u << 20);
        q = qcow2_open_ex(bm.c_str(), &options, &error);
        ASSERT_NE(q, nullptr) << qcow2_strerror(error);
        ASSERT_EQ(qcow2_bitmap_add(q, "a", 0, 1), QCOW2_OK);
        const auto d = pattern(70000, 104);
        ASSERT_EQ(qcow2_write(q, 5000, d.data(), d.size()), QCOW2_OK);
        ASSERT_EQ(qcow2_bitmap_clear(q, "a"), QCOW2_OK);
        ASSERT_EQ(qcow2_bitmap_remove(q, "a"), QCOW2_OK);
        self_check(q);
        qcow2_close(q);

        EXPECT_GT(qcow2_test_punches, 0) << "freed clusters are punched";
        EXPECT_EQ(qcow2_test_unsynced_punches, 0);
        self_check(file);
#ifdef QEMU_IMG
        expect_clean(file);
        expect_clean(bm);
        EXPECT_EQ(qemu_contents(file), model);
#endif
    }
}

// Persistent dirty bitmaps.

// Reads a bitmap's bits as QEMU stores them, independently of the backend.
static std::vector<bool>
read_bitmap(const std::vector<uint8_t> &img, uint64_t size, unsigned *granularity)
{
    auto be = [&](uint64_t off, unsigned n) {
        uint64_t v = 0;
        for (unsigned i = 0; i < n; ++i)
            v = (v << 8) | img.at(off + i);
        return v;
    };
    const uint32_t cs  = 1u << be(20, 4);
    uint64_t       ext = be(100, 4);
    for (;;) {
        const uint64_t type = be(ext, 4), len = be(ext + 4, 4);
        if (!type)
            return {};
        if (type == 0x23852875) {
            const uint64_t dir = be(ext + 8 + 16, 8);
            const uint64_t tbl = be(dir, 8);
            *granularity       = static_cast<unsigned>(img.at(dir + 17));
            const uint64_t bits = (size + (1ull << *granularity) - 1) >> *granularity;
            std::vector<bool> out(bits);
            for (uint64_t b = 0; b < bits; ++b) {
                const uint64_t byte = b / 8, entry = be(tbl + (byte / cs) * 8, 8);
                const uint64_t off = entry & 0x00fffffffffffe00ull;
                out[b] = off ? ((img.at(off + byte % cs) >> (b % 8)) & 1) : (entry & 1);
            }
            return out;
        }
        ext += 8 + ((len + 7) & ~7ull);
    }
}

TEST_F(Qcow2Features, DirtyBitmapsAreKeptUpToDate)
{
    REQUIRE_QEMU_IMG();
#ifdef QEMU_IMG
    const auto file = path("bitmap.qcow2");
    ASSERT_EQ(run("create -q -f qcow2 " + file + " 64M"), 0);
    ASSERT_EQ(run("bitmap --add --enable -g 65536 " + file + " b0"), 0);
    ASSERT_EQ(run("bitmap --add --disable " + file + " off"), 0);

    qcow2_t *q = open_rw(file);
    ASSERT_NE(q, nullptr);
    qcow2_info_t info;
    qcow2_get_info(q, &info);
    EXPECT_EQ(info.bitmaps, 2u);
    EXPECT_EQ(info.bitmaps_kept, 1);
    const auto d = pattern(1000, 92);
    ASSERT_EQ(qcow2_write(q, 65536 * 3 + 10, d.data(), d.size()), QCOW2_OK);
    ASSERT_EQ(qcow2_write(q, 65536 * 9 - 5, d.data(), d.size()), QCOW2_OK); // spans two granules
    ASSERT_EQ(qcow2_write_zeroes(q, 65536 * 100, 65536 * 2), QCOW2_OK);
    qcow2_close(q);

    const auto info_out = output("info " + file);
    EXPECT_EQ(info_out.find("in-use"), std::string::npos) << info_out;
    expect_clean(file);

    unsigned   granularity = 0;
    const auto bits        = read_bitmap(read_file(file), 64u << 20, &granularity);
    ASSERT_EQ(granularity, 16u);
    for (uint64_t b = 0; b < bits.size(); ++b) {
        const bool expected = (b == 3) || (b == 8) || (b == 9) || (b == 100) || (b == 101);
        EXPECT_EQ(bits[b], expected) << "granule " << b;
    }

    // QEMU still takes the bitmaps as consistent.
    const auto copy = path("bitmap-copy.qcow2");
    EXPECT_EQ(run("convert -q --bitmaps -O qcow2 " + file + " " + copy), 0);
    EXPECT_NE(output("info " + copy).find("b0"), std::string::npos);
#endif
}

// Reads every bitmap of an image as QEMU stores them, by name.
static std::map<std::string, std::pair<unsigned, std::vector<bool>>>
read_bitmaps(const std::vector<uint8_t> &img)
{
    std::map<std::string, std::pair<unsigned, std::vector<bool>>> out;
    auto be = [&](uint64_t off, unsigned n) {
        uint64_t v = 0;
        for (unsigned i = 0; i < n; ++i)
            v = (v << 8) | img.at(off + i);
        return v;
    };
    const uint32_t cs   = 1u << be(20, 4);
    const uint64_t size = be(24, 8);
    for (uint64_t ext = be(100, 4);;) {
        const uint64_t type = be(ext, 4), len = be(ext + 4, 4);
        if (!type)
            return out;
        if (type == 0x23852875) {
            const uint64_t count = be(ext + 8, 4);
            uint64_t       pos   = be(ext + 8 + 16, 8);
            for (uint64_t n = 0; n < count; ++n) {
                const uint64_t tbl = be(pos, 8), extra = be(pos + 20, 4), name_len = be(pos + 18, 2);
                const unsigned gran = img.at(pos + 17);
                const std::string name(reinterpret_cast<const char *>(img.data() + pos + 24 + extra), name_len);
                const uint64_t bits = (size + (1ull << gran) - 1) >> gran;
                std::vector<bool> v(bits);
                for (uint64_t b = 0; b < bits; ++b) {
                    const uint64_t byte = b / 8, entry = be(tbl + (byte / cs) * 8, 8);
                    const uint64_t off = entry & 0x00fffffffffffe00ull;
                    v[b] = off ? ((img.at(off + byte % cs) >> (b % 8)) & 1) : (entry & 1);
                }
                out[name] = { gran, v };
                pos += (24 + extra + name_len + 7) & ~7ull;
            }
        }
        ext += 8 + ((len + 7) & ~7ull);
    }
}

// Offset of the bitmap directory that the header names; 0 if none.
static uint64_t
bitmap_directory(const std::vector<uint8_t> &img)
{
    auto be = [&](uint64_t off, unsigned n) {
        uint64_t v = 0;
        for (unsigned i = 0; i < n; ++i)
            v = (v << 8) | img.at(off + i);
        return v;
    };
    for (uint64_t ext = be(100, 4);;) {
        const uint64_t type = be(ext, 4), len = be(ext + 4, 4);
        if (!type)
            return 0;
        if (type == 0x23852875)
            return be(ext + 8 + 16, 8);
        ext += 8 + ((len + 7) & ~7ull);
    }
}

static std::vector<uint64_t>
set_bits(const std::vector<bool> &v)
{
    std::vector<uint64_t> out;
    for (uint64_t i = 0; i < v.size(); ++i) {
        if (v[i])
            out.push_back(i);
    }
    return out;
}

TEST_F(Qcow2Features, BitmapsAreManaged)
{
    const auto file = path("bitmaps.qcow2");
    create(file, 8u << 20, 4096);
    const auto d = pattern(8192, 95);

    qcow2_t *q = open_rw(file);
    ASSERT_NE(q, nullptr);
    ASSERT_EQ(qcow2_bitmap_add(q, "a", 0, 1), QCOW2_OK); // the cluster size
    ASSERT_EQ(qcow2_bitmap_add(q, "b", 65536, 1), QCOW2_OK);
    EXPECT_EQ(qcow2_bitmap_add(q, "a", 0, 1), QCOW2_ERR_EXISTS);
    EXPECT_EQ(qcow2_bitmap_add(q, "c", 3000, 1), QCOW2_ERR_INVALID_PARAM);
    EXPECT_EQ(qcow2_bitmap_add(q, "c", 256, 1), QCOW2_ERR_INVALID_PARAM);
    EXPECT_EQ(qcow2_bitmap_remove(q, "nonesuch"), QCOW2_ERR_NOT_FOUND);
    ASSERT_EQ(qcow2_write(q, 4096 * 3, d.data(), 100), QCOW2_OK);
    ASSERT_EQ(qcow2_write(q, 1u << 20, d.data(), 8192), QCOW2_OK);
    ASSERT_EQ(qcow2_bitmap_enable(q, "b", 0), QCOW2_OK);
    ASSERT_EQ(qcow2_write(q, 2u << 20, d.data(), 512), QCOW2_OK); // b no longer records
    ASSERT_EQ(qcow2_bitmap_add(q, "merged", 0, 0), QCOW2_OK);
    ASSERT_EQ(qcow2_bitmap_merge(q, "merged", "b"), QCOW2_OK);    // 64 KiB granules into 4 KiB ones
    ASSERT_EQ(qcow2_bitmap_count(q), 3);
    qcow2_bitmap_info_t info;
    ASSERT_EQ(qcow2_bitmap_get(q, 1, &info), QCOW2_OK);
    EXPECT_STREQ(info.name, "b");
    EXPECT_EQ(info.granularity, 65536u);
    EXPECT_EQ(info.enabled, 0);
    EXPECT_EQ(info.dirty_bytes, 2u * 65536);
    self_check(q);
    qcow2_close(q);

    auto bitmaps = read_bitmaps(read_file(file));
    ASSERT_EQ(bitmaps.size(), 3u);
    EXPECT_EQ(bitmaps["a"].first, 12u);
    EXPECT_EQ(set_bits(bitmaps["a"].second), (std::vector<uint64_t> { 3, 256, 257, 512 }));
    EXPECT_EQ(set_bits(bitmaps["b"].second), (std::vector<uint64_t> { 0, 16 }));
    std::vector<uint64_t> merged;
    for (uint64_t i = 0; i < 16; ++i)
        merged.push_back(i);
    for (uint64_t i = 256; i < 272; ++i)
        merged.push_back(i);
    EXPECT_EQ(set_bits(bitmaps["merged"].second), merged);
#ifdef QEMU_IMG
    expect_clean(file);
    auto out = output("info " + file);
    EXPECT_EQ(out.find("in-use"), std::string::npos) << out;
    // QEMU takes them as they are: its copy holds the same bits.
    const auto copy = path("bitmaps-copy.qcow2");
    ASSERT_EQ(run("convert -q --bitmaps -O qcow2 " + file + " " + copy), 0);
    auto copied = read_bitmaps(read_file(copy));
    EXPECT_EQ(set_bits(copied["a"].second), set_bits(bitmaps["a"].second));
    EXPECT_EQ(set_bits(copied["merged"].second), merged);
#endif

    // Resizing: new granules are clear, granules past a smaller end go.
    q = open_rw(file);
    ASSERT_NE(q, nullptr);
    ASSERT_EQ(qcow2_bitmap_clear(q, "a"), QCOW2_OK);
    ASSERT_EQ(qcow2_write(q, 0, d.data(), 512), QCOW2_OK);
    ASSERT_EQ(qcow2_grow(q, 16u << 20), QCOW2_OK);
    ASSERT_EQ(qcow2_write(q, 12u << 20, d.data(), 512), QCOW2_OK);
    self_check(q);
    qcow2_close(q);
    bitmaps = read_bitmaps(read_file(file));
    EXPECT_EQ(set_bits(bitmaps["a"].second), (std::vector<uint64_t> { 0, 3072 }));
    EXPECT_EQ(bitmaps["merged"].second.size(), 4096u);
#ifdef QEMU_IMG
    expect_clean(file);
#endif

    q = open_rw(file);
    ASSERT_NE(q, nullptr);
    ASSERT_EQ(qcow2_shrink(q, 4u << 20), QCOW2_OK);
    ASSERT_EQ(qcow2_bitmap_remove(q, "b"), QCOW2_OK);
    self_check(q);
    qcow2_close(q);
    bitmaps = read_bitmaps(read_file(file));
    EXPECT_EQ(bitmaps.size(), 2u);
    EXPECT_EQ(set_bits(bitmaps["a"].second), (std::vector<uint64_t> { 0 }));
#ifdef QEMU_IMG
    expect_clean(file);
    EXPECT_NE(output("info " + file).find("4 MiB"), std::string::npos);
#endif

    // The last bitmap takes the extension and the autoclear bit with it.
    q = open_rw(file);
    ASSERT_NE(q, nullptr);
    ASSERT_EQ(qcow2_bitmap_remove(q, "a"), QCOW2_OK);
    ASSERT_EQ(qcow2_bitmap_remove(q, "merged"), QCOW2_OK);
    self_check(q);
    qcow2_close(q);
    EXPECT_TRUE(read_bitmaps(read_file(file)).empty());
    EXPECT_EQ(peek(file, 88, 8) & 1, 0u);
#ifdef QEMU_IMG
    expect_clean(file);
#endif
}

// An interrupted bitmap change leaves the old or the new directory, with
// at most leaked clusters.
TEST_F(Qcow2Features, InterruptedBitmapChangesLeaveConsistentImages)
{
    const auto base = path("bm-fault-base.qcow2");
    create(base, 4u << 20, 4096);
    {
        qcow2_t *q = open_rw(base);
        ASSERT_NE(q, nullptr);
        ASSERT_EQ(qcow2_bitmap_add(q, "a", 0, 1), QCOW2_OK);
        ASSERT_EQ(qcow2_bitmap_add(q, "b", 0, 0), QCOW2_OK);
        const auto d = pattern(70000, 97);
        ASSERT_EQ(qcow2_write(q, 5000, d.data(), d.size()), QCOW2_OK);
        qcow2_close(q);
    }
    for (const int op : { 0, 1, 2 }) {
        SCOPED_TRACE(op);
        bool done = false;
        for (int n = 0; !done && (n < 500); ++n) {
            SCOPED_TRACE(n);
            const auto file = path("bm-fault.qcow2");
            std::filesystem::remove(file);
            std::filesystem::copy_file(base, file);
            qcow2_t *q = open_rw(file);
            ASSERT_NE(q, nullptr);
            qcow2_test_writes_left = n;
            const int ret          = (op == 0) ? qcow2_bitmap_remove(q, "a")
                                   : (op == 1) ? qcow2_bitmap_merge(q, "b", "a")
                                               : qcow2_bitmap_add(q, "c", 65536, 1);
            qcow2_test_writes_left = -1;
            done                   = (ret == QCOW2_OK);
            qcow2_close(q);
            self_check(file, true);
            const auto names = read_bitmaps(read_file(file));
            if (op == 0) {
                EXPECT_TRUE((names.size() == 2) || (names.size() == 1));
                EXPECT_TRUE(!done || (names.size() == 1));
            } else if (op == 2) {
                EXPECT_TRUE((names.size() == 2) || (names.size() == 3));
                EXPECT_TRUE(!done || (names.size() == 3));
            }
#ifdef QEMU_IMG
            const int status = check_status(file);
            EXPECT_TRUE((status == 0) || (status == 3)) << output("check " + file);
#endif
            if (::testing::Test::HasFailure())
                return;
        }
        EXPECT_TRUE(done);
    }
}

TEST_F(Qcow2Features, QemuBitmapsManagedHereAndBack)
{
    REQUIRE_QEMU_IMG();
#ifdef QEMU_IMG
    const auto file = path("qbitmaps.qcow2");
    ASSERT_EQ(run("create -q -f qcow2 " + file + " 8M"), 0);
    ASSERT_EQ(run("bitmap --add --disable -g 65536 " + file + " off"), 0);
    const auto d = pattern(512, 96);

    qcow2_t *q = open_rw(file);
    ASSERT_NE(q, nullptr);
    ASSERT_EQ(qcow2_bitmap_enable(q, "off", 1), QCOW2_OK);
    ASSERT_EQ(qcow2_write(q, 65536 * 5, d.data(), d.size()), QCOW2_OK);
    qcow2_close(q);
    expect_clean(file);
    EXPECT_NE(output("info " + file).find("auto"), std::string::npos);
    EXPECT_EQ(set_bits(read_bitmaps(read_file(file))["off"].second), (std::vector<uint64_t> { 5 }));

    // QEMU changes them; 86Box goes on from there.
    ASSERT_EQ(run("bitmap --add " + file + " qemu"), 0);
    ASSERT_EQ(run("bitmap --clear " + file + " off"), 0);
    q = open_rw(file);
    ASSERT_NE(q, nullptr);
    EXPECT_EQ(qcow2_bitmap_count(q), 2);
    ASSERT_EQ(qcow2_write(q, 65536 * 7, d.data(), d.size()), QCOW2_OK);
    qcow2_close(q);
    expect_clean(file);
    auto bitmaps = read_bitmaps(read_file(file));
    EXPECT_EQ(set_bits(bitmaps["off"].second), (std::vector<uint64_t> { 7 }));
    EXPECT_EQ(set_bits(bitmaps["qemu"].second), (std::vector<uint64_t> { 7 }));

    // A bitmap left in use, by a program that stopped without storing it,
    // is inconsistent: it can only be removed.
    {
        const uint64_t dir   = bitmap_directory(read_file(file));
        const uint64_t flags = peek(file, dir + 12, 4);
        ASSERT_NE(dir, 0u);
        patch(file, dir + 12, flags | 1, 4);
    }
    q = open_rw(file);
    ASSERT_NE(q, nullptr);
    ASSERT_EQ(qcow2_bitmap_count(q), 2);
    qcow2_bitmap_info_t info = {};
    ASSERT_EQ(qcow2_bitmap_get(q, 0, &info), QCOW2_OK);
    EXPECT_TRUE(info.in_use);
    const std::string stuck = info.name;
    EXPECT_EQ(qcow2_bitmap_clear(q, stuck.c_str()), QCOW2_ERR_UNSUPPORTED);
    ASSERT_EQ(qcow2_bitmap_remove(q, stuck.c_str()), QCOW2_OK);
    EXPECT_EQ(qcow2_bitmap_count(q), 1);
    qcow2_close(q);
    expect_clean(file);

    // Without the autoclear bit, the bitmaps no longer belong to the image:
    // they are ignored, never freed, and dropped from the header.
    patch(file, 88, 0, 8);
    q = open_rw(file);
    ASSERT_NE(q, nullptr);
    EXPECT_EQ(qcow2_bitmap_count(q), 0);
    EXPECT_EQ(qcow2_bitmap_remove(q, "off"), QCOW2_ERR_NOT_FOUND);
    ASSERT_EQ(qcow2_bitmap_add(q, "fresh", 0, 1), QCOW2_OK);
    qcow2_close(q);
    {
        const int status = check_status(file);
        EXPECT_TRUE((status == 0) || (status == 3)) << "their clusters leak at most: " << output("check " + file);
    }
    {
        const auto names = read_bitmaps(read_file(file));
        ASSERT_EQ(names.size(), 1u);
        EXPECT_EQ(names.begin()->first, "fresh");
    }

    // Version 2 images have no bitmaps.
    const auto v2 = path("v2.qcow2");
    ASSERT_EQ(run("create -q -f qcow2 -o compat=0.10 " + v2 + " 1M"), 0);
    q = open_rw(v2);
    ASSERT_NE(q, nullptr);
    EXPECT_EQ(qcow2_bitmap_add(q, "x", 0, 1), QCOW2_ERR_UNSUPPORTED);
    qcow2_close(q);
#endif
}

// A program that does not know bitmaps clears their autoclear bit, and its
// repair may free their clusters, which later writes then reuse: the
// bitmaps no longer belong to the image and must never be freed again.
TEST_F(Qcow2Features, StaleBitmapsAreNeverFreed)
{
    REQUIRE_QEMU_IMG();
#ifdef QEMU_IMG
    const auto file = path("stale.qcow2");
    ASSERT_EQ(run("create -q -f qcow2 " + file + " 4M"), 0);
    ASSERT_EQ(run("bitmap --add " + file + " b0"), 0);
    std::vector<uint8_t> model(4u << 20, 0);
    qcow2_t             *q = open_rw(file);
    ASSERT_NE(q, nullptr);
    write(q, model, 0, pattern(1u << 20, 98));
    qcow2_close(q);
    expect_clean(file);

    // The clusters of the bitmap: directory, table and data.
    std::vector<uint64_t> clusters;
    {
        const auto img = read_file(file);
        auto       be  = [&](uint64_t off, unsigned n) {
            uint64_t v = 0;
            for (unsigned i = 0; i < n; ++i)
                v = (v << 8) | img.at(off + i);
            return v;
        };
        const uint64_t dir = bitmap_directory(img);
        ASSERT_NE(dir, 0u);
        const uint64_t table = be(dir, 8), entries = be(dir + 8, 4);
        clusters.push_back(dir >> 16);
        clusters.push_back(table >> 16);
        for (uint64_t j = 0; j < entries; ++j) {
            const uint64_t off = be(table + j * 8, 8) & 0x00fffffffffffe00ull;
            if (off)
                clusters.push_back(off >> 16);
        }
    }
    ASSERT_GE(clusters.size(), 3u) << "the bitmap has data";

    // The other program frees them (16-bit reference counts) and clears the
    // bit; QEMU then ignores the bitmaps too.
    const uint64_t block = peek(file, peek(file, 48, 8), 8) & ~0x1ffull;
    for (const uint64_t c : clusters)
        patch(file, block + 2 * c, 0, 2);
    patch(file, 88, 0, 8);
    expect_clean(file);

    q = open_rw(file);
    ASSERT_NE(q, nullptr);
    EXPECT_EQ(qcow2_bitmap_count(q), 0);
    write(q, model, 2u << 20, pattern(1u << 20, 99)); // reuses the freed clusters
    EXPECT_EQ(qcow2_bitmap_remove(q, "b0"), QCOW2_ERR_NOT_FOUND);
    EXPECT_EQ(read_all(q), model);
    self_check(q);
    qcow2_close(q);
    EXPECT_EQ(bitmap_directory(read_file(file)), 0u) << "the stale extension is dropped";
    expect_clean(file);
    EXPECT_EQ(qemu_contents(file), model);

    // Bitmaps added afterwards work as usual.
    q = open_rw(file);
    ASSERT_NE(q, nullptr);
    ASSERT_EQ(qcow2_bitmap_add(q, "fresh", 0, 1), QCOW2_OK);
    write(q, model, 0, pattern(4096, 100));
    qcow2_close(q);
    expect_clean(file);
    EXPECT_EQ(qemu_contents(file), model);
    const auto bitmaps = read_bitmaps(read_file(file));
    ASSERT_EQ(bitmaps.count("fresh"), 1u);
    EXPECT_EQ(set_bits(bitmaps.at("fresh").second), (std::vector<uint64_t> { 0 }));
#endif
}

// A snapshot operation refused before it changes anything clears the dirty
// bit it set, so that the next open has nothing to repair.
TEST_F(Qcow2Features, RefusedSnapshotOperationsLeaveTheImageClean)
{
    const auto file = path("refused.qcow2");
    create(file, 4u << 20);
    qcow2_t *q = open_rw(file);
    ASSERT_NE(q, nullptr);
    ASSERT_EQ(qcow2_snapshot_create(q, "small"), QCOW2_OK);
    ASSERT_EQ(qcow2_grow(q, 8u << 20), QCOW2_OK);
    ASSERT_EQ(qcow2_bitmap_add(q, "b", 0, 0), QCOW2_OK);
    qcow2_close(q);

    // The bitmap becomes one of a kind this backend does not understand,
    // which cannot follow the disk back to the snapshot's size.
    const uint64_t dir = bitmap_directory(read_file(file));
    ASSERT_NE(dir, 0u);
    patch(file, dir + 16, 2, 1);
    q = open_rw(file);
    ASSERT_NE(q, nullptr);
    EXPECT_EQ(qcow2_snapshot_revert(q, "small"), QCOW2_ERR_UNSUPPORTED);
    EXPECT_EQ(peek(file, 72, 8) & 1, 0u) << "not left dirty";
    EXPECT_EQ(qcow2_snapshot_delete(q, "none"), QCOW2_ERR_NOT_FOUND);
    EXPECT_EQ(peek(file, 72, 8) & 1, 0u);
    EXPECT_EQ(qcow2_get_size(q), 8u << 20);
    qcow2_close(q);
    // The bitmap that this session could not maintain now leaks.
    self_check(file, true);
#ifdef QEMU_IMG
    const int status = check_status(file);
    EXPECT_TRUE((status == 0) || (status == 3)) << output("check " + file);
#endif
}

// Compaction.


// Writes data over an image, then frees every other stretch of it, so that
// the file has holes before its end.
static void
fragment(qcow2_t *q, std::vector<uint8_t> &model, unsigned seed)
{
    const uint64_t size = qcow2_get_size(q);
    std::mt19937   rng(seed);
    for (uint64_t off = 0; off + 65536 <= size / 2; off += 65536) {
        std::vector<uint8_t> d(65536);
        for (auto &b : d)
            b = static_cast<uint8_t>(rng() | 1);
        ASSERT_EQ(qcow2_write(q, off, d.data(), d.size()), QCOW2_OK);
        std::copy(d.begin(), d.end(), model.begin() + static_cast<std::ptrdiff_t>(off));
    }
    for (uint64_t off = 0; off + 65536 <= size / 2; off += 3 * 65536) {
        ASSERT_EQ(qcow2_discard(q, off, 65536), QCOW2_OK);
        std::fill_n(model.begin() + static_cast<std::ptrdiff_t>(off), 65536, 0);
    }
    // Zeroes written as data, and data at the far end.
    std::vector<uint8_t> zeroes(65536, 0), tail(65536, 0x5a);
    ASSERT_EQ(qcow2_write(q, 65536, zeroes.data(), zeroes.size()), QCOW2_OK);
    std::fill_n(model.begin() + 65536, 65536, 0);
    ASSERT_EQ(qcow2_write(q, size - 65536, tail.data(), tail.size()), QCOW2_OK);
    std::fill_n(model.end() - 65536, 65536, 0x5a);
}

static qcow2_compact_result_t
compact(qcow2_t *q, int compress)
{
    qcow2_compact_options_t o = {};
    qcow2_compact_result_t  r = {};
    o.compress                = compress;
    EXPECT_EQ(qcow2_compact(q, &o, &r), QCOW2_OK);
    return r;
}

TEST_F(Qcow2Features, CompactShrinksTheFile)
{
    for (const int compress : { 0, 1 }) {
        SCOPED_TRACE(compress);
        const auto file = path(compress ? "compact-c.qcow2" : "compact.qcow2");
        create(file, 8u << 20);
        std::vector<uint8_t> model(8u << 20, 0);
        qcow2_t             *q = open_rw(file);
        ASSERT_NE(q, nullptr);
        fragment(q, model, 201);
        if (compress) {
            // Compressible data too.
            std::vector<uint8_t> text(65536 * 4);
            for (size_t i = 0; i < text.size(); ++i)
                text[i] = static_cast<uint8_t>('a' + (i % 23));
            ASSERT_EQ(qcow2_write(q, 6u << 20, text.data(), text.size()), QCOW2_OK);
            std::copy(text.begin(), text.end(), model.begin() + (6u << 20));
        }
        qcow2_close(q);
        const uint64_t before = file_size(file);

        q = open_rw(file);
        ASSERT_NE(q, nullptr);
        const auto r = compact(q, compress);
        EXPECT_EQ(r.file_size_before, before);
        EXPECT_GE(r.zero_clusters, 1u);
        if (!compress) {
            // With compression everything is rewritten low in the file
            // already, and truncating suffices.
            EXPECT_GT(r.moved_clusters, 0u);
        }
        if (compress) {
            EXPECT_GE(r.compressed_clusters, 4u);
        }
        EXPECT_EQ(read_all(q), model);
        self_check(q);
        qcow2_close(q);

        // The data that remains, plus the metadata, and nothing more.
        uint64_t data = 0;
        for (uint64_t off = 0; off < model.size(); off += 65536)
            data += std::any_of(model.begin() + off, model.begin() + off + 65536, [](uint8_t b) { return b; }) ? 65536 : 0;
        EXPECT_LE(file_size(file), data + 6 * 65536) << "before " << before;
        EXPECT_EQ(read_all(file), model);
#ifdef QEMU_IMG
        expect_clean(file);
        EXPECT_EQ(qemu_contents(file), model);
#endif
    }
}

TEST_F(Qcow2Features, CompactKeepsSnapshotsAndBitmaps)
{
    const auto file = path("compact-snap.qcow2");
    create(file, 4u << 20, 4096);
    std::vector<uint8_t> model(4u << 20, 0);
    qcow2_t             *q = open_rw(file);
    ASSERT_NE(q, nullptr);
    ASSERT_EQ(qcow2_bitmap_add(q, "live", 0, 1), QCOW2_OK);
    fragment(q, model, 202);
    const auto snapshot = model;
    ASSERT_EQ(qcow2_snapshot_create(q, "s"), QCOW2_OK);
    ASSERT_EQ(qcow2_bitmap_add(q, "kept", 65536, 0), QCOW2_OK);
    fragment(q, model, 203);
    ASSERT_EQ(qcow2_snapshot_delete(q, "s"), QCOW2_OK);
    ASSERT_EQ(qcow2_snapshot_create(q, "t"), QCOW2_OK);
    const auto snapshot_t = model;
    write(q, model, 70000, pattern(300000, 204));
    qcow2_close(q);
    const auto bitmaps = read_bitmaps(read_file(file));
    const uint64_t before = file_size(file);

    q = open_rw(file);
    ASSERT_NE(q, nullptr);
    const auto r = compact(q, 1);
    EXPECT_LT(r.file_size_after, before);
    EXPECT_EQ(read_all(q), model);
    self_check(q);
    qcow2_close(q);

    EXPECT_EQ(read_bitmaps(read_file(file)), bitmaps) << "compaction is no write";
#ifdef QEMU_IMG
    expect_clean(file);
    EXPECT_EQ(qemu_contents(file), model);
    // QEMU applies no snapshot to an image with bitmaps, even disabled ones.
    const auto copy = path("compact-snap-copy.qcow2");
    std::filesystem::copy_file(file, copy);
    ASSERT_EQ(run("bitmap --remove " + copy + " live"), 0);
    ASSERT_EQ(run("bitmap --remove " + copy + " kept"), 0);
    ASSERT_EQ(run("snapshot -a t " + copy), 0);
    EXPECT_EQ(qemu_contents(copy), snapshot_t);
#endif
    q = open_rw(file);
    ASSERT_NE(q, nullptr);
    ASSERT_EQ(qcow2_snapshot_revert(q, "t"), QCOW2_OK);
    EXPECT_EQ(read_all(q), snapshot_t);
    qcow2_close(q);
}

TEST_F(Qcow2Features, CompactOtherKindsOfImages)
{
    // Subclusters over a backing file.
    {
        const auto base = path("cb.raw");
        auto       model = pattern(2u << 20, 205);
        write_file(base, model);
        const auto            file   = path("compact-sc.qcow2");
        qcow2_create_params_t params = {};
        params.path                  = file.c_str();
        params.backing_file          = "cb.raw";
        params.cluster_size          = 32768;
        params.extended_l2           = 1;
        ASSERT_EQ(qcow2_create(&params), QCOW2_OK);
        qcow2_t *q = open_rw(file);
        ASSERT_NE(q, nullptr);
        std::mt19937 rng(206);
        for (int i = 0; i < 100; ++i) {
            const uint64_t len = 1 + rng() % 9000, off = rng() % (model.size() - len);
            if (i % 3)
                write(q, model, off, pattern(len, static_cast<unsigned>(i)));
            else {
                std::vector<uint8_t> z(len, 0);
                write(q, model, off, z);
            }
        }
        ASSERT_EQ(qcow2_discard(q, 0, 1u << 20), QCOW2_OK);
        for (uint64_t off = 0; off < (1u << 20); off += 1024) {
            // Whole 1 KiB subclusters now read as zeroes.
            std::fill_n(model.begin() + static_cast<std::ptrdiff_t>(off), 1024, 0);
        }
        compact(q, 1);
        EXPECT_EQ(read_all(q), model);
        self_check(q);
        qcow2_close(q);
#ifdef QEMU_IMG
        expect_clean(file);
        EXPECT_EQ(qemu_contents(file), model);
#endif
    }

    // Version 2: no zero clusters over a backing file, but the rest works.
    {
        const auto            file   = path("compact-v2.qcow2");
        qcow2_create_params_t params = {};
        params.path                  = file.c_str();
        params.size                  = 4u << 20;
        params.version               = 2;
        ASSERT_EQ(qcow2_create(&params), QCOW2_OK);
        std::vector<uint8_t> model(4u << 20, 0);
        qcow2_t             *q = open_rw(file);
        ASSERT_NE(q, nullptr);
        fragment(q, model, 207);
        const uint64_t before = file_size(file);
        compact(q, 1);
        EXPECT_EQ(read_all(q), model);
        self_check(q);
        qcow2_close(q);
        EXPECT_LT(file_size(file), before);
#ifdef QEMU_IMG
        expect_clean(file);
        EXPECT_EQ(qemu_contents(file), model);
#endif
    }
}

TEST_F(Qcow2Features, CompactDataFileImages)
{
    REQUIRE_QEMU_IMG();
#ifdef QEMU_IMG
    // An external data file: only the metadata is in the image.
    const auto df = path("compact-df.qcow2");
    ASSERT_EQ(run_here("create -q -f qcow2 -o data_file=compact-df.data compact-df.qcow2 4M"), 0);
    qcow2_t *q = open_rw(df);
    ASSERT_NE(q, nullptr);
    std::vector<uint8_t> dmodel(4u << 20, 0);
    fragment(q, dmodel, 209);
    compact(q, 1);
    EXPECT_EQ(read_all(q), dmodel);
    self_check(q);
    qcow2_close(q);
    EXPECT_EQ(run_here("check -q compact-df.qcow2"), 0);
#endif
}

// Any write of a compaction may fail: the image then reads the same, and
// is consistent, or dirty and repaired by the next writable open.
TEST_F(Qcow2Features, InterruptedCompactionIsRepaired)
{
    const auto base = path("compact-fault-base.qcow2");
    create(base, 1u << 20, 4096);
    std::vector<uint8_t> model(1u << 20, 0);
    {
        qcow2_t *q = open_rw(base);
        ASSERT_NE(q, nullptr);
        ASSERT_EQ(qcow2_bitmap_add(q, "b", 65536, 1), QCOW2_OK);
        fragment(q, model, 210);
        ASSERT_EQ(qcow2_snapshot_create(q, "s"), QCOW2_OK);
        write(q, model, 3000, pattern(100000, 211));
        qcow2_close(q);
    }

    bool done = false;
    int  n    = 0;
    for (; !done && (n < 20000); n += (n < 200) ? 1 : 7) {
        SCOPED_TRACE(n);
        const auto file = path("compact-fault.qcow2");
        std::filesystem::remove(file);
        std::filesystem::copy_file(base, file);
        qcow2_t *q = open_rw(file);
        ASSERT_NE(q, nullptr);
        qcow2_compact_options_t o = {};
        qcow2_compact_result_t  r = {};
        o.compress                = 1;
        qcow2_test_writes_left    = n;
        done                      = (qcow2_compact(q, &o, &r) == QCOW2_OK);
        qcow2_test_writes_left    = -1;
        qcow2_close(q);

        if (peek(file, 72, 8) & 1) {
            q = open_rw(file);
            ASSERT_NE(q, nullptr);
            EXPECT_EQ(qcow2_get_read_only_reason(q), 0);
            qcow2_close(q);
        }
        self_check(file, true);
        EXPECT_EQ(read_all(file), model);
        if (::testing::Test::HasFailure())
            return;
    }
    EXPECT_TRUE(done) << "after " << n << " writes";
}

// VHD parents, commit, relink.

TEST_F(Qcow2Features, VhdParents)
{
    // A VHD made by MiniVHD, as 86Box makes them.
    const auto vhd  = path("parent.vhd");
    MVHDGeom   geom = { 306, 4, 17 };
    int        err  = 0;
    MVHDMeta  *m    = mvhd_create_sparse(vhd.c_str(), geom, &err);
    ASSERT_NE(m, nullptr) << err;
    const uint64_t size = mvhd_get_current_size(m);
    auto           data = pattern(size, 101);
    ASSERT_EQ(mvhd_write_sectors(m, 0, static_cast<int>(size / 512), data.data()), 0);
    mvhd_close(m);

    const auto            top    = path("vhd-top.qcow2");
    qcow2_create_params_t params = {};
    params.path                  = top.c_str();
    params.backing_file          = "parent.vhd";
    ASSERT_EQ(qcow2_create(&params), QCOW2_OK);
    qcow2_t *q = open_rw(top);
    ASSERT_NE(q, nullptr);
    EXPECT_EQ(qcow2_get_size(q), size);
    qcow2_info_t info;
    qcow2_get_info(q, &info);
    EXPECT_STREQ(info.backing_format, "vpc");
    EXPECT_EQ(read_all(q), data);
    auto model = data;
    write(q, model, 1001, pattern(3000, 102));
    EXPECT_EQ(read_all(q), model);
    qcow2_close(q);
#ifdef QEMU_IMG
    expect_clean(top);
    EXPECT_EQ(qemu_contents(top), model);

    // A VHD made by QEMU.
    const auto qvhd = path("qparent.vhd");
    const auto raw  = path("qparent.raw");
    write_file(raw, pattern(3u << 20, 103));
    ASSERT_EQ(run("convert -q -O vpc " + raw + " " + qvhd), 0);
    const auto qtop = path("qvhd-top.qcow2");
    ASSERT_EQ(run_here("create -q -f qcow2 -b qparent.vhd -F vpc qvhd-top.qcow2"), 0);
    EXPECT_EQ(read_all(qtop), qemu_contents(qtop));
#endif
}

TEST_F(Qcow2Features, CommitIntoParent)
{
    for (const char *kind : { "qcow2", "raw", "vhd" }) {
        SCOPED_TRACE(kind);
        const std::string name = std::string("commit-base.") + kind;
        const auto        base = path(name.c_str());
        std::vector<uint8_t> model;
        if (!strcmp(kind, "qcow2")) {
            create(base, 2u << 20, 4096);
            model.assign(2u << 20, 0);
            qcow2_t *b = open_rw(base);
            ASSERT_NE(b, nullptr);
            write(b, model, 0, pattern(1u << 20, 111));
            qcow2_close(b);
        } else if (!strcmp(kind, "raw")) {
            model = pattern(2u << 20, 112);
            write_file(base, model);
        } else {
            MVHDGeom  geom = { 120, 4, 17 };
            int       err  = 0;
            MVHDMeta *m    = mvhd_create_sparse(base.c_str(), geom, &err);
            ASSERT_NE(m, nullptr);
            model = pattern(mvhd_get_current_size(m), 113);
            ASSERT_EQ(mvhd_write_sectors(m, 0, static_cast<int>(model.size() / 512), model.data()), 0);
            mvhd_close(m);
        }

        const auto            top    = path((std::string("commit-top-") + kind + ".qcow2").c_str());
        qcow2_create_params_t params = {};
        params.path                  = top.c_str();
        params.backing_file          = name.c_str();
        params.cluster_size          = 4096;
        ASSERT_EQ(qcow2_create(&params), QCOW2_OK);

        qcow2_t *q = open_rw(top);
        ASSERT_NE(q, nullptr);
        write(q, model, 512 * 7, pattern(20000, 114));
        write(q, model, model.size() - 4096, pattern(4096, 115));
        ASSERT_EQ(qcow2_write_zeroes(q, 65536, 8192), QCOW2_OK);
        std::fill_n(model.begin() + 65536, 8192, 0);
        ASSERT_EQ(qcow2_commit(q), QCOW2_OK);
        EXPECT_EQ(read_all(q), model);
        self_check(q);
        qcow2_close(q);
        EXPECT_LT(file_size(top), 64u << 10) << "the overlay is empty";

        if (!strcmp(kind, "qcow2")) {
            EXPECT_EQ(read_all(base), model);
        } else if (!strcmp(kind, "raw")) {
            EXPECT_EQ(read_file(base), model);
        }
#ifdef QEMU_IMG
        expect_clean(top);
        EXPECT_EQ(qemu_contents(top), model);
        if (!strcmp(kind, "qcow2")) {
            expect_clean(base);
        }
#endif
    }
}

TEST_F(Qcow2Features, RelinkToMovedParent)
{
    const auto old_base = path("old-base.qcow2");
    create(old_base, 1u << 20);
    std::vector<uint8_t> model(1u << 20, 0);
    qcow2_t             *b = open_rw(old_base);
    ASSERT_NE(b, nullptr);
    write(b, model, 0, pattern(1u << 20, 121));
    qcow2_close(b);

    const auto top = path("relink.qcow2");
    create(top, 0, 0, "old-base.qcow2");
    std::filesystem::create_directory(directory / "moved");
    const auto new_base = (directory / "moved" / "new-base.qcow2").string();
    std::filesystem::rename(old_base, new_base);

    int error = 0;
    EXPECT_EQ(qcow2_open(top.c_str(), 0, &error), nullptr);
    EXPECT_EQ(error, QCOW2_ERR_BACKING);

    qcow2_open_options_t options = {};
    options.skip_backing         = 1;
    qcow2_t *q                   = qcow2_open_ex(top.c_str(), &options, &error);
    ASSERT_NE(q, nullptr) << qcow2_strerror(error);
    std::vector<uint8_t> buf(512);
    EXPECT_EQ(qcow2_read(q, 0, buf.data(), buf.size()), QCOW2_ERR_BACKING);
    EXPECT_EQ(qcow2_write(q, 0, buf.data(), buf.size()), QCOW2_ERR_BACKING);
    EXPECT_EQ(qcow2_set_backing(q, "nonexistent.qcow2", nullptr), QCOW2_ERR_BACKING);
    ASSERT_EQ(qcow2_set_backing(q, "moved/new-base.qcow2", nullptr), QCOW2_OK);
    EXPECT_EQ(read_all(q), model);
    qcow2_close(q);

    EXPECT_EQ(read_all(top), model);
#ifdef QEMU_IMG
    expect_clean(top);
    EXPECT_NE(output("info " + top).find("moved/new-base.qcow2"), std::string::npos);
    EXPECT_EQ(qemu_contents(top), model);
#endif

    // Removing the backing file needs an image that holds all its data.
    q = open_rw(top);
    ASSERT_NE(q, nullptr);
    ASSERT_EQ(qcow2_commit(q), QCOW2_OK);
    ASSERT_EQ(qcow2_set_backing(q, nullptr, nullptr), QCOW2_OK);
    qcow2_close(q);
    EXPECT_EQ(read_all(top), std::vector<uint8_t>(1u << 20, 0)) << "the data went to the old parent";
}

// Encrypted images are not supported: refused, not misread.
TEST_F(Qcow2Features, EncryptedImagesAreRefused)
{
    REQUIRE_QEMU_IMG();
#ifdef QEMU_IMG
    for (const char *format : { "luks", "aes" }) {
        SCOPED_TRACE(format);
        const auto        file = path((std::string("enc-") + format + ".qcow2").c_str());
        const std::string opts = std::string("encrypt.format=") + format + ",encrypt.key-secret=s0"
            + (strcmp(format, "luks") ? "" : ",encrypt.iter-time=10");
        ASSERT_EQ(run("create -q -f qcow2 --object secret,id=s0,data=pw -o " + opts + " " + file + " 1M"), 0);
        int error = 0;
        EXPECT_EQ(qcow2_open(file.c_str(), 0, &error), nullptr);
        EXPECT_EQ(error, QCOW2_ERR_UNSUPPORTED);
        hdd_image_info_t info = {};
        EXPECT_EQ(hdd_image_probe(file.c_str(), &info), HDD_IMAGE_ERR_UNSUPPORTED);
    }
#endif
}

// Creation options and information.

TEST_F(Qcow2Features, CreationOptions)
{
    struct Case {
        const char *name;
        int         version, prealloc, extl2, refcount_bits;
        uint32_t    cluster;
    };
    const Case cases[] = {
        { "v2", 2, 0, 0, 0, 65536 },       { "prealloc", 3, 1, 0, 0, 65536 }, { "rc1", 3, 0, 0, 1, 4096 },
        { "rc64", 3, 0, 0, 64, 512 },      { "extl2", 3, 1, 1, 8, 16384 },     { "big", 3, 0, 0, 0, 2u << 20 },
    };
    for (const auto &c : cases) {
        SCOPED_TRACE(c.name);
        const auto            file   = path((std::string("opt-") + c.name + ".qcow2").c_str());
        qcow2_create_params_t params = {};
        params.path                  = file.c_str();
        params.size                  = 8u << 20;
        params.version               = c.version;
        params.preallocate_metadata  = c.prealloc;
        params.extended_l2           = c.extl2;
        params.refcount_bits         = c.refcount_bits;
        params.cluster_size          = c.cluster;
        ASSERT_EQ(qcow2_create(&params), QCOW2_OK);

        std::vector<uint8_t> model(8u << 20, 0);
        qcow2_t             *q = open_rw(file);
        ASSERT_NE(q, nullptr);
        qcow2_info_t info;
        qcow2_get_info(q, &info);
        EXPECT_EQ(info.version, c.version);
        EXPECT_EQ(info.cluster_size, c.cluster);
        EXPECT_EQ(info.extended_l2, c.extl2);
        EXPECT_EQ(info.refcount_bits, c.refcount_bits ? c.refcount_bits : 16);
        const uint64_t before = file_size(file);
        write(q, model, 1000, pattern(300000, 141));
        ASSERT_EQ(qcow2_write_zeroes(q, 4096 * 7, 4096 * 3), QCOW2_OK);
        std::fill_n(model.begin() + 4096 * 7, 4096 * 3, 0);
        EXPECT_EQ(read_all(q), model);
        self_check(q);
        qcow2_close(q);
        if (c.prealloc) {
            EXPECT_GE(file_size(file), before) << "no L2 table had to be added";
        }
#ifdef QEMU_IMG
        expect_clean(file);
        EXPECT_EQ(qemu_contents(file), model);
        const auto out = output("info " + file);
        if (c.version == 2) {
            EXPECT_NE(out.find("compat: 0.10"), std::string::npos) << out;
        }
        if (c.extl2) {
            EXPECT_NE(out.find("extended l2: true"), std::string::npos) << out;
        }
#endif
    }

    qcow2_create_params_t bad = {};
    const auto            f   = path("bad.qcow2");
    bad.path                  = f.c_str();
    bad.size                  = 1u << 20;
    bad.extended_l2           = 1;
    bad.cluster_size          = 4096;
    EXPECT_EQ(qcow2_create(&bad), QCOW2_ERR_INVALID_PARAM) << "subclusters need 16 KiB clusters";
    bad.extended_l2   = 0;
    bad.version       = 2;
    bad.refcount_bits = 8;
    EXPECT_EQ(qcow2_create(&bad), QCOW2_ERR_INVALID_PARAM) << "version 2 has 16-bit refcounts";
    bad.version       = 3;
    bad.refcount_bits = 3;
    EXPECT_EQ(qcow2_create(&bad), QCOW2_ERR_INVALID_PARAM);
}

} // namespace
