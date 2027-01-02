/* Exercise device options that depend on another one, without a real display. */
#include "qt_deviceconfig_depends.hpp"
#include "qt_filefield.hpp"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QEvent>
#include <QFormLayout>
#include <QGroupBox>
#include <QLineEdit>
#include <QStringList>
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

/* The other chip takes no version but the new ones and none. */
int
romFits(const char *value, const char *choice)
{
    CHECK(isChip(value));
    return std::strcmp(value, "3") || !std::strncmp(choice, "new", 3) || !std::strcmp(choice, "none");
}

/* A file is for the chips with the digits in its name. */
int
fileFits(const char *value, const char *choice)
{
    CHECK(isChip(value));
    return std::strstr(choice, value) != nullptr;
}

/* What depends on a list of ROMs gets the name of one. */
int
isNew(const char *value)
{
    return !std::strncmp(value, "new", 3);
}

/* The file for a box that is checked starts with a y. */
int
isYes(const char *value, const char *choice)
{
    return !std::strcmp(value, "1") == (choice[0] == 'y');
}

const device_config_t config[] = {
    { .name = "chip", .type = CONFIG_SELECTION },
    { .name = "rom", .type = CONFIG_BIOS, .default_string = "old2",
      .bios = { { .internal_name = "old1", .files_no = 1 }, { .internal_name = "old2", .files_no = 1 },
                { .internal_name = "new1", .files_no = 1 }, { .internal_name = "new2", .files_no = 1 },
                { .internal_name = "none", .files_no = -1 } },
      .depends_on = "chip", .applies = isChip, .fits = romFits },
    { .name = "file", .type = CONFIG_FNAME, .depends_on = "chip", .applies = isChip, .fits = fileFits },
    { .name = "", .type = CONFIG_GROUP, .depends_on = "rom", .applies = isNew },
    { .name = "extra", .type = CONFIG_STRING },
    { .name = "lost", .type = CONFIG_STRING, .depends_on = "nothing", .applies = isChip },
    { .name = "kind", .type = CONFIG_SELECTION },
    { .name = "more", .type = CONFIG_STRING, .depends_on = "kind", .applies = isChip },
    { .name = "any", .type = CONFIG_FNAME, .depends_on = "kind" }, /* without functions */
    { .name = "one", .type = CONFIG_FNAME, .depends_on = "kind", .applies = isChip }
};
enum { CHIP, ROM, FILE_NAME, GROUP, EXTRA, LOST, KIND, MORE, ANY, ONE };

struct Dialog {
    QWidget              page;
    QFormLayout         *form  = new QFormLayout(&page);
    QComboBox           *chip  = new QComboBox;
    QComboBox           *rom   = new QComboBox;
    FileField           *file  = new FileField;
    QGroupBox           *group = new QGroupBox;
    QLineEdit           *extra = new QLineEdit;
    QLineEdit           *lost  = new QLineEdit;
    QComboBox           *kind  = new QComboBox;
    QLineEdit           *more  = new QLineEdit;
    DeviceConfigDepends  depends { nullptr };

