/* Migration of the old network card modem to the modem device of a COM port. */
#include "../../src/config.c"

#define SECTION "Standard Hayes-compliant Modem #"
#define PORTS   "Ports (COM & LPT)"

const device_t char_modem_device = {
    .name          = "Standard Hayes-compliant Modem",
    .internal_name = "char_modem"
};

static const char *nvr_prefix;
static unsigned    failures;

#define CHECK(e)                                                    \
    do {                                                            \
        if (!(e)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #e); \
            failures++;                                             \
        }                                                           \
    } while (0)

#ifdef _WIN32
size_t
mbstoc16s(uint16_t dst[], const char src[], int len)
{
    return MultiByteToWideChar(CP_UTF8, 0, src, -1, (LPWSTR) dst, len);
}
#else
#    include <strings.h>
int
stricmp(const char *a, const char *b)
{
    return strcasecmp(a, b);
}
#endif

const char *
machine_get_internal_name(void)
{
    return "test";
}

char *
nvr_path(char *str)
{
    static char path[1024];

    snprintf(path, sizeof(path), "%s%s", nvr_prefix, str);
    return path;
}

FILE *
nvr_fopen(char *str, char *mode)
{
    return fopen(nvr_path(str), mode);
}

static void
set_profile(const char *fn, const char *data)
{
    char temp[64];

    snprintf(temp, sizeof(temp), "%s", fn);
    remove(nvr_path(temp));
    if (data != NULL) {
        FILE *f = nvr_fopen(temp, "wb");
        if (f == NULL)
            exit(1);
        fputs(data, f);
        fclose(f);
    }
}

static int
has_profile(const char *fn, const char *data)
{
    char  temp[64];
    char  buf[64] = "";
    FILE *f;

    snprintf(temp, sizeof(temp), "%s", fn);
    f = nvr_fopen(temp, "rb");
    if (f == NULL)
        return data == NULL;
    size_t len = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    return (data != NULL) && (len == strlen(data)) && !strcmp(buf, data);
}

static void
start(void)
{
    char temp[64];

    ini_close(config);
    config = ini_new();
    for (int i = 1; i <= 4; i++) {
        snprintf(temp, sizeof(temp), "test_modem_%d.nvr", i);
        set_profile(temp, NULL);
        snprintf(temp, sizeof(temp), "test_net_modem_%d.nvr", i);
        set_profile(temp, NULL);
    }
}

static int
is_str(const char *section, const char *name, const char *val)
{
    const char *p = ini_get_string(config, section, name, NULL);

    return ((p == NULL) || (val == NULL)) ? (p == val) : !strcmp(p, val);
}

