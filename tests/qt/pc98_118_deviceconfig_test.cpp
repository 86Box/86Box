/* Exercise PC-9801-118 settings dependencies without a real display. */
#include "qt_deviceconfig_pc98_118.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QWidget>
#include <cstdio>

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

QStringList
itemLabels(const QComboBox *combo)
{
    QStringList result;
    for (int i = 0; i < combo->count(); ++i)
        result.append(combo->itemText(i));
    return result;
}

void
checkAllLabels(const QComboBox *combo, const QString &expected)
{
    CHECK(combo->count() > 0);
    for (int i = 0; i < combo->count(); ++i)
        CHECK(combo->itemText(i) == expected);
}

struct Controls {
    QWidget    dialog;
    QCheckBox *pnp;
    QComboBox *hostGroup;
    QComboBox *dmaChannels;
    QComboBox *pcmIrq;
    QCheckBox *rom;
    QStringList dmaLabels;
    QStringList pcmLabels;

    Controls()
        : pnp(new QCheckBox(QStringLiteral("Plug and Play"), &dialog))
        , hostGroup(new QComboBox(&dialog))
        , dmaChannels(new QComboBox(&dialog))
        , pcmIrq(new QComboBox(&dialog))
        , rom(new QCheckBox(QStringLiteral("Sound BIOS at CC000H"), &dialog))
    {
        pnp->setObjectName(QStringLiteral("pnp"));
        hostGroup->setObjectName(QStringLiteral("host_group"));
        dmaChannels->setObjectName(QStringLiteral("dma_channels"));
        pcmIrq->setObjectName(QStringLiteral("pcm_irq"));
        rom->setObjectName(QStringLiteral("rom"));

        hostGroup->addItem(QStringLiteral("Group 1"), 1);
        hostGroup->addItem(QStringLiteral("Group 3"), 3);
        hostGroup->addItem(QStringLiteral("Groups 2/4/5"), 5);
        hostGroup->setCurrentIndex(2);

        dmaChannels->addItem(QStringLiteral("One channel"), 1);
        dmaChannels->addItem(QStringLiteral("Two channels"), 2);
        dmaChannels->setCurrentIndex(1);

        pcmIrq->addItem(QStringLiteral("INT5 (IRQ 12)"), 0);
        pcmIrq->addItem(QStringLiteral("INT1 (IRQ 5)"), 1);
        pcmIrq->addItem(QStringLiteral("INT41 (IRQ 10)"), 2);
        pcmIrq->addItem(QStringLiteral("INT0 (IRQ 3)"), 3);
        pcmIrq->setCurrentIndex(2);

        /* Deliberately save non-default legacy choices before enabling PnP. */
        rom->setChecked(true);

        dmaLabels = itemLabels(dmaChannels);
        pcmLabels = itemLabels(pcmIrq);
    }
};

const QString assigned = QStringLiteral("PnP assigned");
const QString pnpOff = QStringLiteral("Not applicable (PnP off)");
const QString groupOff = QStringLiteral("Not applicable (machine group)");

