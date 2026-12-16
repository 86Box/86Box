/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          PC-9801-118 device configuration dependencies.
 *
 *          Copyright 2026 The 86Box development team
 */
#include "qt_deviceconfig_pc98_118.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QObject>
#include <QOverload>
#include <QStringList>
#include <QWidget>

namespace {
class PC98_118ConfigDependencies final : public QObject {
public:
    PC98_118ConfigDependencies(QWidget *dialog, const QString &pnpAssigned, const QString &pnpOff, const QString &hostGroup)
        : QObject(dialog)
        , m_pnp(dialog->findChild<QCheckBox *>("pnp"))
        , m_hostGroup(dialog->findChild<QComboBox *>("host_group"))
        , m_dmaChannels(dialog->findChild<QComboBox *>("dma_channels"))
        , m_pcmIrq(dialog->findChild<QComboBox *>("pcm_irq"))
        , m_rom(dialog->findChild<QCheckBox *>("rom"))
        , m_pnpAssigned(pnpAssigned)
        , m_pnpOff(pnpOff)
        , m_hostGroupUnavailable(hostGroup)
    {
        if (!m_pnp || !m_hostGroup || !m_dmaChannels || !m_pcmIrq || !m_rom)
            return;

        m_dmaLabels     = itemLabels(m_dmaChannels);
        m_pcmLabels     = itemLabels(m_pcmIrq);
        m_romPreference = m_rom->isChecked();
        connect(m_pnp, &QCheckBox::toggled, this, [this] { update(); });
        connect(m_hostGroup, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { update(); });
        connect(m_rom, &QCheckBox::toggled, this, [this](bool checked) {
            if (!m_syncingRom)
                m_romPreference = checked;
        });
        update();
    }

private:
    static QStringList itemLabels(const QComboBox *combo)
    {
        QStringList labels;
        for (int i = 0; i < combo->count(); ++i)
            labels.append(combo->itemText(i));
        return labels;
    }

    static void setInactiveText(QComboBox *combo, const QStringList &labels, const QString &text)
    {
        for (int i = 0; i < combo->count() && i < labels.count(); ++i)
            combo->setItemText(i, text);
    }

    static void restoreLabels(QComboBox *combo, const QStringList &labels)
    {
        for (int i = 0; i < combo->count() && i < labels.count(); ++i)
            combo->setItemText(i, labels.at(i));
    }

    void update()
    {
        if (!m_pnp || !m_hostGroup || !m_dmaChannels || !m_pcmIrq || !m_rom)
            return;

        const bool pnpEnabled = m_pnp->isChecked();

        /* PnP assigns the codec interrupt. The legacy selector remains
         * saved but is neither enabled nor shown as the active choice. */
        m_pcmIrq->setEnabled(!pnpEnabled);
        if (pnpEnabled)
            setInactiveText(m_pcmIrq, m_pcmLabels, m_pnpAssigned);
        else
            restoreLabels(m_pcmIrq, m_pcmLabels);

        /* SW4 only selects the non-PnP memory window. Hide its checked state
         * under PnP, but remember the preference so switching back to
         * non-PnP in this dialog restores the user's choice. */
        m_syncingRom = true;
        m_rom->setEnabled(!pnpEnabled);
        m_rom->setChecked(!pnpEnabled && m_romPreference);
        m_syncingRom = false;

        /* SW7 is used only by the full-board host group under PnP. */
        const bool hostGroupUsesDma = m_hostGroup->currentData().toInt() == 5;
        const bool dmaApplicable = pnpEnabled && hostGroupUsesDma;
        m_dmaChannels->setEnabled(dmaApplicable);
        if (!pnpEnabled)
            setInactiveText(m_dmaChannels, m_dmaLabels, m_pnpOff);
        else if (!hostGroupUsesDma)
            setInactiveText(m_dmaChannels, m_dmaLabels, m_hostGroupUnavailable);
        else
            restoreLabels(m_dmaChannels, m_dmaLabels);
    }

    QCheckBox  *m_pnp;
    QComboBox  *m_hostGroup;
    QComboBox  *m_dmaChannels;
    QComboBox  *m_pcmIrq;
    QCheckBox  *m_rom;
    QStringList m_dmaLabels;
    QStringList m_pcmLabels;
    bool        m_romPreference = false;
    bool        m_syncingRom    = false;
    const QString m_pnpAssigned;
    const QString m_pnpOff;
    const QString m_hostGroupUnavailable;
};
} // namespace

void
pc98_118_ui::configure(QWidget *dialog, const QString &pnpAssigned, const QString &pnpOff, const QString &hostGroup)
{
    if (dialog != nullptr)
        new PC98_118ConfigDependencies(dialog, pnpAssigned, pnpOff, hostGroup);
}
