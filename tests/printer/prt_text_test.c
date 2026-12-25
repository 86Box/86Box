/* Print to the Generic Text Printer and compare the file it writes. The
 * printer is the production code, included here; the parallel port and the
 * timers are stubs. */
#include "../../src/printer/prt_text.c"

#define FILE_NAME "prt-text-generated.txt"

static unsigned checks;
static unsigned failures;

char        usr_path[1024];
uint64_t    TIMER_USEC = 1;
uint64_t    tsc;
uint64_t    ISACONST;
CPU_DEFINE_TEST_STUB();

void  fatal(UNUSED(const char *fmt), ...) { abort(); }
void  timer_add(UNUSED(pc_timer_t *t), UNUSED(void (*cb)(void *)), UNUSED(void *p), UNUSED(int s)) { }
void  timer_enable(UNUSED(pc_timer_t *t)) { }
void  timer_disable(UNUSED(pc_timer_t *t)) { }
void  timer_stop(UNUSED(pc_timer_t *t)) { }
void  timer_on_auto(UNUSED(pc_timer_t *t), UNUSED(double p)) { }
void  lpt_irq(UNUSED(void *p), UNUSED(int r)) { }
int   device_get_instance(void) { return 1; }
void  path_append_filename(char *d, UNUSED(const char *a), const char *b) { strcpy(d, b); }
void  path_slash(UNUSED(char *p)) { }
int   plat_dir_check(UNUSED(char *p)) { return 1; }
int   plat_dir_create(UNUSED(char *p)) { return 0; }
void  plat_tempfile(char *d, UNUSED(char *p), char *s) { strcpy(d, s); }
FILE *plat_fopen(UNUSED(const char *p), UNUSED(const char *m)) { return fopen(FILE_NAME, "ab"); }

void *
lpt_attach_ex(UNUSED(int port), UNUSED(void (*wd)(uint8_t, void *)), UNUSED(void (*wc)(uint8_t, void *)),
              UNUSED(void (*st)(uint8_t, uint8_t, void *)), UNUSED(uint8_t (*rs)(void *)), UNUSED(uint8_t (*rc)(void *)),
              UNUSED(void (*ed)(uint8_t, uint8_t, void *)), UNUSED(void (*er)(uint8_t, void *)), void *p)
{
    return p;
}

/* Print the text and close the printer. In the text, \1 lets the printer time
 * out and \2 initializes it. */
static void
check(const char *text, const char *expected)
{
    char    output[8192];
    size_t  size = 0;
    prnt_t *dev  = prnt_init(&lpt_prt_text_device);

    write_ctrl(0x0c, dev);
    for (; *text; text++) {
        if (*text == '\1')
            timeout_timer(dev);
        else if (*text == '\2') {
            write_ctrl(0x08, dev);
            write_ctrl(0x0c, dev);
        } else {
            write_data(*text, dev);
            write_ctrl(0x0d, dev);
            write_ctrl(0x0c, dev);
        }
    }
    prnt_close(dev);

    FILE *file = fopen(FILE_NAME, "rb");
    if (file) {
        size = fread(output, 1, sizeof(output) - 1, file);
        fclose(file);
        remove(FILE_NAME);
    }
    output[size] = 0;

    checks++;
    if (strcmp(output, expected)) {
        fprintf(stderr, "check %u: expected \"%s\", got \"%s\"\n", checks, expected, output);
        failures++;
    }
}

int
main(void)
{
    char page[8192];
    char printed[8192];
    char row[81];

    memset(row, 'x', 80);
    row[80] = 0;

    /* Pages that end with a line feed. */
    check("", "");
    check("one\r\ntwo\r\n", "one\ntwo\n");
    check("one\r\ntwo\r\n\f", "one\ntwo\n");
    check("one\r\n\ftwo\r\n\f", "one\n\ftwo\n");
    check("one\r\n\r\n\f", "one\n\n");

    /* Pages that end within a line. */
    check("one", "one");
    check("one\f", "one");
    check("one\r\ntwo\f", "one\ntwo");
    check("one\r\f", "one");
    check("one\ftwo\r\n", "one\ftwo\n");

    /* The printer times out within a line, and after one. */
    check("Name: \1Smith\r\n", "Name: \fSmith\n");
    check("one\r\n\1two\r\n", "one\n\ftwo\n");

    /* Initializing the printer discards the page. */
    check("one\r\ntwo\r\n\2x\r\n", "x\n");

    /* The last column. */
    snprintf(page, sizeof(page), "%s\r\n\f", row);
    snprintf(printed, sizeof(printed), "%s\n", row);
    check(page, printed);
    snprintf(page, sizeof(page), "%s", row);
    check(page, row);
    snprintf(page, sizeof(page), "%sy", row);
    check(page, page);

    /* A full page, ended by a line feed or by the last column. */
    page[0] = printed[0] = 0;
    for (int i = 0; i < 65; i++) {
        strcat(page, "a\r\n");
        strcat(printed, "a\n");
    }
    strcat(page, "z");
    strcat(printed, "z");
    check(page, printed);
    strcat(page, "\r\n");
    strcat(printed, "\n");
    check(page, printed);
    strcat(page, "b");
    strcat(printed, "\fb");
    check(page, printed);
    page[65 * 3]    = 0;
    printed[65 * 2] = 0;
    strcat(page, row);
    strcat(printed, row);
    check(page, printed);

    printf("Text printer: %u checks, %u failures\n", checks, failures);
    return failures != 0;
}