int
main(int argc, char *argv[])
{
    if (argc != 2)
        return 1;
    nvr_prefix = argv[1];

    /* Nothing to migrate. */
    start();
    ini_set_string(config, "Network", "net_01_card", "ne2k");
    ini_set_string(config, SECTION "1", "phonebook_file", "char.txt");
    set_profile("test_modem_1.nvr", "char");
    migrate_net_modem();
    CHECK(is_str("Network", "net_01_card", "ne2k"));
    CHECK(is_str(SECTION "1", "phonebook_file", "char.txt"));
    CHECK(ini_find_section(config, PORTS) == NULL);
    CHECK(has_profile("test_modem_1.nvr", "char"));

    /* Modem with default settings, next to another card. */
    start();
    ini_set_string(config, "Network", "net_01_card", "modem");
    ini_set_string(config, "Network", "net_01_net_type", "slirp");
    ini_set_string(config, "Network", "net_02_card", "ne2k");
    ini_set_string(config, "Network", "net_02_net_type", "pcap");
    set_profile("test_modem_1.nvr", "one");
    migrate_net_modem();
    CHECK(is_str("Network", "net_01_card", NULL));
    CHECK(is_str("Network", "net_01_net_type", NULL));
    CHECK(is_str("Network", "net_02_card", "ne2k"));
    CHECK(is_str("Network", "net_02_net_type", "pcap"));
    CHECK(is_str(PORTS, "serial1_device", "char_modem"));
    CHECK(ini_find_section(config, SECTION "1") == NULL);
    CHECK(has_profile("test_modem_1.nvr", "one"));

    /* Configuration from when there was only one card, in place of another device. */
    start();
    ini_set_string(config, "Network", "net_card", "modem");
    ini_set_string(config, "Network", "net_type", "2");
    ini_set_int(config, SECTION "1", "port", 1);
    ini_set_int(config, SECTION "1", "baudrate", 57600);
    ini_set_int(config, SECTION "1", "listen_port", 2323);
    ini_set_string(config, SECTION "2", "phonebook_file", "stale.txt");
    ini_set_string(config, PORTS, "serial2_device", "stdio");
    ini_set_int(config, PORTS, "serial2_passthrough_enabled", 1);
    set_profile("test_net_modem_1.nvr", "legacy");
    migrate_net_modem();
    CHECK(is_str("Network", "net_card", NULL));
    CHECK(is_str("Network", "net_type", NULL));
    CHECK(is_str(PORTS, "serial1_device", NULL));
    CHECK(is_str(PORTS, "serial2_device", "char_modem"));
    CHECK(is_str(PORTS, "serial2_passthrough_enabled", NULL));
    CHECK(ini_find_section(config, SECTION "1") == NULL);
    CHECK(ini_get_int(config, SECTION "2", "listen_port", 0) == 2323);
    CHECK(is_str(SECTION "2", "port", NULL));
    CHECK(is_str(SECTION "2", "baudrate", NULL));
    CHECK(is_str(SECTION "2", "phonebook_file", NULL));
    CHECK(has_profile("test_modem_2.nvr", "legacy"));

    /* Two modems with their numbers swapped, only one of which has stored settings. */
    start();
    ini_set_string(config, "Network", "net_01_card", "modem");
    ini_set_string(config, "Network", "net_02_card", "modem");
    ini_set_int(config, SECTION "1", "port", 1);
    ini_set_string(config, SECTION "1", "phonebook_file", "one.txt");
    ini_set_int(config, SECTION "2", "port", 0);
    ini_set_string(config, SECTION "2", "phonebook_file", "two.txt");
    set_profile("test_modem_2.nvr", "two");
    migrate_net_modem();
    CHECK(is_str(PORTS, "serial1_device", "char_modem"));
    CHECK(is_str(PORTS, "serial2_device", "char_modem"));
    CHECK(is_str(SECTION "1", "phonebook_file", "two.txt"));
    CHECK(is_str(SECTION "2", "phonebook_file", "one.txt"));
    CHECK(has_profile("test_modem_1.nvr", "two"));
    CHECK(has_profile("test_modem_2.nvr", NULL));

    /* The old number is also that of a modem already on a COM port: both used these settings. */
    start();
    ini_set_string(config, "Network", "net_01_card", "modem");
    ini_set_int(config, SECTION "1", "port", 3);
    ini_set_string(config, SECTION "1", "phonebook_file", "shared.txt");
    ini_set_string(config, PORTS, "serial1_device", "char_modem");
    set_profile("test_modem_1.nvr", "shared");
    migrate_net_modem();
    CHECK(is_str(PORTS, "serial1_device", "char_modem"));
    CHECK(is_str(PORTS, "serial4_device", "char_modem"));
    CHECK(is_str(SECTION "1", "phonebook_file", "shared.txt"));
    CHECK(is_str(SECTION "4", "phonebook_file", "shared.txt"));
    CHECK(has_profile("test_modem_1.nvr", "shared"));
    CHECK(has_profile("test_modem_4.nvr", "shared"));

    /* Only the first of two modems on the same port worked. */
    start();
    ini_set_string(config, "Network", "net_02_card", "modem");
    ini_set_string(config, "Network", "net_03_card", "modem");
    ini_set_string(config, SECTION "2", "phonebook_file", "two.txt");
    ini_set_string(config, SECTION "3", "phonebook_file", "three.txt");
    migrate_net_modem();
    CHECK(is_str("Network", "net_02_card", NULL));
    CHECK(is_str("Network", "net_03_card", NULL));
    CHECK(is_str(PORTS, "serial1_device", "char_modem"));
    CHECK(is_str(SECTION "1", "phonebook_file", "two.txt"));
    CHECK(ini_find_section(config, SECTION "2") == NULL);
    CHECK(ini_find_section(config, SECTION "3") == NULL);

    start();
    ini_close(config);
    return failures != 0;
}
