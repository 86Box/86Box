/* Print to the Generic PostScript Printer and compare the PostScript files it
 * writes. The printer is the production code, included here; the parallel port
 * and the timers are stubs, and there is no Ghostscript. */
#include "../../src/printer/prt_ps.c"

#define FILE_NAME "prt-ps-generated.ps"
#define DATA(s)   s, sizeof(s) - 1

static unsigned checks;
static unsigned failures;
static unsigned files;
static int      language;

char        usr_path[1024];
uint64_t    TIMER_USEC = 1;
uint64_t    tsc;
uint64_t    ISACONST;
int         cpu_use_dynarec;
CPU_DEFINE_TEST_STUB();

void  fatal(UNUSED(const char *fmt), ...) { abort(); }
void  pclog(UNUSED(const char *fmt), ...) { }
void  update_tsc(void) { }
void  timer_add(UNUSED(pc_timer_t *t), UNUSED(void (*cb)(void *)), UNUSED(void *p), UNUSED(int s)) { }
void  timer_enable(UNUSED(pc_timer_t *t)) { }
void  timer_disable(UNUSED(pc_timer_t *t)) { }
void  timer_stop(UNUSED(pc_timer_t *t)) { }
void  timer_on_auto(UNUSED(pc_timer_t *t), UNUSED(double p)) { }
void  lpt_irq(UNUSED(void *p), UNUSED(int r)) { }
int   device_get_instance(void) { return 1; }
int   device_get_config_int(UNUSED(const char *n)) { return language; }
void *dynld_module(UNUSED(const char *n), UNUSED(dllimp_t *t)) { return NULL; }
void  dynld_close(UNUSED(void *h)) { }
int   ui_msgbox(UNUSED(int f), UNUSED(char *m)) { return 0; }
char *plat_get_string(UNUSED(int id)) { return ""; }
void  plat_get_exe_name(char *s, UNUSED(int size)) { *s = 0; }
char *path_get_filename(char *s) { return s; }
int   plat_dir_check(UNUSED(char *p)) { return 1; }
int   plat_dir_create(UNUSED(char *p)) { return 0; }
void  plat_remove(UNUSED(char *p)) { }
FILE *plat_fopen(UNUSED(const char *p), const char *m) { return fopen(FILE_NAME, m); }

void
plat_tempfile(char *d, UNUSED(char *p), char *s)
{
    files++;
    strcpy(d, s);
}

void *
lpt_attach_ex(UNUSED(int port), UNUSED(void (*wd)(uint8_t, void *)), UNUSED(void (*wc)(uint8_t, void *)),
              UNUSED(void (*st)(uint8_t, uint8_t, void *)), UNUSED(uint8_t (*rs)(void *)), UNUSED(uint8_t (*rc)(void *)),
              UNUSED(void (*ed)(uint8_t, uint8_t, void *)), UNUSED(void (*er)(uint8_t, void *)), void *p)
{
    return p;
}

/* Send the data and close the printer. All documents end up in one file, but
 * are counted. */
static void
check(int lang, const char *data, size_t length, const char *expected, size_t expected_length, unsigned expected_files)
{
    static char output[3 * POSTSCRIPT_BUFFER_LENGTH];
    size_t      size = 0;

    language = lang;
    files    = 0;

    ps_t *dev = ps_init(&lpt_prt_ps_device);
    for (size_t i = 0; i < length; i++) {
        ps_write_data(data[i], dev);
        ps_strobe(1, 0, dev);
    }
    ps_close(dev);

    FILE *file = fopen(FILE_NAME, "rb");
    if (file) {
        size = fread(output, 1, sizeof(output), file);
        fclose(file);
        remove(FILE_NAME);
    }

    checks++;
    if ((size != expected_length) || memcmp(output, expected, size) || (files != expected_files)) {
        fprintf(stderr, "check %u: expected %zu bytes in %u files, got %zu bytes in %u files\n",
                checks, expected_length, expected_files, size, files);
        failures++;
    }
}

int
main(void)
{
    static char data[2 * POSTSCRIPT_BUFFER_LENGTH + 2];

    /* Plain documents, ended by Ctrl+D. */
    check(LANG_PS, DATA("\x04%!PS\r\nshowpage\r\n\x04"), DATA("%!PS\r\nshowpage\r\n"), 1);
    check(LANG_PS, DATA("one\n\x04two\n\x04"), DATA("one\ntwo\n"), 2);
    check(LANG_PS, DATA("a\0b\x01" "c\x11\x1b"), DATA("a bc"), 1);
    check(LANG_PS, DATA("\x1b%-12345X@PJL ENTER LANGUAGE=POSTSCRIPT\n%!PS\n"),
          DATA("%-12345X@PJL ENTER LANGUAGE=POSTSCRIPT\n%!PS\n"), 1);

    /* TBCP documents, ended by the universal exit code or Ctrl+D. */
    check(LANG_PS, DATA("\x01M%!PS\r\n[\x8b\0\0\x80?\x02\x7f\r\n\x1b%-12345X"),
          DATA("%!PS\r\n[\x8b\0\0\x80?\x02\x7f\r\n"), 1);
    check(LANG_PS, DATA("\x01M\x01" "A\x01" "C\x01" "D\x01" "E\x01Q\x01S\x01T\x01[\x01\\M\x1b%-12345X"),
          DATA("\x01\x03\x04\x05\x11\x13\x14\x1b\x1cM"), 1);
    check(LANG_PS, DATA("\x01Mone\0\x1b%-12345X\x01Mtwo\0\x04three\0"), DATA("one\0two\0three "), 3);
    check(LANG_PS, DATA("\x01M\x03" "a\x05\x11" "b\x13\x14" "c\x1c"), DATA("abc"), 1);

    /* Not quite the universal exit code. */
    check(LANG_PS, DATA("\x01M\x1b%-1\x1b\x1b%-12345Y"), DATA("\x1b%-1\x1b\x1b%-12345Y"), 1);

    /* Raw data is untouched. */
    check(LANG_RAW, DATA("\x01M\0\x04\x01" "A\n\r\n\x1b%-12345X"), DATA("\x01M\0\x04\x01" "A\n\r\n\x1b%-12345X"), 1);
    check(LANG_RAW, DATA("\0one"), DATA("\0one"), 1);

    /* Longer than the buffer. */
    data[0] = 0x01;
    data[1] = 'M';
    for (size_t i = 2; i < sizeof(data); i++)
        data[i] = (i & 1) ? 0x00 : 0xff;
    check(LANG_PS, data, sizeof(data), data + 2, sizeof(data) - 2, 1);

    printf("PostScript printer: %u checks, %u failures\n", checks, failures);
    return failures != 0;
}
