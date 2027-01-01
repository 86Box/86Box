/* Tests for the ISA ROM cards, with ROM files and DiskOnChips. The cards, the
 * chips, the ROMs and the timers are included directly, with the bus and the
 * configuration file replaced by stubs. The numbers in here are those of the
 * configuration files and of the data sheet, not the names that the code has
 * for them, so that a change of one is noticed. */
#ifdef _WIN32
#    include <direct.h>
#    include <fcntl.h>
#    include <io.h>
#    define path_mkdir(path) _mkdir(path)
#else
#    include <unistd.h>
#    define path_mkdir(path) mkdir(path, 0700)
#endif
#include <sys/stat.h>
#include "../../src/device/flash_nand.c"
#include "../../src/disk/hdd_file_io.c"

/* How many flash arrays are open, to see that each is closed. */
static int arrays;

static nand_t *
count_open(const nand_part_t *part, int chips, const char *path)
{
    nand_t *ret = nand_open(part, chips, path);

    arrays += (ret != NULL);

    return ret;
}

static void
count_close(nand_t *nand)
{
    arrays -= (nand != NULL);
    nand_close(nand);
}

#define nand_open  count_open
#define nand_close count_close

#include "../../src/device/diskonchip.c"
#include "../../src/disk/diskonchip_image.c"
#include "../../src/device/diskonchip_socket.c"
#include "../../src/mem/rom.c"
#include "../../src/device/isarom.c"
#include "../../src/timer.c"

#define MAX_MAPPINGS 32
#define MAX_SETTINGS 64
#define CARDS        4

cpu_state_t cpu_state;
uint64_t    tsc;
int         cpu_use_dynarec;
vga_window_t vga_window;
char        usr_path[1024] = ".";
int         isarom_type[ISAROM_MAX];

/* For rom.c. */
int           bios_only;
uint8_t      *rom;
uint32_t      biosmask;
uint32_t      biosaddr;
mem_mapping_t bios_mapping;
mem_mapping_t bios_high_mapping;
rom_path_t    rom_paths;
rom_path_t    asset_paths;
CPU          *cpu_s;

const device_t device_none = { .name = "None", .internal_name = "none" };

static int  failures;
static int  warnings;
static char warned[4096]; /* The last one. */
static char opened[2048]; /* The last file of the ROM set that was asked for. */

static const char *rom_set; /* What all files of the ROM set are, or NULL if there are none, but... */
static int         no_boot_rom; /* ...the boot ROM of the DiskOnChip, which is there unless this is set. */

/* The configuration file: the card, a name, and a value. */
static struct {
    int         card;
    const char *name;
    const char *value;
} settings[MAX_SETTINGS];
static int num_settings;

/* The devices. */
static const device_t *current;
static int             instance;
static struct {
    const device_t *dev;
    void           *priv;
} cards[CARDS + 1];

static mem_mapping_t *mappings[MAX_MAPPINGS];
static int            num_mappings;

static pc_timer_t idle; /* The emulator always has a timer running. */

