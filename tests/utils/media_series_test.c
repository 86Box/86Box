/* media_series.c: finding the numbered files around one, and going through the list. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <86box/86box.h>
#include <86box/plat_dir.h>
#include <86box/media_series.h>

static int failed;

#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond);  \
            failed = 1;                                                                \
        }                                                                              \
    } while (0)

/* The directory the stub lists. */
static const char  *dir_expected;
static char *const *dir_names;
static int          dir_count;
static int          lists, frees;

int
plat_dir_list_files(const char *path, char ***names)
{
    lists++;
    if (strcmp(path, dir_expected))
        return -1;
    *names = (char **) dir_names;
    return dir_count;
}

void
plat_dir_free_list(char **names, int count)
{
    frees++;
    CHECK((names == dir_names) && (count == dir_count));
}

/* Makes the series of path from the names, which are separated by '|', and compares it with the wanted paths,
   likewise separated and with the current one after a '>'. */
static void
expect(int line, int listed, const char *path, const char *names, const char *wanted)
{
    media_series_t s;
    char           buf[2048];
    char           got[2048] = "";
    char          *list[64];
    int            count = 0;

    snprintf(buf, sizeof(buf), "%s", names);
    for (char *p = strtok(buf, "|"); p != NULL; p = strtok(NULL, "|"))
        list[count++] = p;

    const int ret = media_series_from_names(&s, path, list, count);
    for (int i = 0; i < s.count; i++) {
        strcat(got, i ? "|" : "");
        strcat(got, (i == s.index) ? ">" : "");
        strcat(got, s.paths[i]);
    }
    if (strcmp(got, wanted) || (!!ret != listed)) {
        fprintf(stderr, "line %d: %s: returned %d with %s, not %d with %s\n", line, path, ret, got, listed, wanted);
        failed = 1;
    }
    media_series_free(&s);
}

#define EXPECT(path, names, wanted)          expect(__LINE__, 1, path, names, wanted)
#define EXPECT_UNLISTED(path, names, wanted) expect(__LINE__, 0, path, names, wanted)

static void
test_match(void)
{
    EXPECT("d/Disk02.img", "Disk03.img|readme.txt|Disk01.img|Disk02.img", "d/Disk01.img|>d/Disk02.img|d/Disk03.img");
    EXPECT("Disk1.img", "Disk1.img|Disk2.img", ">Disk1.img|Disk2.img");
    EXPECT("/Disk1.img", "Disk1.img|Disk2.img", ">/Disk1.img|/Disk2.img");
    EXPECT("1.img", "0.img|1.img|2.img", "0.img|>1.img|2.img");

    /* The last number that has a neighbour counts. */
    EXPECT("Disk 1 of 3.img", "Disk 1 of 3.img|Disk 2 of 3.img|Disk 3 of 3.img",
           ">Disk 1 of 3.img|Disk 2 of 3.img|Disk 3 of 3.img");
    EXPECT("Game 2 (Disc 1).cue", "Game 2 (Disc 1).cue|Game 2 (Disc 2).cue|Game 1 (Disc 1).cue|Game 2 (Disc 1).bin",
           ">Game 2 (Disc 1).cue|Game 2 (Disc 2).cue");
    EXPECT("DOS 6.22 Disk 2 (1994).img", "DOS 6.22 Disk 2 (1994).img|DOS 6.22 Disk 1 (1994).img|DOS 6.22 Disk 3 (1993).img",
           "DOS 6.22 Disk 1 (1994).img|>DOS 6.22 Disk 2 (1994).img");

    /* Never the extension. */
    EXPECT("disk.86f", "disk.86f|disk.87f|disk.85f", ">disk.86f");
    EXPECT("disk1.86f", "disk1.86f|disk2.86f|disk1.87f", ">disk1.86f|disk2.86f");
    EXPECT("disk1.img", "disk1.img|disk2.ima", ">disk1.img");
    EXPECT("disk1", "disk1|disk2|disk2.img", ">disk1|disk2");

    /* Only contiguous numbers. */
    EXPECT("d2.img", "d1.img|d2.img|d4.img|d5.img", "d1.img|>d2.img");
    EXPECT("d4.img", "d1.img|d2.img|d4.img", ">d4.img");
    EXPECT("d4.img", "d4.img|d4x.img|xd5.img|d.img|d5|d05x.img", ">d4.img");

    /* ASCII case doesn't matter; the current path stays as it was given. */
    EXPECT("DISK1.IMG", "disk1.img|Disk2.Img", ">DISK1.IMG|Disk2.Img");

    /* No digits, not there at all, or nothing there. */
    EXPECT("disk.img", "disk.img|disk1.img", ">disk.img");
    EXPECT_UNLISTED("d/disk2.img", "disk1.img|disk3.img", ">d/disk2.img");
    EXPECT_UNLISTED("disk2.img", "", ">disk2.img");
}

