/* Exercise real widget state transitions with no visible window. */
#include "qt_deviceconfig_sb_dsp_lle.hpp"
#include <QApplication>
#include <cstdio>

int
main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    QWidget      owner;
    QCheckBox    lle;
    QComboBox    version;
    version.addItem("2.01", 5);
    version.addItem("2.02", 6);
    sb_dsp_lle_ui::configure(&owner, &lle, &version, [](int type) { return type == 6; }, "Missing ROM");
    unsigned failures = 0;
#define CHECK(x)                                            \
    do {                                                    \
        if (!(x)) {                                         \
            std::fprintf(stderr, "%d: %s\n", __LINE__, #x); \
            failures++;                                     \
        }                                                   \
    } while (0)
    CHECK(!lle.isEnabled() && !lle.isChecked());
    CHECK(lle.toolTip() == "Missing ROM");
    version.setCurrentIndex(1);
    CHECK(lle.isEnabled() && lle.toolTip().isEmpty());
    lle.setChecked(true);
    CHECK(lle.isChecked());
    version.setCurrentIndex(0);
    CHECK(!lle.isChecked() && !lle.isEnabled());
    version.setCurrentIndex(1);
    CHECK(lle.isChecked() && lle.isEnabled());
    lle.setChecked(false);
    version.setCurrentIndex(0);
    CHECK(!lle.isEnabled() && !lle.isChecked());
    version.setCurrentIndex(1);
    CHECK(lle.isEnabled() && !lle.isChecked());
    // A saved checked value must also be hidden on opening an unavailable ROM.
    QCheckBox loaded;
    loaded.setChecked(true);
    version.setCurrentIndex(0);
    sb_dsp_lle_ui::configure(&owner, &loaded, &version, [](int type) { return type == 6; }, "Missing ROM");
    CHECK(!loaded.isChecked() && !loaded.isEnabled());
    version.setCurrentIndex(1);
    CHECK(loaded.isChecked() && loaded.isEnabled());
    QCheckBox fixed;
    fixed.setChecked(true);
    sb_dsp_lle_ui::configure(&owner, &fixed, nullptr, [](int) { return false; }, "Missing fixed ROM");
    CHECK(!fixed.isEnabled() && !fixed.isChecked());
    return failures ? 1 : 0;
}
