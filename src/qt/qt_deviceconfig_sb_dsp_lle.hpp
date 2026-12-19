/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QT_DEVICECONFIG_SB_DSP_LLE_HPP
#define QT_DEVICECONFIG_SB_DSP_LLE_HPP
#include <QCheckBox>
#include <QComboBox>
#include <QSignalBlocker>
#include <QString>
#include <functional>
#include <memory>

namespace sb_dsp_lle_ui {
inline void
configure(QWidget *owner, QCheckBox *lle, QComboBox *version,
          std::function<bool(int)> available, const QString &missing)
{
    const auto preference = std::make_shared<bool>(lle->isChecked());
    const auto update     = [lle, version, available, missing, preference] {
        const bool present = available(version ? version->currentData().toInt() : 0);
        /* Like the PC-9801-118 Sound BIOS switch, hide the inactive choice
           while preserving its preference within this dialog. */
        const QSignalBlocker blocker(lle);
        lle->setEnabled(present);
        lle->setChecked(present && *preference);
        lle->setToolTip(present ? QString() : missing);
    };
    if (version)
        QObject::connect(version, QOverload<int>::of(&QComboBox::currentIndexChanged), owner, update);
    QObject::connect(lle, &QCheckBox::toggled, owner, [preference](bool checked) { *preference = checked; });
    update();
}
}
#endif
