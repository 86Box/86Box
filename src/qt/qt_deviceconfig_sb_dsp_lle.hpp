/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QT_DEVICECONFIG_SB_DSP_LLE_HPP
#define QT_DEVICECONFIG_SB_DSP_LLE_HPP
#include <QAbstractButton>
#include <QCheckBox>
#include <QComboBox>
#include <QString>
#include <functional>

namespace sb_dsp_lle_ui {
inline void
configure(QWidget *owner, QCheckBox *lle, QComboBox *version, QAbstractButton *accept,
          std::function<bool(int)> available, const QString &missing)
{
    const auto update = [lle, version, accept, available, missing] {
        const bool present = available(version ? version->currentData().toInt() : 0);
        /* Preserve a loaded checked value, allowing the user to turn it off.
           Saving it is blocked until its firmware is available. */
        lle->setEnabled(present || lle->isChecked());
        lle->setToolTip(present ? QString() : missing);
        accept->setEnabled(!lle->isChecked() || present);
    };
    if (version)
        QObject::connect(version, QOverload<int>::of(&QComboBox::currentIndexChanged), owner, update);
    QObject::connect(lle, &QCheckBox::toggled, owner, update);
    update();
}
}
#endif
