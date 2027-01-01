/* Exercise device options that depend on another one, without a real display. */
#include "qt_deviceconfig_depends.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLineEdit>
#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C" {
#include <86box/86box.h>
#include <86box/device.h>
}

static int logged;

extern "C" void
(pclog)(const char *, ...)
{
    logged++;
}

namespace {
unsigned checks;
unsigned failures;

void
check(const bool ok, const char *expression, const int line)
{
    ++checks;
    if (!ok) {
        std::fprintf(stderr, "%s:%d: %s\n", __FILE__, line, expression);
        ++failures;
    }
}

#define CHECK(x) check((x), #x, __LINE__)

/* A device with an empty socket (0), or a small (1), big (2) or other (3) chip. */
int
isChip(const char *value)
{
    return std::atoi(value) != 0;
}

/* What depends on a list of ROMs gets the name of one. */
int
isNew(const char *value)
{
    return !std::strncmp(value, "new", 3);
}

const device_config_t config[] = {
    { .name = "chip", .type = CONFIG_SELECTION },
    { .name = "rom", .type = CONFIG_BIOS,
      .bios = { { .internal_name = "old1", .files_no = 1 }, { .internal_name = "old2", .files_no = 1 },
                { .internal_name = "new1", .files_no = 1 }, { .internal_name = "new2", .files_no = 1 },
                { .internal_name = "none", .files_no = -1 } },
      .depends_on = "chip", .applies = isChip },
    { .name = "file", .type = CONFIG_STRING, .depends_on = "chip", .applies = isChip },
    { .name = "", .type = CONFIG_GROUP, .depends_on = "rom", .applies = isNew },
    { .name = "extra", .type = CONFIG_STRING },
    { .name = "lost", .type = CONFIG_STRING, .depends_on = "nothing", .applies = isChip },
    { .name = "kind", .type = CONFIG_SELECTION },
    { .name = "more", .type = CONFIG_STRING, .depends_on = "kind", .applies = isChip },
    { .name = "any", .type = CONFIG_STRING, .depends_on = "kind" } /* without a function */
};
enum { CHIP, ROM, FILE_NAME, GROUP, EXTRA, LOST, KIND, MORE, ANY };

struct Dialog {
    QWidget              page;
    QFormLayout         *form  = new QFormLayout(&page);
    QComboBox           *chip  = new QComboBox;
    QComboBox           *rom   = new QComboBox;
    QLineEdit           *file  = new QLineEdit;
    QGroupBox           *group = new QGroupBox;
    QLineEdit           *extra = new QLineEdit;
    QLineEdit           *lost  = new QLineEdit;
    QComboBox           *kind  = new QComboBox;
    QLineEdit           *more  = new QLineEdit;
    DeviceConfigDepends  depends { nullptr };

    Dialog(int selected, int version)
    {
        for (int i = 0; i < 4; i++)
            chip->addItem(QString::number(i), i);
        chip->setCurrentIndex(chip->findData(selected));
        for (int i = 0; i < 5; i++)
            rom->addItem(config[ROM].bios[i].internal_name, i);
        rom->setCurrentIndex(version);

        form->addRow(QStringLiteral("Chip"), chip);
        depends.add(&config[CHIP], form);
        form->addRow(QStringLiteral("ROM"), rom);
        depends.add(&config[ROM], form);
        form->addRow(QStringLiteral("File"), file);
        depends.add(&config[FILE_NAME], form);
        form->addRow(group);
        depends.add(&config[GROUP], form);
        auto *inner = new QFormLayout(group);
        inner->addRow(QStringLiteral("Extra"), extra);
        depends.add(&config[EXTRA], inner);
        form->addRow(QStringLiteral("Lost"), lost);
        depends.add(&config[LOST], form);
        for (int i = 0; i < 2; i++)
            kind->addItem(QString::number(i), i);
        form->addRow(QStringLiteral("Kind"), kind);
        depends.add(&config[KIND], form);
        form->addRow(QStringLiteral("More"), more);
        depends.add(&config[MORE], form);
        depends.start();
    }