static void
test_numbers(void)
{
    /* By value, not as text. */
    EXPECT("d9.img", "d10.img|d11.img|d8.img|d9.img", "d8.img|>d9.img|d10.img|d11.img");
    EXPECT("d09.img", "d10.img|d08.img|d09.img", "d08.img|>d09.img|d10.img");
    EXPECT("d99.img", "d99.img|d100.img", ">d99.img|d100.img");

    /* Several of one number: the same padding, then the shortest. */
    EXPECT("d1.img", "d1.img|d02.img|d2.img|d002.img", ">d1.img|d2.img");
    EXPECT("d01.img", "d01.img|d2.img|d002.img|d02.img", ">d01.img|d02.img");
    EXPECT("d0001.img", "d0001.img|d002.img|d02.img", ">d0001.img|d02.img");
    EXPECT("d9.img", "d9.img|d010.img|d10.img", ">d9.img|d10.img");
    /* The current file stands for its own number. */
    EXPECT("d01.img", "d1.img|d01.img|d001.img|d2.img", ">d01.img|d2.img");

    /* Longer than any integer type. */
    EXPECT("d99999999999999999999999999999999999999999.img",
           "d99999999999999999999999999999999999999999.img|d100000000000000000000000000000000000000000.img|"
           "d99999999999999999999999999999999999999998.img|d18446744073709551616.img",
           "d99999999999999999999999999999999999999998.img|>d99999999999999999999999999999999999999999.img|"
           "d100000000000000000000000000000000000000000.img");
}

static void
test_move(void)
{
    char          *names[] = { "d1.img", "d2.img", "d3.img" };
    media_series_t s;

    CHECK(media_series_from_names(&s, "d2.img", names, 3));
    CHECK(!strcmp(media_series_peek(&s, 1), "d3.img") && !strcmp(media_series_peek(&s, -5), "d1.img"));
    CHECK((media_series_peek(&s, 0) == NULL) && (s.index == 1));
    CHECK(!strcmp(media_series_move(&s, 1), "d3.img") && (s.index == 2));
    CHECK((media_series_peek(&s, 1) == NULL) && (media_series_move(&s, 1) == NULL) && (s.index == 2));
    CHECK(media_series_move(&s, -1) && media_series_move(&s, -1) && (s.index == 0));
    CHECK((media_series_move(&s, -1) == NULL) && (s.index == 0));

    media_series_free(&s);
    CHECK((s.count == 0) && (s.paths == NULL));
    CHECK((media_series_peek(&s, 1) == NULL) && (media_series_peek(&s, -1) == NULL) && (media_series_move(&s, 1) == NULL));
    media_series_free(&s);
}

static void
test_directory(void)
{
    char          *names[] = { "d1.img", "d2.img" };
    media_series_t s;

    dir_names = names;
    dir_count = 2;

    dir_expected = "some/dir/";
    CHECK(media_series_from_directory(&s, "some/dir/d1.img"));
    CHECK((s.count == 2) && !strcmp(s.paths[1], "some/dir/d2.img"));
    media_series_free(&s);

    dir_expected = "/";
    CHECK(media_series_from_directory(&s, "/d1.img") && (s.count == 2));
    media_series_free(&s);

    dir_expected = ".";
    CHECK(media_series_from_directory(&s, "d1.img") && (s.count == 2));
    media_series_free(&s);
#ifdef _WIN32
    dir_expected = "C:\\x\\";
    CHECK(media_series_from_directory(&s, "C:\\x\\d2.img") && (s.count == 2) && !strcmp(s.paths[0], "C:\\x\\d1.img"));
    media_series_free(&s);
#endif
    CHECK(frees == lists);

    /* Can't be read: the file alone. */
    dir_expected = "elsewhere";
    CHECK(!media_series_from_directory(&s, "some/d1.img"));
    CHECK((s.count == 1) && !strcmp(s.paths[0], "some/d1.img"));
    CHECK(frees == (lists - 1));
    media_series_free(&s);
}

int
main(void)
{
    test_match();
    test_numbers();
    test_move();
    test_directory();

    if (!failed)
        printf("media series tests passed\n");
    return failed;
}