    /* The ROMs that have files, as places in the list. */
    Dialog(int selected, const QString &romSetting, const QString &name, const QList<int> &roms = { 0, 1, 2, 3, 4 })
    {
        for (int i = 0; i < 4; i++)
            chip->addItem(QString::number(i), i);
        chip->setCurrentIndex(chip->findData(selected));
        for (const int i : roms)
            rom->addItem(config[ROM].bios[i].internal_name, i);
        file->setFileName(name);

        form->addRow(QStringLiteral("Chip"), chip);
        depends.add(&config[CHIP], form);
        form->addRow(QStringLiteral("ROM"), rom);
        depends.add(&config[ROM], form, romSetting);
        form->addRow(QStringLiteral("File"), file);
        depends.add(&config[FILE_NAME], form, name);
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

    void choose(const QString &name, bool typed = false)
    {
        file->setFileName(name);
        emit file->fileSelected(name, typed);
    }

    QString roms() const
    {
        QStringList names;

        for (int i = 0; i < rom->count(); i++)
            names.append(((i == rom->currentIndex()) ? QStringLiteral("*") : QString()) + rom->itemText(i));
        return names.join(' ');
    }

    bool warns() const { return warns(file); }

    static bool warns(const FileField *field)
    {
        const auto actions = field->findChild<QLineEdit *>()->actions();

        return !actions.isEmpty() && actions[0]->isVisible() && !actions[0]->toolTip().isEmpty();
    }
};

void
testShown()
{
    Dialog d(0, "old1", "");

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
    Dialog    d(0, "new1", "");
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

/* The list of ROMs is as wide as the names in it need, also if a choice brings longer ones. */
void
testWidth()
{
    QWidget             page;
    auto               *form = new QFormLayout(&page);
    auto               *chip = new QComboBox;
    auto               *rom  = new QComboBox;
    DeviceConfigDepends depends(nullptr);

    for (const int i : { 1, 3 })
        chip->addItem(QString::number(i), i);
    for (int i = 0; i < 5; i++)
        rom->addItem(QString(config[ROM].bios[i].internal_name).repeated(QString(config[ROM].bios[i].internal_name).startsWith("old") ? 9 : 1), i);
    form->addRow(QStringLiteral("Chip"), chip);
    depends.add(&config[CHIP], form);
    form->addRow(QStringLiteral("ROM"), rom);
    depends.add(&config[ROM], form, QStringLiteral("new1"));
    chip->setCurrentIndex(1);
    depends.start();

    const int narrow = page.minimumSizeHint().width();
    chip->setCurrentIndex(0);
    CHECK(rom->findText(QStringLiteral("old1").repeated(9)) >= 0);
    CHECK((rom->minimumWidth() >= rom->sizeHint().width()) && (page.minimumSizeHint().width() > narrow));
}

/* An option does not need both functions. */
void
testWithout()
{
    QWidget             page;
    auto               *form = new QFormLayout(&page);
    auto               *kind = new QComboBox;
    auto               *any  = new FileField;
    auto               *one  = new FileField;
    DeviceConfigDepends depends(nullptr);

    for (int i = 0; i < 2; i++)
        kind->addItem(QString::number(i), i);
    form->addRow(QStringLiteral("Kind"), kind);
    depends.add(&config[KIND], form);
    form->addRow(QStringLiteral("Any"), any);
    depends.add(&config[ANY], form);
    form->addRow(QStringLiteral("One"), one);
    depends.add(&config[ONE], form);
    depends.start();

    /* One is always shown, and has any file without a warning or another choice. */
    CHECK(!any->isHidden() && one->isHidden());
    any->setFileName(QStringLiteral("a.bin"));
    emit any->fileSelected(QStringLiteral("a.bin"), false);
    CHECK((kind->currentIndex() == 0) && !Dialog::warns(any));
    /* The other has any file too, but only where it applies. */
    kind->setCurrentIndex(1);
    CHECK(!any->isHidden() && !one->isHidden());
    kind->setCurrentIndex(0);
    emit one->fileSelected(QStringLiteral("a.bin"), false);
    CHECK((kind->currentIndex() == 1) && !one->isHidden());
}

/* Hiding the field that has the focus ends the input in it, which does not undo the choice. */
struct EndInput : QObject {
    FileField *field;

    explicit EndInput(FileField *parent) : QObject(parent), field(parent) { field->installEventFilter(this); }
    bool eventFilter(QObject *, QEvent *event) override
    {
        if (event->type() == QEvent::HideToParent)
            emit field->fileSelected(field->fileName(), true);
        return false;
    }
};

void
testFocus()
{
    Dialog d(1, "old1", "");

    new EndInput(d.file);
    d.file->setFileName("chip2.bin");
    d.select(0);
    CHECK((d.chip->currentData().toInt() == 0) && d.file->isHidden() && d.rom->isHidden());
    d.select(2);
    CHECK((d.file->fileName() == "chip2.bin") && !d.file->isHidden() && !d.warns());
}

/* A box decides too, as 0 or 1. */
void
testBox()
{
    static const device_config_t box_config[] = {
        { .name = "on", .type = CONFIG_BINARY },
        { .name = "", .type = CONFIG_GROUP, .depends_on = "on", .applies = isChip },
        { .name = "file", .type = CONFIG_FNAME, .depends_on = "on", .fits = isYes }
    };
    QWidget             page;
    auto               *form  = new QFormLayout(&page);
    auto               *on    = new QCheckBox;
    auto               *group = new QGroupBox;
    auto               *file  = new FileField;
    DeviceConfigDepends depends(nullptr);

    form->addRow(on);
    depends.add(&box_config[0], form);
    form->addRow(group);
    depends.add(&box_config[1], form);
    form->addRow(QStringLiteral("File"), file);
    depends.add(&box_config[2], form, QStringLiteral("yes"));
    file->setFileName(QStringLiteral("yes"));
    depends.start();

    CHECK(group->isHidden() && depends.isLeftOut(&box_config[1]) && Dialog::warns(file));
    on->setChecked(true);
    CHECK(!group->isHidden() && !depends.isLeftOut(&box_config[1]) && !Dialog::warns(file));
    /* A file checks the box, or clears it. */
    emit file->fileSelected(QStringLiteral("no"), false);
    CHECK(!on->isChecked() && group->isHidden());
    emit file->fileSelected(QStringLiteral("yes"), false);
    CHECK(on->isChecked() && !group->isHidden());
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

/* A new ROM can change another list before it in turn, as the sizes of the memory. The
   dialog does that when all is done, and when a ROM is picked. */
void
testBack()
{
    static const device_config_t back_config[] = {
        { .name = "memory", .type = CONFIG_SELECTION },
        { .name = "much", .type = CONFIG_STRING, .depends_on = "memory", .applies = isChip }
    };
    QWidget             page;
    auto               *form   = new QFormLayout(&page);
    auto               *chip   = new QComboBox;
    auto               *memory = new QComboBox;
    auto               *much   = new QLineEdit;
    auto               *rom    = new QComboBox;
    DeviceConfigDepends depends(nullptr);

    for (int i = 0; i < 4; i++)
        chip->addItem(QString::number(i), i);
    chip->setCurrentIndex(1);
    for (int i = 0; i < 2; i++)
        memory->addItem(QString::number(i), i);
    memory->setCurrentIndex(1);
    for (int i = 0; i < 4; i++)
        rom->addItem(config[ROM].bios[i].internal_name, i);
    const auto limits = [&] { memory->setCurrentIndex(rom->currentText().startsWith(QStringLiteral("old")) ? 1 : 0); };

    form->addRow(chip);
    depends.add(&config[CHIP], form);
    form->addRow(memory);
    depends.add(&back_config[0], form);
    form->addRow(much);
    depends.add(&back_config[1], form);
    form->addRow(rom);
    depends.add(&config[ROM], form, QStringLiteral("old1"));
    depends.start();
    depends.changed = limits;
    QObject::connect(rom, QOverload<int>::of(&QComboBox::currentIndexChanged), limits);
    CHECK(!much->isHidden());
    chip->setCurrentIndex(3);
    CHECK((memory->currentIndex() == 0) && much->isHidden() && depends.isLeftOut(&back_config[1]));
    chip->setCurrentIndex(1);
    CHECK((memory->currentIndex() == 1) && !much->isHidden() && !depends.isLeftOut(&back_config[1]));
    /* The pick stays, although the memory changes the options after it. */
    rom->setCurrentIndex(3);
    CHECK((rom->currentText() == "new2") && (memory->currentIndex() == 0) && much->isHidden());
}

/* The dialog can be closed with OK before the field has told of a typed name. */
void
testFinish()
{
    Dialog d(1, "old1", "a1");

    d.file->setFileName(QStringLiteral("b2"));
    CHECK(d.chip->currentIndex() == 1);
    d.depends.finish();
    CHECK(d.chip->currentIndex() == 2);
    /* One that was there before does not undo a choice, nor does one that is not shown. */
    d.select(1);
    d.depends.finish();
    CHECK(d.chip->currentIndex() == 1);
    /* Nor does one that was typed before the choice, if the field still has the focus. */
    d.file->setFileName(QStringLiteral("d2"));
    d.select(3);
    d.depends.finish();
    CHECK(d.chip->currentIndex() == 3);
    d.select(0);
    d.file->setFileName(QStringLiteral("c3"));
    d.depends.finish();
    CHECK(d.chip->currentIndex() == 0);
}

/* A group goes with all that is in it. This one depends on the name of a ROM. */
void
testGroup()
{
    Dialog d(1, "old1", "");

    CHECK(d.group->isHidden() && d.depends.isLeftOut(&config[EXTRA]));
    d.rom->setCurrentIndex(2);
    CHECK(!d.group->isHidden() && !d.depends.isLeftOut(&config[EXTRA]));

    /* It is left out with the list of ROMs, and is back with it. */
    d.select(0);
    CHECK(d.group->isHidden() && d.depends.isLeftOut(&config[EXTRA]));
    d.select(2);
    CHECK(!d.group->isHidden() && !d.depends.isLeftOut(&config[EXTRA]));
    CHECK(Dialog(0, "new1", "").group->isHidden());

    /* It follows if another chip changes the ROM. */
    d.rom->setCurrentIndex(0);
    CHECK(d.group->isHidden());
    d.select(3);
    CHECK((d.roms() == "*new1 new2 none") && !d.group->isHidden());
    d.select(1);
    CHECK((d.roms() == "*old1 old2 new1 new2 none") && d.group->isHidden());
}

void
testRoms()
{
    Dialog d(1, "old1", "");

    /* The wanted one is back when it fits again. */
    CHECK(d.roms() == "*old1 old2 new1 new2 none");
    d.select(3);
    CHECK((d.roms() == "*new1 new2 none") && d.rom->isEnabled());
    d.select(2);
    CHECK(d.roms() == "*old1 old2 new1 new2 none");

    /* Another one can be chosen. */
    d.rom->setCurrentIndex(3);
    d.select(3);
    CHECK(d.roms() == "new1 *new2 none");
    d.select(1);
    CHECK(d.roms() == "old1 old2 new1 *new2 none");
    d.rom->setCurrentIndex(4);
    d.select(3);
    CHECK(d.roms() == "new1 new2 *none");

    /* If there are no files for the wanted one, the default takes its place, or the first
       that has files. One without files, like none, has to be chosen. */
    CHECK(Dialog(1, "new2", "", { 0, 1, 4 }).roms() == "old1 *old2 none");
    CHECK(Dialog(1, "new2", "", { 0, 2, 4 }).roms() == "*old1 new1 none");
    Dialog none(3, "new2", "", { 0, 1, 4 });
    CHECK((none.roms() == "none") && none.rom->isEnabled());
    none.select(1);
    CHECK(none.roms() == "old1 *old2 none");
    CHECK(!Dialog(1, "old1", "", { 0 }).rom->isEnabled());
}

void
testFiles()
{
    Dialog d(1, "old1", "chip2.img");

    /* Nothing is selected by opening the dialog, or by leaving the field. */
    CHECK((d.chip->currentIndex() == 1) && d.warns());
    d.choose("chip2.img", true);
    CHECK((d.chip->currentIndex() == 1) && d.warns());
    d.choose("chip2.img");
    CHECK((d.chip->currentIndex() == 2) && !d.warns());
    d.choose("chip3.img", true);
    CHECK((d.chip->currentIndex() == 3) && !d.warns());

    /* A file for more than one, for none, or no file. */
    d.choose("chip12.img");
    CHECK((d.chip->currentIndex() == 3) && d.warns());
    d.select(1);
    CHECK(!d.warns());
    d.choose("chip.img");
    CHECK((d.chip->currentIndex() == 1) && d.warns());
    d.choose("");
    CHECK((d.chip->currentIndex() == 1) && !d.warns());

    /* No warning while a name is typed, nor for an empty socket. */
    d.choose("chip.img");
    d.file->findChild<QLineEdit *>()->setText("chip.im");
    CHECK(!d.warns());
    d.choose("chip.im", true);
    CHECK(d.warns());
    d.select(0);
    CHECK(!d.warns());
    d.select(2);
    CHECK(d.warns());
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
    testFocus();
    testBox();
    testMissing();
    testBack();
    testFinish();
    testWidth();
    testGroup();
    testRoms();
    testFiles();

    std::printf("%u checks, %u failures\n", checks, failures);
    return failures != 0;
}