    void select(int value) { chip->setCurrentIndex(chip->findData(value)); }
};

void
testShown()
{
    Dialog d(0, 0);

    /* An empty socket has no use for the others, nor for the names of their rows. */
    CHECK(d.rom->isHidden() && d.file->isHidden() && d.form->labelForField(d.rom)->isHidden());
    CHECK(d.depends.isLeftOut(&config[ROM]) && d.depends.isLeftOut(&config[FILE_NAME]));
    CHECK(!d.depends.isLeftOut(&config[CHIP]));

    for (const int chip : { 1, 2, 3 }) {
        d.select(chip);
        CHECK(!d.rom->isHidden() && !d.file->isHidden() && !d.form->labelForField(d.rom)->isHidden());
        CHECK(!d.depends.isLeftOut(&config[ROM]) && !d.depends.isLeftOut(&config[FILE_NAME]));
    }
    d.select(0);
    CHECK(d.rom->isHidden() && d.depends.isLeftOut(&config[ROM]));

    /* Without a choice, as with a value of a later version, nothing has a use. */
    d.select(1);
    d.select(9);
    CHECK((d.chip->currentIndex() == -1) && d.rom->isHidden() && d.file->isHidden());

    /* What depends on an option that is not there is as any other. */
    CHECK(!d.depends.isLeftOut(&config[LOST]));
}

/* The size of the page follows each choice, with that of the group in it. */
void
testSize()
{
    Dialog    d(0, 2);
    int       changes = 0;
    const int empty   = d.page.sizeHint().height();

    d.depends.changed = [&changes] { changes++; };
    d.select(3);
    const int whole = d.page.sizeHint().height();
    CHECK((changes == 1) && (whole > empty) && !d.group->isHidden());
    d.kind->setCurrentIndex(1);
    CHECK((changes == 2) && (d.page.sizeHint().height() > whole));
    d.kind->setCurrentIndex(0);
    CHECK((changes == 3) && (d.page.sizeHint().height() == whole));
    d.select(0);
    CHECK((changes == 4) && (d.page.sizeHint().height() == empty));
}

/* Without a function, it is shown with any choice, but not without one. */
void
testWithout()
{
    QWidget             page;
    auto               *form = new QFormLayout(&page);
    auto               *kind = new QComboBox;
    auto               *any  = new QLineEdit;
    DeviceConfigDepends depends(nullptr);

    for (int i = 0; i < 2; i++)
        kind->addItem(QString::number(i), i);
    form->addRow(QStringLiteral("Kind"), kind);
    depends.add(&config[KIND], form);
    form->addRow(QStringLiteral("Any"), any);
    depends.add(&config[ANY], form);
    depends.start();
    CHECK(!any->isHidden());
    kind->setCurrentIndex(1);
    CHECK(!any->isHidden());
    kind->setCurrentIndex(-1);
    CHECK(any->isHidden() && depends.isLeftOut(&config[ANY]));
}

/* A box decides too, as 0 or 1. */
void
testBox()
{
    static const device_config_t box_config[] = {
        { .name = "on", .type = CONFIG_BINARY },
        { .name = "", .type = CONFIG_GROUP, .depends_on = "on", .applies = isChip }
    };
    QWidget             page;
    auto               *form  = new QFormLayout(&page);
    auto               *on    = new QCheckBox;
    auto               *group = new QGroupBox;
    DeviceConfigDepends depends(nullptr);

    form->addRow(on);
    depends.add(&box_config[0], form);
    form->addRow(group);
    depends.add(&box_config[1], form);
    depends.start();

    CHECK(group->isHidden() && depends.isLeftOut(&box_config[1]));
    on->setChecked(true);
    CHECK(!group->isHidden() && !depends.isLeftOut(&box_config[1]));
    on->setChecked(false);
    CHECK(group->isHidden() && depends.isLeftOut(&box_config[1]));
}

/* Nothing applies to a list of ROMs that the dialog does not have. Only a name that is none is logged. */
void
testMissing()
{
    QWidget             page;
    auto               *form  = new QFormLayout(&page);
    auto               *chip  = new QComboBox;
    auto               *group = new QGroupBox;
    auto               *lost  = new QLineEdit;
    DeviceConfigDepends depends(nullptr);
    const int           before = logged;
#ifdef RELEASE_BUILD
    const int           lines  = 0; /* It has no log. */
#else
    const int           lines  = 1;
#endif

    chip->addItem(QStringLiteral("1"), 1);
    form->addRow(QStringLiteral("Chip"), chip);
    depends.add(&config[CHIP], form);
    depends.addMissing(&config[ROM]);
    form->addRow(group);
    depends.add(&config[GROUP], form);
    depends.start();
    CHECK(group->isHidden() && depends.isLeftOut(&config[GROUP]) && depends.isLeftOut(&config[ROM]));
    CHECK(logged == before);

    DeviceConfigDepends other(nullptr);
    form->addRow(QStringLiteral("Lost"), lost);
    other.add(&config[LOST], form);
    other.start();
    CHECK(!lost->isHidden() && !other.isLeftOut(&config[LOST]) && (logged == (before + lines)));
}

/* A group goes with all that is in it. This one depends on the name of a ROM. */
void
testGroup()
{
    Dialog d(1, 0);

    CHECK(d.group->isHidden() && d.depends.isLeftOut(&config[EXTRA]));
    d.rom->setCurrentIndex(2);
    CHECK(!d.group->isHidden() && !d.depends.isLeftOut(&config[EXTRA]));

    /* It is left out with the list of ROMs, and is back with it. */
    d.select(0);
    CHECK(d.group->isHidden() && d.depends.isLeftOut(&config[EXTRA]));
    d.select(2);
    CHECK(!d.group->isHidden() && !d.depends.isLeftOut(&config[EXTRA]));
    CHECK(Dialog(0, 2).group->isHidden());
}
}

int
main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);

    testShown();
    testSize();
    testWithout();
    testBox();
    testMissing();
    testGroup();

    std::printf("%u checks, %u failures\n", checks, failures);
    return failures != 0;
}
