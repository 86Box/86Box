/* Exercise real widget state transitions with no visible window. */
#include "qt_deviceconfig_sb_dsp_lle.hpp"
#include <QApplication>
#include <QPushButton>
#include <cstdio>

int
main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    QWidget      owner;
    QCheckBox    lle;
    QComboBox    version;
    QPushButton  accept;
    version.addItem("2.01", 5);
    version.addItem("2.02", 6);
    sb_dsp_lle_ui::configure(&owner, &lle, &version, &accept, [](int type) { return type == 6; }, "Missing ROM");
    unsigned failures = 0;
#define CHECK(x)                                            \
    do {                                                    \
        if (!(x)) {                                         \
            std::fprintf(stderr, "%d: %s\n", __LINE__, #x); \
            failures++;                                     \
        }                                                   \
    } while (0)
    CHECK(!lle.isEnabled() && !lle.isChecked() && accept.isEnabled());
    CHECK(lle.toolTip() == "Missing ROM");
    version.setCurrentIndex(1);
    CHECK(lle.isEnabled() && lle.toolTip().isEmpty());
    lle.setChecked(true);
    CHECK(accept.isEnabled());
    version.setCurrentIndex(0);
    CHECK(lle.isChecked() && lle.isEnabled() && !accept.isEnabled());
    lle.setChecked(false);
    CHECK(!lle.isEnabled() && accept.isEnabled());
    QCheckBox fixed;
    fixed.setChecked(true);
    sb_dsp_lle_ui::configure(&owner, &fixed, nullptr, &accept, [](int) { return false; }, "Missing fixed ROM");
    CHECK(fixed.isEnabled() && fixed.isChecked() && !accept.isEnabled());
    fixed.setChecked(false);
    CHECK(!fixed.isEnabled() && accept.isEnabled());
    return failures ? 1 : 0;
}