void
testToggleAndRetention()
{
    Controls controls;
    pc98_118_ui::configure(&controls.dialog, assigned, pnpOff, groupOff);

    CHECK(!controls.pnp->isChecked());
    CHECK(controls.pnp->isEnabled());
    CHECK(controls.hostGroup->isEnabled());

    /* PnP off: only SW7 is greyed out. The saved DMA choice is still there. */
    CHECK(!controls.dmaChannels->isEnabled());
    CHECK(controls.dmaChannels->currentIndex() == 1);
    CHECK(controls.dmaChannels->currentData().toInt() == 2);
    checkAllLabels(controls.dmaChannels, pnpOff);
    CHECK(controls.pcmIrq->isEnabled());
    CHECK(controls.pcmIrq->currentIndex() == 2);
    CHECK(controls.pcmIrq->currentData().toInt() == 2);
    CHECK(itemLabels(controls.pcmIrq) == controls.pcmLabels);
    CHECK(controls.rom->isEnabled() && controls.rom->isChecked());

    /* Turning PnP on greys the legacy codec choices without clearing them,
     * but Sound BIOS is shown inactive (unchecked and disabled). */
    controls.pnp->click();
    CHECK(controls.pnp->isChecked());
    CHECK(!controls.pcmIrq->isEnabled());
    CHECK(controls.pcmIrq->currentIndex() == 2);
    CHECK(controls.pcmIrq->currentData().toInt() == 2);
    checkAllLabels(controls.pcmIrq, assigned);
    CHECK(!controls.rom->isEnabled() && !controls.rom->isChecked());
    CHECK(controls.dmaChannels->isEnabled());
    CHECK(controls.dmaChannels->currentIndex() == 1);
    CHECK(controls.dmaChannels->currentData().toInt() == 2);
    CHECK(itemLabels(controls.dmaChannels) == controls.dmaLabels);
    CHECK(controls.hostGroup->isEnabled());

    /* Change SW7 while PnP makes it applicable, then hide it again. */
    controls.dmaChannels->setCurrentIndex(0);
    controls.pnp->click();
    CHECK(controls.pcmIrq->isEnabled());
    CHECK(itemLabels(controls.pcmIrq) == controls.pcmLabels);
    CHECK(controls.pcmIrq->currentIndex() == 2);
    CHECK(controls.rom->isEnabled() && controls.rom->isChecked());
    CHECK(!controls.dmaChannels->isEnabled());
    CHECK(controls.dmaChannels->currentIndex() == 0);
    CHECK(controls.dmaChannels->currentData().toInt() == 1);
    checkAllLabels(controls.dmaChannels, pnpOff);

    /* Edit the legacy choices while they are available, then round-trip. */
    controls.pcmIrq->setCurrentIndex(3);
    controls.rom->setChecked(false);
    controls.pnp->click();
    CHECK(!controls.pcmIrq->isEnabled());
    CHECK(controls.pcmIrq->currentIndex() == 3);
    CHECK(controls.pcmIrq->currentData().toInt() == 3);
    checkAllLabels(controls.pcmIrq, assigned);
    CHECK(!controls.rom->isEnabled() && !controls.rom->isChecked());
    CHECK(controls.dmaChannels->isEnabled());
    CHECK(controls.dmaChannels->currentIndex() == 0);
    CHECK(controls.dmaChannels->currentData().toInt() == 1);
    CHECK(itemLabels(controls.dmaChannels) == controls.dmaLabels);
    controls.pnp->click();
    CHECK(itemLabels(controls.pcmIrq) == controls.pcmLabels);
    CHECK(controls.pcmIrq->currentIndex() == 3);
    CHECK(controls.rom->isEnabled() && !controls.rom->isChecked());
}

void
testHostGroups()
{
    Controls controls;
    pc98_118_ui::configure(&controls.dialog, assigned, pnpOff, groupOff);
    controls.pnp->click();

    for (const int index : { 0, 1 }) {
        controls.hostGroup->setCurrentIndex(index);
        CHECK(controls.pnp->isChecked());
        CHECK(controls.hostGroup->isEnabled());
        CHECK(!controls.dmaChannels->isEnabled());
        CHECK(controls.dmaChannels->currentIndex() == 1);
        CHECK(controls.dmaChannels->currentData().toInt() == 2);
        checkAllLabels(controls.dmaChannels, groupOff);
        CHECK(!controls.pcmIrq->isEnabled());
        checkAllLabels(controls.pcmIrq, assigned);
        CHECK(!controls.rom->isEnabled() && !controls.rom->isChecked());
    }

    /* Only group 5 uses the two-channel descriptor under PnP. */
    controls.hostGroup->setCurrentIndex(2);
    CHECK(controls.dmaChannels->isEnabled());
    CHECK(itemLabels(controls.dmaChannels) == controls.dmaLabels);
    CHECK(controls.dmaChannels->currentIndex() == 1);

    /* With PnP off, SW7 is unavailable for every host group. */
    controls.pnp->click();
    for (const int index : { 0, 1, 2 }) {
        controls.hostGroup->setCurrentIndex(index);
        CHECK(!controls.pnp->isChecked());
        CHECK(!controls.dmaChannels->isEnabled());
        CHECK(controls.dmaChannels->currentIndex() == 1);
        CHECK(controls.dmaChannels->currentData().toInt() == 2);
        checkAllLabels(controls.dmaChannels, pnpOff);
        CHECK(controls.pcmIrq->isEnabled());
        CHECK(itemLabels(controls.pcmIrq) == controls.pcmLabels);
        CHECK(controls.rom->isEnabled() && controls.rom->isChecked());
    }
    controls.hostGroup->setCurrentIndex(2);
    controls.pnp->click();
    CHECK(controls.dmaChannels->isEnabled());
    CHECK(itemLabels(controls.dmaChannels) == controls.dmaLabels);
    CHECK(!controls.rom->isEnabled() && !controls.rom->isChecked());
}