#define CHECK(x)                                                         \
    do {                                                                 \
        if (!(x)) {                                                      \
            printf("%s:%d: check failed: %s\n", __func__, __LINE__, #x); \
            failures++;                                                  \
        }                                                                \
    } while (0)

/* clang-format off */
void video_record_tsc_changed(UNUSED(uint64_t new_tsc)) { }
void fatal(const char *fmt, ...) { puts(fmt); abort(); }
void pclog(UNUSED(const char *fmt), ...) { }
void pclog_ex(UNUSED(const char *fmt), UNUSED(va_list ap)) { }
void rivatimer_init(void) { }
void update_tsc(void) { }
void update_tsc_write(UNUSED(uint64_t new_tsc)) { }
void plat_remove(char *path) { remove(path); }
int plat_getcwd(UNUSED(char *bufp), UNUSED(int max)) { return 0; }
void path_normalize(UNUSED(char *path)) { }
int device_get_instance(void) { return instance; }
const char *device_get_internal_name(const device_t *dev) { return (dev != NULL) ? dev->internal_name : ""; }
uint8_t random_generate(void) { return 1; }
FILE *nvr_fopen(char *str, char *mode) { return fopen(str, mode); }
void mem_set_access(UNUSED(uint8_t bitmap), UNUSED(int mode), UNUSED(uint32_t base), UNUSED(uint32_t size), UNUSED(uint16_t access)) { }
void mem_mapping_set_exec(mem_mapping_t *map, uint8_t *exec) { map->exec = exec; }
/* clang-format on */

int
path_abs(char *path)
{
#ifdef _WIN32
    if ((path[0] != '\0') && (path[1] == ':'))
        return 1;
#endif
    return path[0] == '/';
}

int
plat_dir_check(char *path)
{
    struct stat st;

    return (stat(path, &st) == 0) && S_ISDIR(st.st_mode);
}

void
path_get_dirname(char *dest, const char *path)
{
    const char *slash = strrchr(path, '/');

#ifdef _WIN32
    if ((slash == NULL) || (strrchr(slash, '\\') != NULL))
        slash = strrchr(path, '\\');
#endif
    if (slash == NULL)
        strcpy(dest, ".");
    else if (slash == path)
        strcpy(dest, "/");
    else
        snprintf(dest, slash - path + 1, "%s", path);
}

FILE *
plat_fopen(const char *path, const char *mode)
{
    if (!strcmp(path, "romset/hdd/diskonchip/doc2000_ipl.bin")) {
        FILE *fp = no_boot_rom ? NULL : tmpfile();

        if (fp != NULL) {
            fwrite("\x55\xaa\x10", 1, 3, fp);
            for (int i = 3; i < 128; i++)
                fputc(0, fp);
            rewind(fp);
        }
        return fp;
    }

    if (!strncmp(path, "romset/", 7)) {
        snprintf(opened, sizeof(opened), "%s", path);
        if (rom_set == NULL)
            return NULL;
        path = rom_set;
    }

    /* Windows has this error for a directory, where the others have EEXIST. */
    if ((strchr(mode, 'x') != NULL) && plat_dir_check((char *) path)) {
        errno = EACCES;
        return NULL;
    }

#ifdef _WIN32
    /* As in qt_platform.cpp: not all C libraries there have the x. */
    if (strchr(mode, 'x') != NULL) {
        int fd = _open(path, _O_CREAT | _O_EXCL | _O_BINARY | _O_RDWR, _S_IREAD | _S_IWRITE);

        return (fd < 0) ? NULL : _fdopen(fd, "w+b");
    }
#endif
    return fopen(path, mode);
}

int
plat_file_check(const char *path)
{
    struct stat st;
    FILE       *fp  = plat_fopen(path, "rb");
    int         ret = (fp != NULL) && (fstat(fileno(fp), &st) == 0) && !S_ISDIR(st.st_mode);

    if (fp != NULL)
        fclose(fp);

    return ret;
}

void
warning(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(warned, sizeof(warned), fmt, ap);
    va_end(ap);
    warnings++;
}

/* The value in the configuration file, or the default, from the card's own list. */
static const device_config_t *
find_setting(const char *name, int kind, const char **value)
{
    const device_config_t *cfg = current->config;

    while ((cfg->type != CONFIG_END) && strcmp(cfg->name, name))
        cfg++;
    CHECK(cfg->type != CONFIG_END);
    CHECK((cfg->type & 0xf0) == kind);

    *value = NULL;
    for (int i = 0; i < num_settings; i++) {
        if ((settings[i].card == instance) && !strcmp(settings[i].name, name))
            *value = settings[i].value;
    }

    return cfg;
}

int
device_get_config_int(const char *name)
{
    const char            *value;
    const device_config_t *cfg = find_setting(name, CONFIG_TYPE_INT, &value);

    return (value != NULL) ? atoi(value) : cfg->default_int;
}

int
device_get_config_hex20(const char *name)
{
    const char            *value;
    const device_config_t *cfg = find_setting(name, CONFIG_TYPE_HEX20, &value);

    return (value != NULL) ? (int) strtol(value, NULL, 16) : cfg->default_int;
}

const char *
device_get_config_string(const char *name)
{
    const char            *value;
    const device_config_t *cfg = find_setting(name, CONFIG_TYPE_STRING, &value);

    if (value == NULL)
        value = cfg->default_string;

    return (value != NULL) ? value : "";
}

const char *
device_get_config_bios(const char *name)
{
    return device_get_config_string(name);
}

/* As in device.c, from the lists of ROMs in the settings: a name that is not known gets the default. */
const char *
device_get_bios_file(const device_t *dev, const char *internal_name, unsigned int file_no)
{
    for (const device_config_t *cfg = dev->config; cfg->type != CONFIG_END; cfg++) {
        if (cfg->type != CONFIG_BIOS)
            continue;
        for (const device_config_bios_t *bios = cfg->bios; bios->files_no != 0; bios++) {
            if (!strcmp(bios->internal_name, internal_name))
                return (file_no < (unsigned int) bios->files_no) ? bios->files[file_no] : NULL;
        }
        if (strcmp(internal_name, cfg->default_string))
            return device_get_bios_file(dev, cfg->default_string, file_no);
    }

    return NULL;
}

void *
device_add_inst(const device_t *dev, int inst)
{
    CHECK((inst >= 1) && (inst <= CARDS));
    current          = dev;
    instance         = inst;
    cards[inst].dev  = dev;
    cards[inst].priv = (dev->init != NULL) ? dev->init(dev) : NULL;

    return cards[inst].priv;
}

void
mem_mapping_add(mem_mapping_t *map, uint32_t addr, uint32_t size,
                uint8_t (*read_b)(uint32_t addr, void *priv),
                uint16_t (*read_w)(uint32_t addr, void *priv),
                uint32_t (*read_l)(uint32_t addr, void *priv),
                void (*write_b)(uint32_t addr, uint8_t val, void *priv),
                void (*write_w)(uint32_t addr, uint16_t val, void *priv),
                void (*write_l)(uint32_t addr, uint32_t val, void *priv),
                uint8_t *exec, uint32_t flags, void *priv)
{
    CHECK(num_mappings < MAX_MAPPINGS);
    map->base    = addr;
    map->size    = size;
    map->read_b  = read_b;
    map->read_w  = read_w;
    map->read_l  = read_l;
    map->write_b = write_b;
    map->write_w = write_w;
    map->write_l = write_l;
    map->exec    = exec;
    map->flags   = flags;
    map->priv    = priv;

    mappings[num_mappings++] = map;
}

void
mem_mapping_set_write_handler(mem_mapping_t *map,
                              void (*write_b)(uint32_t addr, uint8_t val, void *priv),
                              void (*write_w)(uint32_t addr, uint16_t val, void *priv),
                              void (*write_l)(uint32_t addr, uint32_t val, void *priv))
{
    map->write_b = write_b;
    map->write_w = write_w;
    map->write_l = write_l;
}

/* What the bus has at an address: the mapping that was added last, or nothing. */
static mem_mapping_t *
mapping_at(uint32_t addr)
{
    for (int i = num_mappings - 1; i >= 0; i--) {
        if ((addr >= mappings[i]->base) && (addr < (mappings[i]->base + mappings[i]->size)))
            return mappings[i];
    }

    return NULL;
}

static int
bus_read(uint32_t addr)
{
    const mem_mapping_t *map = mapping_at(addr);

    return (map != NULL) ? map->read_b(addr, map->priv) : -1;
}

static void
bus_write(uint32_t addr, uint8_t val)
{
    const mem_mapping_t *map = mapping_at(addr);

    if ((map != NULL) && (map->write_b != NULL))
        map->write_b(addr, val, map->priv);
}

/* The chip's identification register, after the sequence that starts it: 20h for
   a DiskOnChip 2000 and 30h for a Millennium. */
static int
chip_id(uint32_t base)
{
    bus_write(base + 0x1002, 0x85);
    bus_write(base + 0x1002, 0x85);

    return bus_read(base + 0x1000);
}

static void
set(int card, const char *name, const char *value)
{
    CHECK(num_settings < MAX_SETTINGS);
    settings[num_settings].card    = card;
    settings[num_settings].name    = name;
    settings[num_settings++].value = value;
}

/* The same for a chip with an image of its own name and an erased flash. */
static void
set_doc(int card, const char *chip_name, const char *chip, const char *addr_name, const char *addr, const char *fw_name)
{
    set(card, chip_name, chip);
    set(card, addr_name, addr);
    set(card, fw_name, "none");
}

/* A configuration without any setting, and these cards. */
static void
configure(const char *c1, const char *c2, const char *c3, const char *c4)
{
    const char *names[CARDS] = { c1, c2, c3, c4 };

    num_settings = 0;
    for (int i = 0; i < CARDS; i++) {
        isarom_type[i] = isarom_get_from_internal_name((names[i] != NULL) ? names[i] : "none");
        CHECK((isarom_type[i] != 0) == (names[i] != NULL));
    }
}

static void
start(void)
{
    num_mappings = 0;
    memset(cards, 0, sizeof(cards));
    isarom_reset();
}

static void
stop(void)
{
    for (int i = 1; i <= CARDS; i++) {
        if (cards[i].priv == NULL)
            continue;
        cards[i].dev->close(cards[i].priv);
    }
    num_mappings = 0;
    CHECK(arrays == 0);
    CHECK(isarom_cards == NULL);
}

static int
exists(const char *path)
{
    return plat_file_check(path);
}

static long
file_size(const char *path)
{
    FILE *fp   = fopen(path, "rb");
    long  size = -1;

    if (fp != NULL) {
        fseek(fp, 0, SEEK_END);
        size = ftell(fp);
        fclose(fp);
    }

    return size;
}

static int
file_byte(const char *path, long offset)
{
    FILE *fp  = fopen(path, "rb");
    int   ret = -1;

    if (fp != NULL) {
        fseek(fp, offset, SEEK_SET);
        ret = fgetc(fp);
        fclose(fp);
    }

    return ret;
}

/* A ROM file whose bytes tell where they are and which file it is. */
static uint8_t
pattern(uint8_t seed, uint32_t offset)
{
    return (uint8_t) (seed + offset + (offset >> 8));
}

static void
make_rom(const char *path, uint8_t seed, uint32_t size)
{
    FILE *fp = fopen(path, "wb");

    for (uint32_t i = 0; i < size; i++)
        fputc(pattern(seed, i), fp);
    fclose(fp);
}

static int
is_rom(uint32_t base, uint8_t seed, uint32_t size)
{
    for (uint32_t i = 0; i < size; i++) {
        if (bus_read(base + i) != pattern(seed, i))
            return 0;
    }

    return 1;
}

/* The files that the tests make. */
static void
clean_up(void)
{
    static const char *const models[] = { "md2200_d04", "md2200_d08", "md2800_d08" };
    char                     path[64];

    for (int i = 1; i <= CARDS; i++) {
        for (int j = 1; j <= 4; j++) {
            snprintf(path, sizeof(path), "isarom_%i_%i.nvr", i, j);
            remove(path);
            for (int k = 0; k < 3; k++) {
                snprintf(path, sizeof(path), "diskonchip_%i_%i_%s.img", i, j, models[k]);
                remove(path);
            }
        }
    }
    remove("isarom_a.bin");
    remove("isarom_b.bin");
    remove("isarom_c.bin");
    remove("isarom_test.img");
}

static const char *const card_names[3]    = { "isarom", "isarom_dual", "isarom_quad" };
static const int         card_sockets[3]  = { 1, 2, 4 };
static const char *const chip_names[4]    = { "chip", "chip2", "chip3", "chip4" };
static const char *const addr_names[4]    = { "bios_addr", "bios_addr2", "bios_addr3", "bios_addr4" };
static const char *const rom_names[4]     = { "bios_fn", "bios_fn2", "bios_fn3", "bios_fn4" };
static const char *const size_names[4]    = { "bios_size", "bios_size2", "bios_size3", "bios_size4" };
static const char *const write_names[4]   = { "rom_writes_enabled", "rom_writes_enabled2", "rom_writes_enabled3", "rom_writes_enabled4" };
static const char *const fw_names[4]      = { "doc_firmware", "doc_firmware2", "doc_firmware3", "doc_firmware4" };
static const char *const image_names[4]   = { "doc_image", "doc_image2", "doc_image3", "doc_image4" };

static const device_config_t *
setting(const device_t *dev, const char *name)
{
    for (const device_config_t *cfg = dev->config; cfg->type != CONFIG_END; cfg++) {
        if (!strcmp(cfg->name, name))
            return cfg;
    }

    return NULL;
}

/* The settings are in configuration files, so none of this may change. */
static void
test_settings(void)
{
    static const char *const titles[3] = { "Generic ISA ROM Board", "Generic Dual ISA ROM Board", "Generic Quad ISA ROM Board" };
    static const int         sizes[]   = { 4096, 8192, 16384, 32768, 65536 };

    for (int c = 0; c < 3; c++) {
        const device_t        *dev = isarom_get_device(isarom_get_from_internal_name(card_names[c]));
        const device_config_t *cfg;
        int                    names = 0;
        int                    pages = 0;

        CHECK(!strcmp(dev->name, titles[c]) && !strcmp(dev->internal_name, card_names[c]));
        for (cfg = dev->config; cfg->type != CONFIG_END; cfg++) {
            if (cfg->type == CONFIG_ADVANCED) {
                char title[32];

                pages++;
                snprintf(title, sizeof(title), "Socket %i", pages);
                CHECK(!strcmp(cfg->description, title));
                CHECK(!strcmp(cfg[1].name, addr_names[pages - 1]));
            } else
                names++;
        }
        CHECK(names == (7 * card_sockets[c]));
        CHECK(pages == ((c == 0) ? 0 : card_sockets[c]));

        for (int i = 0; i < card_sockets[c]; i++) {
            const device_config_t *addr = setting(dev, addr_names[i]);
            const device_config_t *chip = setting(dev, chip_names[i]);
            int                    n;

            CHECK((addr != NULL) && (addr->type == CONFIG_HEX20) && (addr->default_int == 0));
            CHECK((addr->selection[0].value == 0) && !strcmp(addr->selection[0].description, "Disabled"));
            for (n = 1; addr->selection[n].description[0] != '\0'; n++) {
                char text[16];

                snprintf(text, sizeof(text), "%04XH", addr->selection[n].value >> 4);
                CHECK(addr->selection[n].value == (0xc0000 + ((n - 1) * 0x2000)));
                CHECK(!strcmp(addr->selection[n].description, text));
            }
            CHECK(n == 25);

            /* What is only for some chips comes after the chip, and depends on it. */
            CHECK((chip != NULL) && (chip->type == CONFIG_SELECTION) && (chip->default_int == 0));
            CHECK(chip == (addr + 1));
            CHECK(!strcmp(chip->selection[0].description, "ROM file"));
            CHECK(chip->selection[0].value == 0);
            for (n = 0; doc_models[n].name != NULL; n++) {
                const device_config_selection_t *choice = &chip->selection[n + 1];

                CHECK(!strcmp(choice->description, doc_models[n].name) && (choice->value == doc_models[n].id));
            }
            CHECK((n == 25) && (chip->selection[n + 1].description[0] == '\0'));

            /* Of these, those for the ROM are only for it, and the others only for a DiskOnChip. */
            CHECK(isarom_chip_is_rom("0") && !isarom_chip_is_rom("8") && !doc_socket_chip_is_doc("0") && doc_socket_chip_is_doc("8"));
            cfg = setting(dev, rom_names[i]);
            CHECK((cfg > chip) && (cfg <= (chip + 5)) && (cfg->type == CONFIG_FNAME) && (cfg->applies == isarom_chip_is_rom) && (cfg->fits == NULL) && !strcmp(cfg->depends_on, chip->name) && (cfg->default_string == NULL));
            cfg = setting(dev, size_names[i]);
            CHECK((cfg > chip) && (cfg <= (chip + 5)) && (cfg->type == CONFIG_INT) && (cfg->applies == isarom_chip_is_rom) && (cfg->fits == NULL) && !strcmp(cfg->depends_on, chip->name) && (cfg->default_int == 8192));
            for (n = 0; cfg->selection[n].description[0] != '\0'; n++) {
                char text[16];

                snprintf(text, sizeof(text), "%iK", sizes[n] / 1024);
                CHECK((n < 5) && (cfg->selection[n].value == sizes[n]) && !strcmp(cfg->selection[n].description, text));
            }
            CHECK(n == 5);
            cfg = setting(dev, write_names[i]);
            CHECK((cfg > chip) && (cfg <= (chip + 5)) && (cfg->type == CONFIG_BINARY) && (cfg->applies == isarom_chip_is_rom) && (cfg->fits == NULL) && !strcmp(cfg->depends_on, chip->name) && (cfg->default_int == 0));
            cfg = setting(dev, fw_names[i]);
            CHECK((cfg > chip) && (cfg <= (chip + 5)) && (cfg->type == CONFIG_BIOS) && !strcmp(cfg->default_string, "v42_8086"));
            CHECK((cfg->applies == doc_socket_chip_is_doc) && (cfg->fits == doc_socket_firmware_fits) && !strcmp(cfg->depends_on, chip->name));
            cfg = setting(dev, image_names[i]);
            CHECK((cfg > chip) && (cfg <= (chip + 5)) && (cfg->type == CONFIG_FNAME) && !strcmp(cfg->default_string, ""));
            CHECK((cfg->applies == doc_socket_chip_is_doc) && (cfg->fits == doc_socket_image_fits) && !strcmp(cfg->depends_on, chip->name));
        }
    }
}

/* A configuration from before there were DiskOnChips. */
static void
test_rom(void)
{
    static const uint32_t sizes[5] = { 4096, 8192, 16384, 32768, 65536 };

    for (int c = 0; c < 3; c++) {
        for (int i = 0; i < 5; i++) {
            char size[16];

            /* The file is shorter than the biggest: the rest reads as FFh. */
            make_rom("isarom_a.bin", 0x11, 40000);
            snprintf(size, sizeof(size), "%u", sizes[i]);
            configure(card_names[c], NULL, NULL, NULL);
            set(1, "bios_fn", "isarom_a.bin");
            set(1, "bios_addr", "D0000");
            set(1, "bios_size", size);
            start();
            CHECK(num_mappings == 1);
            CHECK((mappings[0]->base == 0xd0000) && (mappings[0]->size == sizes[i]));
            CHECK(mappings[0]->flags == (MEM_MAPPING_EXTERNAL | MEM_MAPPING_ROM_WS));
            CHECK(mappings[0]->exec == ((rom_t *) mappings[0]->priv)->rom);
            CHECK(is_rom(0xd0000, 0x11, (sizes[i] > 40000) ? 40000 : sizes[i]));
            if (sizes[i] > 40000)
                CHECK((bus_read(0xd0000 + 40000) == 0xff) && (bus_read(0xdffff) == 0xff));

            /* It is read-only, and there is no file for it. */
            CHECK((mappings[0]->write_b == NULL) && (mappings[0]->write_w == NULL) && (mappings[0]->write_l == NULL));
            cards[1].dev->reset(cards[1].priv);
            CHECK(is_rom(0xd0000, 0x11, 4096));
            stop();
            CHECK(!exists("isarom_1_1.nvr"));
        }

        /* The default size. */
        configure(card_names[c], NULL, NULL, NULL);
        set(1, "bios_fn", "isarom_a.bin");
        set(1, "bios_addr", "ee000");
        start();
        CHECK((num_mappings == 1) && (mappings[0]->base == 0xee000) && (mappings[0]->size == 8192));
        stop();

        /* Without a file, or with one that is not there, and without an address, there is nothing. */
        configure(card_names[c], NULL, NULL, NULL);
        start();
        CHECK(num_mappings == 0);
        stop();
        set(1, "bios_addr", "d0000");
        start();
        CHECK(num_mappings == 0);
        stop();
        set(1, "bios_fn", "nonexistent.bin");
        start();
        CHECK(num_mappings == 0);
        stop();
        configure(card_names[c], NULL, NULL, NULL);
        set(1, "bios_fn", "isarom_a.bin");
        start();
        CHECK(num_mappings == 0);
        stop();
    }

    /* Each socket has its own settings. */
    make_rom("isarom_b.bin", 0x42, 8192);
    make_rom("isarom_c.bin", 0x93, 8192);
    configure("isarom_quad", NULL, NULL, NULL);
    set(1, "bios_fn2", "isarom_a.bin");
    set(1, "bios_addr2", "c8000");
    set(1, "bios_size2", "16384");
    set(1, "bios_fn3", "isarom_b.bin");
    set(1, "bios_addr3", "d0000");
    set(1, "bios_fn4", "isarom_c.bin");
    set(1, "bios_addr4", "d2000");
    set(1, "bios_size4", "4096");
    start();
    CHECK(num_mappings == 3);
    CHECK(is_rom(0xc8000, 0x11, 16384) && is_rom(0xd0000, 0x42, 8192) && is_rom(0xd2000, 0x93, 4096));
    CHECK((bus_read(0xcc000) == -1) && (bus_read(0xd3000) == -1));
    stop();
    CHECK(warnings == 0);
}

/* A ROM that can be written keeps what is in it in a file, and leaves the ROM's own alone. */
static void
test_writable(void)
{
    static const char *const files[4] = { "isarom_2_1.nvr", "isarom_2_2.nvr", "isarom_2_3.nvr", "isarom_2_4.nvr" };
    static const char *const addrs[4] = { "c8000", "ca000", "cc000", "ce000" };

    for (int i = 0; i < 4; i++) {
        uint32_t base = strtol(addrs[i], NULL, 16);

        for (int pass = 0; pass < 2; pass++) {
            configure(NULL, "isarom_quad", NULL, NULL);
            set(2, rom_names[i], "isarom_a.bin");
            set(2, addr_names[i], addrs[i]);
            set(2, write_names[i], "1");
            start();
            CHECK((num_mappings == 1) && (mappings[0]->write_w == rom_writew) && (mappings[0]->write_l == rom_writel));
            CHECK(bus_read(base + 0x123) == (pass ? 0x5a : pattern(0x11, 0x123)));
            bus_write(base + 0x123, 0x5a);
            bus_write(base + 0x1fff, 0xa5);
            CHECK((bus_read(base + 0x123) == 0x5a) && (bus_read(base) == 0x11));
            cards[2].dev->reset(cards[2].priv);
            CHECK(bus_read(base + 0x123) == 0x5a);
            CHECK(exists(files[i]) == pass);
            stop();
            CHECK(file_size(files[i]) == 8192);
            CHECK((file_byte(files[i], 0x123) == 0x5a) && (file_byte(files[i], 0x1fff) == 0xa5) && (file_byte(files[i], 0) == 0x11));
        }
        for (int j = 0; j < 4; j++)
            CHECK(exists(files[j]) == (j <= i));

        /* Made read-only again, it has the ROM's own contents. */
        set(2, write_names[i], "0");
        start();
        CHECK(is_rom(base, 0x11, 8192));
        stop();

        /* While the ROM's file is not there or not set, nothing happens to what it had. */
        set(2, write_names[i], "1");
        for (int j = 0; j < 2; j++) {
            set(2, rom_names[i], j ? "" : "isarom_none.bin");
            start();
            CHECK(num_mappings == 0);
            stop();
            CHECK((file_size(files[i]) == 8192) && (file_byte(files[i], 0x123) == 0x5a));
        }
        set(2, rom_names[i], "isarom_a.bin");
        start();
        CHECK(bus_read(base + 0x123) == 0x5a);
        stop();
    }
    CHECK(file_byte("isarom_a.bin", 0x123) == pattern(0x11, 0x123));
    CHECK(warnings == 0);
}

/* A DiskOnChip in each socket, with settings for a ROM that must not matter. */
static void
test_doc(void)
{
    static const char *const sizes[] = { "4096", "8192", "65536", "0" };

    for (int c = 0; c < 3; c++) {
        for (int i = 0; i < card_sockets[c]; i++) {
            char path[64];
            char nvr[64];

            snprintf(path, sizeof(path), "diskonchip_1_%i_md2200_d08.img", i + 1);
            for (int j = 0; j < 4; j++) {
                configure(card_names[c], NULL, NULL, NULL);
                set(1, chip_names[i], "8");
                set(1, addr_names[i], "d4000");
                set(1, fw_names[i], "none");
                set(1, rom_names[i], "isarom_a.bin");
                set(1, size_names[i], sizes[j]);
                set(1, write_names[i], "1");
                remove(path);
                start();

                /* Its window is 8 KB, with the start of the boot code as of a BIOS extension. */
                CHECK(num_mappings == 1);
                CHECK((mappings[0]->base == 0xd4000) && (mappings[0]->size == 0x2000));
                CHECK(mappings[0]->flags == (MEM_MAPPING_EXTERNAL | MEM_MAPPING_ROM_WS));
                CHECK((bus_read(0xd4000) == 0x55) && (bus_read(0xd4001) == 0xaa));
                CHECK(mappings[0]->exec == NULL); /* or DMA would write there */
                CHECK(chip_id(0xd4000) == 0x20);
                CHECK(file_size(path) == (8L * 1024 * 1024 / 512 * 528));
                stop();
                snprintf(nvr, sizeof(nvr), "isarom_1_%i.nvr", i + 1);
                CHECK(!exists(nvr));
            }
            remove(path);
        }
    }

    /* The Millennium, at the first and the last address that there is. */
    configure("isarom_dual", NULL, NULL, NULL);
    set_doc(1, "chip", "4104", "bios_addr", "c0000", "doc_firmware");
    set_doc(1, "chip2", "4104", "bios_addr2", "ee000", "doc_firmware2");
    start();
    CHECK(num_mappings == 2);
    CHECK((chip_id(0xc0000) == 0x30) && (chip_id(0xee000) == 0x30));
    CHECK(exists("diskonchip_1_1_md2800_d08.img") && exists("diskonchip_1_2_md2800_d08.img"));
    stop();
    CHECK(warnings == 0);
}

/* ROMs and DiskOnChips on one card, and a reset. */
static void
test_mixed(void)
{
    uint8_t ftl;

    clean_up();
    make_rom("isarom_a.bin", 0x11, 32768);
    make_rom("isarom_b.bin", 0x42, 8192);
    for (int pass = 0; pass < 2; pass++) {
        configure("isarom_quad", NULL, "isarom", NULL);
        set(1, "bios_fn", "isarom_a.bin");
        set(1, "bios_addr", "c8000");
        set(1, "bios_size", "32768");
        set_doc(1, "chip2", "8", "bios_addr2", "d0000", "doc_firmware2");
        set(1, "bios_fn3", "isarom_b.bin");
        set(1, "bios_addr3", "d2000");
        set(1, "rom_writes_enabled3", "1");
        set_doc(1, "chip4", "4104", "bios_addr4", "d4000", "doc_firmware4");
        set_doc(3, "chip", "4", "bios_addr", "d6000", "doc_firmware");
        start();
        CHECK(num_mappings == 5);
        CHECK(is_rom(0xc8000, 0x11, 32768));
        CHECK(bus_read(0xd2000 + 100) == (pass ? 0x77 : pattern(0x42, 100)));
        bus_write(0xd2000 + 100, 0x77);

        /* Each has its own registers. The first write reaches only one of them. */
        CHECK(chip_id(0xd0000) == 0x20);
        CHECK((bus_read(0xd5000) == 0x00) && (bus_read(0xd7000) == 0x00));
        CHECK(chip_id(0xd4000) == 0x30);
        CHECK(bus_read(0xd7000) == 0x00);
        CHECK(chip_id(0xd6000) == 0x20);

        /* A reset reaches all of them, and changes no ROM. */
        for (int i = 1; i <= CARDS; i++) {
            if (cards[i].priv != NULL)
                cards[i].dev->reset(cards[i].priv);
        }
        CHECK((bus_read(0xd1000) == 0x00) && (bus_read(0xd5000) == 0x00) && (bus_read(0xd7000) == 0x00));
        CHECK((bus_read(0xd0000) == 0x55) && (bus_read(0xd6000) == 0x55));
        CHECK(is_rom(0xc8000, 0x11, 32768) && (bus_read(0xd2000 + 100) == 0x77));
        stop();
    }
    ftl = 0;
    for (int i = 1; i <= 4; i++) {
        char path[64];

        snprintf(path, sizeof(path), "isarom_1_%i.nvr", i);
        ftl |= exists(path) << i;
    }
    CHECK(ftl == (1 << 3));
    CHECK(exists("diskonchip_1_2_md2200_d08.img") && exists("diskonchip_1_4_md2800_d08.img") && exists("diskonchip_3_1_md2200_d04.img"));
    CHECK(warnings == 0);

    /* Back to the ROM, with the settings of the chip still there, and the other way round. */
    configure("isarom", NULL, NULL, NULL);
    set_doc(1, "chip", "8", "bios_addr", "d0000", "doc_firmware");
    set(1, "bios_fn", "isarom_b.bin");
    start();
    CHECK((num_mappings == 1) && (chip_id(0xd0000) == 0x20));
    stop();
    set(1, "chip", "0");
    set(1, "doc_image", "isarom_test.img");
    start();
    CHECK((num_mappings == 1) && is_rom(0xd0000, 0x42, 8192));
    CHECK(!exists("isarom_test.img"));
    stop();
}

/* Numbers that a later version may have. The other sockets work, and there is one warning for each number. */
static void
test_unknown(void)
{
    static const char *const unknown[] = { "1", "-8", "4100", "8200", "2147483647" };

    clean_up();
    make_rom("isarom_a.bin", 0x11, 8192);
    for (int i = 0; i < 5; i++) {
        for (int pass = 0; pass < 2; pass++) {
            warnings = 0;
            configure("isarom_quad", NULL, NULL, NULL);
            set(1, "chip", unknown[i]);
            set(1, "bios_addr", "d0000");
            set(1, "bios_fn", "isarom_a.bin");
            set(1, "rom_writes_enabled", "1");
            set(1, "bios_addr2", "d2000");
            set(1, "bios_fn2", "isarom_a.bin");
            set_doc(1, "chip3", "8", "bios_addr3", "d4000", "doc_firmware3");
            start();
            CHECK(warnings == (pass ? 0 : 1));
            CHECK(strstr(warned, unknown[i]) != NULL);
            CHECK(num_mappings == 2);
            CHECK((bus_read(0xd0000) == -1) && is_rom(0xd2000, 0x11, 8192) && (chip_id(0xd4000) == 0x20));
            cards[1].dev->reset(cards[1].priv);
            stop();
            CHECK(!exists("isarom_1_1.nvr"));
        }
    }
    warnings = 0;
}

/* Without an address there is no chip, and no file for it. */
static void
test_disabled(void)
{
    clean_up();
    for (int c = 0; c < 3; c++) {
        for (int i = 0; i < card_sockets[c]; i++) {
            configure(card_names[c], NULL, NULL, NULL);
            set(1, chip_names[i], "8");
            set(1, fw_names[i], "none");
            if (c == 1)
                set(1, addr_names[i], "00000");
            start();
            CHECK(num_mappings == 0);
            cards[1].dev->reset(cards[1].priv);
            stop();
        }
    }
    for (int i = 1; i <= 4; i++) {
        char path[64];

        snprintf(path, sizeof(path), "diskonchip_1_%i_md2200_d08.img", i);
        CHECK(!exists(path));
    }

    /* The same for a ROM. */
    configure("isarom", NULL, NULL, NULL);
    set(1, "bios_fn", "isarom_a.bin");
    set(1, "rom_writes_enabled", "1");
    start();
    CHECK(num_mappings == 0);
    stop();
    CHECK(!exists("isarom_1_1.nvr"));
    CHECK(warnings == 0);
}

/* The files of all sockets of all cards, of one type and of different ones. */
static void
test_names(void)
{
    static const char *const mix[2][CARDS] = {
        { "isarom_quad", "isarom_quad", "isarom_quad", "isarom_quad" },
        { "isarom", "isarom_quad", "isarom_dual", "isarom" }
    };
    static const int sockets[2][CARDS] = {
        { 4, 4, 4, 4 },
        { 1, 4, 2, 1 }
    };
    static char addr[16][16];

    for (int m = 0; m < 2; m++) {
        int chips = 0;

        clean_up();
        configure(mix[m][0], mix[m][1], mix[m][2], mix[m][3]);
        for (int c = 0; c < CARDS; c++) {
            for (int i = 0; i < sockets[m][c]; i++) {
                snprintf(addr[chips], sizeof(addr[chips]), "%05X", 0xc0000 + (chips * 0x2000));
                set_doc(c + 1, chip_names[i], "4", addr_names[i], addr[chips], fw_names[i]);
                chips++;
            }
        }
        start();

        /* A file is only for one chip, so with a name for two there would be fewer. */
        CHECK(num_mappings == chips);
        CHECK(warnings == 0);
        for (int c = 1; c <= CARDS; c++) {
            for (int i = 1; i <= 4; i++) {
                char path[64];

                snprintf(path, sizeof(path), "diskonchip_%i_%i_md2200_d04.img", c, i);
                CHECK(exists(path) == (i <= sockets[m][c - 1]));
            }
        }
        for (int i = 0; i < chips; i++)
            CHECK(chip_id(0xc0000 + (i * 0x2000)) == 0x20);
        stop();
    }

    /* A name is relative to the machine's directory, or absolute. A file cannot be
       in two sockets, nor be that of another size. */
    clean_up();
    strcpy(usr_path, "./");
    configure("isarom_quad", NULL, "isarom", NULL);
    set_doc(1, "chip", "4", "bios_addr", "d0000", "doc_firmware");
    set(1, "doc_image", "isarom_test.img");
    set_doc(1, "chip2", "4", "bios_addr2", "d2000", "doc_firmware2");
    set(1, "doc_image2", "isarom_test.img");
    set_doc(1, "chip3", "4", "bios_addr3", "d4000", "doc_firmware3");
    set_doc(1, "chip4", "8", "bios_addr4", "d6000", "doc_firmware4");
    set(1, "doc_image4", "isarom_test.img");
    set_doc(3, "chip", "4", "bios_addr", "d8000", "doc_firmware");
    set(3, "doc_image", "isarom_test.img");
    start();
    CHECK((num_mappings == 2) && (bus_read(0xd0000) == 0x55) && (bus_read(0xd4000) == 0x55));
    CHECK(file_size("isarom_test.img") == (4L * 1024 * 1024 / 512 * 528));
    CHECK(!exists("diskonchip_1_1_md2200_d04.img"));
    CHECK((warnings == 3) && (strstr(warned, "isarom_test.img") != NULL)); /* one for each socket */
    CHECK((strstr(warned, "diskonchip_3_1") != NULL) && (strstr(warned, "another chip has it") != NULL));
    stop();
    start(); /* the same file again */
    CHECK(warnings == 3);
    stop();
    set(1, "doc_image3", "/nonexistent/a.img");
    start();
    CHECK((num_mappings == 1) && (warnings == 4));
    stop();

#ifndef _WIN32
    char *absolute = realpath("isarom_test.img", NULL);

    remove(absolute);
    strcpy(usr_path, "/nonexistent");
    configure("isarom", NULL, NULL, NULL);
    set_doc(1, "chip", "4", "bios_addr", "d0000", "doc_firmware");
    set(1, "doc_image", absolute);
    start();
    CHECK((num_mappings == 1) && exists(absolute));
    stop();
    free(absolute);
#endif
    strcpy(usr_path, ".");
    warnings = 0;
}

/* So that the same ones come again. */
static void
forget_warnings(void)
{
    while (doc_socket_warnings != NULL) {
        struct doc_warning_t *next = doc_socket_warnings->next;

        free(doc_socket_warnings);
        doc_socket_warnings = next;
    }
    warnings = 0;
}

/* A DiskOnChip with something else at its address. */
static void
test_overlap(void)
{
    static const struct {
        const char *rom_addr;
        const char *rom_size;
        int         warn;
    } roms[] = {
        { "cc000", "16384", 0 }, /* just before it */
        { "ce000", "8192",  0 },
        { "d2000", "8192",  0 }, /* just after it */
        { "d0000", "4096",  1 },
        { "d1000", "4096",  1 },
        { "ce000", "16384", 1 },
        { "c8000", "65536", 1 }
    };

    clean_up();
    make_rom("isarom_a.bin", 0x11, 65536);
    for (int i = 0; i < 7; i++) {
        for (int order = 0; order < 2; order++) {
            uint32_t rom_base = strtol(roms[i].rom_addr, NULL, 16);
            int      last;

            /* The ROM is in the socket before that of the chip, and then after it. */
            configure("isarom_dual", NULL, NULL, NULL);
            set_doc(1, chip_names[!order], "8", addr_names[!order], "d0000", fw_names[!order]);
            set(1, rom_names[order], "isarom_a.bin");
            set(1, addr_names[order], roms[i].rom_addr);
            set(1, size_names[order], roms[i].rom_size);
            start();
            CHECK(num_mappings == 2);
            CHECK(warnings == roms[i].warn);
            if (warnings)
                CHECK(strstr(warned, "D0000") != NULL);

            /* Both are there, and the last one answers, as with two ROMs. */
            last = bus_read(0xd1000);
            if (roms[i].warn && order && (rom_base + strtol(roms[i].rom_size, NULL, 10) > 0xd1000))
                CHECK(last == pattern(0x11, 0xd1000 - rom_base));
            else
                CHECK(last == 0x00);
            stop();
            forget_warnings();
        }
    }

    /* Two of them, also on two cards. */
    configure("isarom_quad", NULL, NULL, NULL);
    set_doc(1, "chip2", "8", "bios_addr2", "da000", "doc_firmware2");
    set_doc(1, "chip3", "4", "bios_addr3", "da000", "doc_firmware3");
    set_doc(1, "chip4", "4", "bios_addr4", "dc000", "doc_firmware4");
    start();
    CHECK((num_mappings == 3) && (warnings == 1) && (strstr(warned, "DA000") != NULL));
    stop();
    configure("isarom", NULL, NULL, "isarom_dual");
    set_doc(1, "chip", "8", "bios_addr", "c4000", "doc_firmware");
    set_doc(4, "chip2", "8", "bios_addr2", "c4000", "doc_firmware2");
    start();
    CHECK((num_mappings == 2) && (warnings == 2) && (strstr(warned, "C4000") != NULL));
    stop();
    start();
    CHECK(warnings == 2); /* once for an address */
    stop();

    /* One that is not mapped is not in the way, and ROMs are nobody's business. */
    configure("isarom_quad", "isarom", NULL, NULL);
    set_doc(1, "chip", "8", "bios_addr", "c6000", "doc_firmware");
    set(1, "bios_addr2", "c6000");
    set(1, "bios_fn2", "nonexistent.bin");
    set(1, "bios_addr3", "d8000");
    set(1, "bios_fn3", "isarom_a.bin");
    set(1, "bios_addr4", "d8000");
    set(1, "bios_fn4", "isarom_a.bin");
    set(2, "bios_addr", "d8000");
    set(2, "bios_fn", "isarom_a.bin");
    start();
    CHECK((num_mappings == 4) && (warnings == 2));
    stop();
    configure("isarom_dual", NULL, NULL, NULL);
    set(1, "bios_addr", "ca800");
    set(1, "bios_fn", "nonexistent.bin");
    set_doc(1, "chip2", "8", "bios_addr2", "ca000", "doc_firmware2");
    start();
    CHECK((num_mappings == 1) && (warnings == 2));
    stop();
    warnings = 0;
}

/* All sockets have the same choice of firmware, with none among them. */
static void
test_firmware(void)
{
    const device_t             *dev   = isarom_get_device(isarom_get_from_internal_name("isarom_quad"));
    const device_config_bios_t *first = setting(dev, "doc_firmware")->bios;
    FILE                       *fp;
    int                         i;

    clean_up();
    for (i = 1; i < 4; i++)
        CHECK(!memcmp(first, setting(dev, fw_names[i])->bios, sizeof(setting(dev, "doc_firmware")->bios)));
    CHECK(!strcmp(device_get_bios_file(dev, "none", 0), ""));
    CHECK(!strcmp(device_get_bios_file(dev, "v42_8086", 0), "roms/hdd/diskonchip/doc2000_v4.2_8086.bin"));

    /* Each version has a file of its own, and its name says which. The settings
       take the first that is there for one that is not: those for an 8086 come
       before those for a 186 and a 386. None has to be chosen, so it is last. */
    for (i = 0; first[i].files_no > 0; i++) {
        char id[32];
        char path[64];
        int  len = 0;

        for (const char *c = strstr(first[i].files[0], "_v") + 1; *c && strcmp(c, ".bin"); c++) {
            if (*c != '.')
                id[len++] = *c;
        }
        id[len] = '\0';
        CHECK(!strcmp(first[i].internal_name, id));
        CHECK((strstr(first[i].name, "Phoenix)") != NULL) == (id[len - 1] == 'p'));
        CHECK((strstr(first[i].name, "386") != NULL) == (strstr(id, "386") != NULL));
        snprintf(path, sizeof(path), "roms/hdd/diskonchip/%s", strrchr(first[i].files[0], '/') + 1);
        CHECK(!strcmp(first[i].files[0], path));
        for (int j = 0; j < i; j++)
            CHECK(strcmp(first[i].files[0], first[j].files[0]) != 0);
        CHECK(!strcmp(id, doc_firmwares[i].internal_name)); /* in the order of the core's list */
    }
    CHECK((i == 10) && (doc_firmwares[i].name == NULL));
    CHECK((first[10].files_no == -1) && !strcmp(first[10].internal_name, "none") && (first[11].files_no == 0));

    /* It is read for a new chip. Where the file is missing there is none, and
       one warning. Each socket has its own setting. */
    for (i = 0; i < 2; i++) {
        opened[0] = '\0';
        configure("isarom_quad", NULL, NULL, NULL);
        set(1, "chip", "4");
        set(1, "bios_addr", "d0000");
        set(1, "doc_firmware", "none");
        set(1, "chip3", "4");
        set(1, "bios_addr3", "d4000");
        set(1, "doc_firmware3", "v123_8086");
        start();
        CHECK((num_mappings == 1) && (warnings == 1));
        CHECK(!strcmp(opened, "romset/hdd/diskonchip/doc2000_v1.23_8086.bin"));
        CHECK(!exists("diskonchip_1_3_md2200_d04.img"));
        stop();
    }

    /* A chip that exists does not need the file, and the default is for any PC. */
    configure("isarom", NULL, NULL, NULL);
    set(1, "chip", "4");
    set(1, "bios_addr", "d0000");
    opened[0] = '\0';
    start();
    CHECK((num_mappings == 1) && (opened[0] == '\0') && (warnings == 1));
    stop();
    /* It does need its boot ROM, but the Millennium has none. */
    no_boot_rom = 1;
    start();
    CHECK((num_mappings == 0) && (warnings == 2) && (strstr(warned, "doc2000_ipl.bin") != NULL) && (strstr(warned, "MD2200-D04") != NULL));
    CHECK(exists("diskonchip_1_1_md2200_d04.img"));
    stop();
    set(1, "chip", "4104");
    set(1, "doc_firmware", "none");
    start();
    CHECK((num_mappings == 1) && (warnings == 2));
    stop();
    remove("diskonchip_1_1_md2800_d08.img");
    set(1, "doc_firmware", "v42_8086");
    no_boot_rom = 0;
    warnings    = 1;
    set(1, "chip", "8"); /* of another size */
    set(1, "doc_image", "diskonchip_1_1_md2200_d04.img");
    start();
    CHECK((num_mappings == 0) && (warnings == 2) && (strstr(warned, "diskonchip_1_1_md2200_d04.img") != NULL));
    stop();
    set(1, "chip", "4");
    set(1, "doc_image", "");
    remove("diskonchip_1_1_md2200_d04.img");
    start();
    CHECK((num_mappings == 0) && !strcmp(opened, "romset/hdd/diskonchip/doc2000_v4.2_8086.bin") && (warnings == 3));
    CHECK(strstr(warned, "needs its firmware") != NULL);
    stop();

    /* A file that is not a firmware is no use, and the warning says of which version. */
    make_rom("isarom_a.bin", 0x11, 45056);
    rom_set = "isarom_a.bin";
    start();
    CHECK((num_mappings == 0) && (warnings == 4) && (strstr(warned, "v4.2_8086") != NULL) && (strstr(warned, "not a firmware") != NULL));
    CHECK(!exists("diskonchip_1_1_md2200_d04.img"));
    stop();

    /* Version 1.23 with one module of 32 KB: for 4 MB, not for the later 192. */
    fp = fopen("isarom_a.bin", "rb+");
    fwrite("\x55\xaa", 2, 1, fp);
    fseek(fp, 0x400, SEEK_SET);
    fwrite("\xeb\x2d\x55\xaa\x10\x00\x00\x00\x00\x00\x01\x17", 12, 1, fp);
    fseek(fp, 0x2000, SEEK_SET);
    fwrite("\x55\xaa\x40\xe9", 4, 1, fp);
    fseek(fp, 0xa000, SEEK_SET);
    fwrite("\x00", 1, 1, fp);
    fclose(fp);
    start();
    CHECK((num_mappings == 1) && (warnings == 4) && exists("diskonchip_1_1_md2200_d04.img"));
    stop();
    set(1, "chip", "8384");
    start();
    CHECK((num_mappings == 0) && (warnings == 5) && (strstr(warned, "too old") != NULL) && (strstr(warned, "192 MB") != NULL));
    stop();
    set(1, "chip", "16");

    /* The place for the file can be at fault as well. */
    set(1, "doc_image", "no/such/directory.img");
    start();
    CHECK((num_mappings == 0) && (warnings == 6) && (strstr(warned, "no/such/directory.img") != NULL) && (strstr(warned, strerror(ENOENT)) != NULL));
    CHECK(strstr(warned, "firmware") == NULL);
    stop();
    set(1, "doc_image", "");
    rom_set = NULL;

    /* A name from a later version is not "none": that would be a chip without a
       firmware for good. One that is there works. */
    set(1, "doc_firmware", "v99_386");
    start();
    CHECK((num_mappings == 0) && (warnings == 7) && (strstr(warned, "v99_386") != NULL) && !exists("diskonchip_1_1_md2202_d16.img"));
    stop();
    set(1, "chip", "4");
    start();
    CHECK((num_mappings == 1) && (warnings == 7));
    stop();

    /* The settings tell of a file that is there but cannot be used, and of one that cannot be made. */
    CHECK(doc_socket_image_fits("4", "diskonchip_1_1_md2200_d04.img") && !doc_socket_image_fits("8", "diskonchip_1_1_md2200_d04.img"));
    CHECK(doc_socket_image_fits("4", "") && doc_socket_image_fits("4", "none.img"));
    CHECK(!doc_socket_image_fits("0", "none.img"));
    CHECK(!doc_socket_image_fits("4", ".") && !doc_socket_image_fits("4", "no/such/directory.img"));

    /* The firmware is not at fault if there is something else in the place of the image. */
    forget_warnings();
    set(1, "chip", "8");
    set(1, "doc_image", "diskonchip_1_1_md2200_d04.img");
    start();
    CHECK((num_mappings == 0) && (warnings == 1) && (strstr(warned, "d04.img cannot be used: it has a wrong size") != NULL));
    stop();
    remove("diskonchip_1_1_md2200_d04.img");
    path_mkdir("isarom_test.dir");
    set(1, "doc_firmware", "none");
    set(1, "doc_image", "isarom_test.dir");
    start();
    CHECK((num_mappings == 0) && (warnings == 2) && (strstr(warned, "isarom_test.dir cannot be used") != NULL));
    stop();
    rmdir("isarom_test.dir");
    forget_warnings();
}

/* An image of the same size can be for another kind of DiskOnChip. */
static void
test_kinds(void)
{
    static const char *const images[2] = { "diskonchip_1_1_md2200_d08.img", "diskonchip_1_1_md2800_d08.img" };
    static const char *const chips[2]  = { "8", "4104" };
    static const char *const kinds[3]  = { "is for a DiskOnChip 2000 of the older kind,", "is for a DiskOnChip Millennium,",
                                           "is for a DiskOnChip 2000 of the later kind," };

    for (int kind = 0; kind < 4; kind++) {
        for (int i = 0; i < 2; i++) {
            uint8_t page[528];
            FILE   *fp;

            clean_up();
            configure("isarom", NULL, NULL, NULL);
            set_doc(1, "chip", chips[i], "bios_addr", "d0000", "doc_firmware");
            start();
            stop();

            /* The loader for the DiskOnChip 2000, the boot code in the flash of the
               other two, or something else. The Millennium's loader comes next. */
            memset(page, 0xff, sizeof(page));
            memcpy(page, (kind == 0) ? "\xeb\x2d\x55\xaa\x10" : ((kind < 3) ? "\x55\xaa\x10\xe9\x00" : "GRUB "), 5);
            doc_calc_ecc(page, &page[512]);
            fp = fopen(images[i], "rb+");
            CHECK((fp != NULL) && (fwrite(page, sizeof(page), 1, fp) == 1));
            if (kind == 1) {
                memcpy(page, "\xeb\x2d\x55\xaa\x10", 5);
                CHECK((fseek(fp, 2 * sizeof(page), SEEK_SET) == 0) && (fwrite(page, sizeof(page), 1, fp) == 1));
            }
            fclose(fp);

            CHECK(warnings == 0);
            start();
            CHECK((num_mappings == 1) && (warnings == ((kind == 3) ? 0 : (kind != i))));
            if (warnings)
                CHECK((strstr(warned, images[i]) != NULL) && (strstr(warned, kinds[kind]) != NULL));
            stop();
            remove(images[i]);
            forget_warnings();
        }
    }
}

/* The machine's directory can have a long name. */
static void
test_long_paths(void)
{
    char name[1100];

#ifndef _WIN32
    char dir[300];
    char path[1200];

    snprintf(dir, sizeof(dir), "isarom_test_%0230d", 0);
    path_mkdir(dir);
    snprintf(path, sizeof(path), "%s/%0230d", dir, 0);
    path_mkdir(path);
    strcpy(usr_path, path);
    configure("isarom_dual", NULL, NULL, NULL);
    set_doc(1, "chip", "4", "bios_addr", "d0000", "doc_firmware");
    set_doc(1, "chip2", "4", "bios_addr2", "d2000", "doc_firmware2");
    start();
    CHECK((num_mappings == 2) && (warnings == 0));
    stop();
    for (int i = 1; i <= 2; i++) {
        snprintf(path, sizeof(path), "%s/diskonchip_1_%i_md2200_d04.img", usr_path, i);
        CHECK(exists(path));
        remove(path);
    }
    rmdir(usr_path);
    rmdir(dir);
#endif

    /* One that is too long is not cut. */
    memset(usr_path, 'a', 1000);
    usr_path[1000] = '\0';
    memset(name, 'b', sizeof(name));
    name[sizeof(name) - 1] = '\0';
    configure("isarom", NULL, NULL, NULL);
    set_doc(1, "chip", "4", "bios_addr", "d0000", "doc_firmware");
    set(1, "doc_image", name);
    start();
    CHECK((num_mappings == 0) && (warnings == 1) && (strstr(warned, "too long") != NULL));
    stop();
    strcpy(usr_path, ".");
    forget_warnings();
}

/* The other two cards have a ROM of their own, and no socket. */
static void
test_lba_enhancers(void)
{
    static const struct {
        const char *name;
        const char *file;
        uint32_t    base;
        uint32_t    size;
    } lba[2] = {
        { "lba_enhancer",      "romset/hdd/misc/lbaenhancer.bin", 0xc8000, 0x4000 },
        { "lba_enhancer_siig", "romset/hdd/misc/SC-JE0022.BIN",   0xd0000, 0x8000 }
    };

    make_rom("isarom_a.bin", 0x11, 0x8000);
    for (int i = 0; i < 2; i++) {
        const device_t *dev;

        configure(NULL, lba[i].name, NULL, NULL);
        dev = isarom_get_device(isarom_type[1]);
        CHECK(!dev->available());
        rom_set = "isarom_a.bin";
        CHECK(dev->available() && !strcmp(opened, lba[i].file));
        CHECK((dev->config[0].type == CONFIG_HEX20) && !strcmp(dev->config[0].name, "bios_addr") && (dev->config[1].type == CONFIG_END));
        start();
        CHECK((num_mappings == 1) && (mappings[0]->size == lba[i].size));
        CHECK(is_rom(lba[i].base, 0x11, lba[i].size));
        CHECK(dev->reset == NULL);
        stop();
        rom_set = NULL;
    }
    CHECK(warnings == 0);
}

static void
idle_poll(UNUSED(void *priv))
{
    timer_set_delay_u64(&idle, 1000000 * TIMER_USEC);
}

/* Words are read low byte first, as each read takes the next byte of the flash. */
static void
test_words(void)
{
    uint8_t page[DOC_PAGE_SIZE];
    doc_t  *doc;

    clean_up();
    configure("isarom", NULL, NULL, NULL);
    set_doc(1, "chip", "4", "bios_addr", "d0000", "doc_firmware");
    start();
    CHECK(num_mappings == 1);
    doc = (doc_t *) mappings[0]->priv;
    for (int i = 0; i < DOC_PAGE_SIZE; i++)
        page[i] = i;
    CHECK(nand_store_page(doc->nand, 0, page));
    (void) chip_id(0xd0000);
    bus_write(0xd1004, 0x1b);
    bus_write(0xd1800, NAND_CMD_READ0);
    bus_write(0xd1004, 0x1d);
    for (int i = 0; i < 3; i++)
        bus_write(0xd1800, 0);
    bus_write(0xd1004, 0x19);
    tsc += 25000;
    timer_process();
    (void) bus_read(0xd101d);
    CHECK(mappings[0]->read_w(0xd1800, doc) == 0x0100);
    CHECK(mappings[0]->read_l(0xd1800, doc) == 0x05040302);
    CHECK(bus_read(0xd1800) == 0x06);
    CHECK(mappings[0]->read_w(0xd0000, doc) == 0xaa55);
    CHECK(mappings[0]->read_l(0xd0000, doc) == (uint32_t) (0xaa55 | (bus_read(0xd0002) << 16) | (bus_read(0xd0003) << 24)));
    stop();
}

int
main(void)
{
    strcpy(rom_paths.path, "romset/");
    timer_init();
    TIMER_USEC = 25ull << 32;
    timer_add(&idle, idle_poll, NULL, 0);
    idle_poll(NULL);

    clean_up();
    test_settings();
    test_rom();
    test_writable();
    test_doc();
    test_mixed();
    test_unknown();
    test_disabled();
    test_names();
    test_overlap();
    test_firmware();
    test_kinds();
    test_long_paths();
    test_lba_enhancers();
    test_words();
    clean_up();

    printf("%d failures\n", failures);
    return failures != 0;
}