void
testSavedPnpStateAndRestoration()
{
    /* A config saved with PnP already on must still open inactive, while the
     * saved SW4 preference remains available if PnP is turned off. */
    for (const bool savedRom : { false, true }) {
        Controls controls;
        controls.rom->setChecked(savedRom);
        controls.pnp->setChecked(true);
        pc98_118_ui::configure(&controls.dialog, assigned, pnpOff, groupOff);
        CHECK(controls.pnp->isChecked());
        CHECK(!controls.rom->isEnabled());
        CHECK(!controls.rom->isChecked());

        controls.pnp->click();
        CHECK(!controls.pnp->isChecked());
        CHECK(controls.rom->isEnabled());
        CHECK(controls.rom->isChecked() == savedRom);

        controls.pnp->click();
        CHECK(controls.rom->isChecked() == false);
        CHECK(!controls.rom->isEnabled());
        CHECK(!controls.rom->isChecked());

        /* A disabled checkbox cannot be activated through click(). */
        controls.rom->click();
        CHECK(!controls.rom->isChecked());
        controls.pnp->click();
        CHECK(controls.rom->isEnabled());
        CHECK(controls.rom->isChecked() == savedRom);
    }

    /* A change made while non-PnP is the preference restored on return. */
    Controls controls;
    pc98_118_ui::configure(&controls.dialog, assigned, pnpOff, groupOff);
    controls.rom->click();
    CHECK(!controls.rom->isChecked());
    controls.pnp->click();
    CHECK(!controls.rom->isEnabled() && !controls.rom->isChecked());
    controls.pnp->click();
    CHECK(controls.rom->isEnabled() && !controls.rom->isChecked());
}

void
testSuppliedTextAndMissingWidgets()
{
    Controls controls;
    const QString customAssigned = QStringLiteral("assigned by guest <&>");
    const QString customOff = QStringLiteral("unused while PnP is off");
    const QString customGroup = QStringLiteral("unused for this group");
    pc98_118_ui::configure(&controls.dialog, customAssigned, customOff, customGroup);
    checkAllLabels(controls.dmaChannels, customOff);
    controls.pnp->click();
    checkAllLabels(controls.pcmIrq, customAssigned);
    controls.hostGroup->setCurrentIndex(0);
    checkAllLabels(controls.dmaChannels, customGroup);

    pc98_118_ui::configure(nullptr, assigned, pnpOff, groupOff);
    CHECK(true);
    QWidget empty;
    pc98_118_ui::configure(&empty, assigned, pnpOff, groupOff);
    CHECK(true);
    QWidget partial;
    auto *onlyPnp = new QCheckBox(&partial);
    onlyPnp->setObjectName(QStringLiteral("pnp"));
    pc98_118_ui::configure(&partial, assigned, pnpOff, groupOff);
    onlyPnp->click();
    CHECK(onlyPnp->isEnabled() && onlyPnp->isChecked());
}
} // namespace

int
main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication application(argc, argv);
    testToggleAndRetention();
    testHostGroups();
    testSavedPnpStateAndRestoration();
    testSuppliedTextAndMissingWidgets();
    std::printf("PC-9801-118 Qt settings: %u checks, %u failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
