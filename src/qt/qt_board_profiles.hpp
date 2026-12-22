/*
 * 86Box    Mechanical profiles for the generic motherboard view.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once

#include <QPointF>
#include <QString>
#include <QVector>

namespace Expansion {
namespace Templates {

enum class Form {
    XT, AT, BabyAT, ATX, MicroATX, FlexATX, MiniITX, BTX, MicroBTX, PicoBTX, LPX, NLX, NanoBTX
};

// Component side, rear connectors at x = 0. Dimensions and hole centres in mm.
// Bays describe the chassis envelope. Only machine data supplies actual slots.
struct Profile {
    Form             form;
    QString          name;
    double           depth;
    double           width;
    int              bays;
    bool             riser;
    bool             mirrored;
    QVector<QPointF> holes;
};

inline Profile
profile(Form form)
{
    switch (form) {
        case Form::XT:
            return { form, QStringLiteral("XT"), 304.8, 215.9, 8, false, false, {} };
        case Form::AT:
            // IBM 5170 Technical Reference, type 1 planar.
            return { form, QStringLiteral("AT"), 350.52, 304.8, 8, false, false, {} };
        case Form::BabyAT:
            // Mueller, Upgrading and Repairing PCs, 6th ed., Fig. 4.1.
            return { form, QStringLiteral("Baby AT"), 331.216, 217.678, 8, false, false,
                     { { 10.16, 5.588 }, { 152.4, 5.588 }, { 10.16, 76.708 }, { 165.1, 76.708 },
                       { 322.58, 76.708 }, { 10.16, 122.428 }, { 10.16, 201.168 },
                       { 165.1, 201.168 }, { 322.58, 206.248 } } };
        case Form::LPX:
            // Intel CU430HX TPS, Fig. 2, full-size LPX.
            return { form, QStringLiteral("LPX"), 330.2, 228.6, 8, true, false,
                     { { 41.402, 219.71 }, { 41.402, 39.37 },
                       { 181.102, 219.71 }, { 181.102, 39.37 }, { 181.102, 7.62 },
                       { 320.802, 219.71 }, { 320.802, 129.54 }, { 320.802, 38.10 },
                       { 324.612, 5.08 } } };
        case Form::NLX:
            // Intel BL440ZX TPS, Fig. 4, 10 x 8.25 inch NLX variant.
            return { form, QStringLiteral("NLX"), 254, 209.55, 8, true, false,
                     { { 90.805, 11.43 }, { 90.805, 97.79 }, { 248.92, 11.43 }, { 248.92, 97.79 } } };

        case Form::BTX:
        case Form::MicroBTX:
        case Form::NanoBTX:
        case Form::PicoBTX: {
            // Intel BTX, Fig. 2. Hole A is the datum, 5.08 mm from the I/O end.
            Profile p { form, {}, 266.70, 0, 0, false, true, {} };
            if (form == Form::BTX) {
                p.name  = QStringLiteral("BTX");
                p.width = 325.12;
                p.bays  = 7;
            } else if (form == Form::MicroBTX) {
                p.name  = QStringLiteral("microBTX");
                p.width = 264.16;
                p.bays  = 4;
            } else if (form == Form::NanoBTX) {
                p.name  = QStringLiteral("nanoBTX");
                p.width = 223.52;
                p.bays  = 2;
            } else {
                p.name  = QStringLiteral("picoBTX");
                p.width = 203.20;
                p.bays  = 1;
            }
            const auto row = [&p](double offset, bool middle) {
                const double y = p.width - 5.08 - offset;
                p.holes.append(QPointF(6.35, y));
                if (middle)
                    p.holes.append(QPointF(130.35, y));
                p.holes.append(QPointF(260.35, y));
            };
            row(0, false);
            row(191.77, false);
            if (p.bays >= 4)
                row(232.41, true);
            if (p.bays == 7)
                row(293.37, true);
            return p;
        }

        // Intel ATX 2.2 and microATX 1.2, Figs. 2-3, FlexATX 1.0, Fig. 2.
        // Hole B is omitted on full-size ATX. Mini-ITX uses C, F, H and J.
        case Form::ATX:
            return { form, QStringLiteral("ATX"), 243.84, 304.80, 7, false, false,
                     { { 33.02, 6.35 }, { 165.10, 6.35 }, { 237.49, 6.35 },
                       { 10.16, 163.83 }, { 165.10, 163.83 }, { 237.49, 163.83 },
                       { 10.16, 288.29 }, { 165.10, 288.29 }, { 237.49, 288.29 } } };
        case Form::MicroATX:
            return { form, QStringLiteral("microATX"), 243.84, 243.84, 4, false, false,
                     { { 33.02, 6.35 }, { 165.10, 6.35 }, { 237.49, 6.35 },
                       { 10.16, 163.83 }, { 165.10, 163.83 }, { 237.49, 163.83 },
                       { 10.16, 209.55 }, { 165.10, 209.55 }, { 165.10, 229.87 } } };
        case Form::FlexATX:
            return { form, QStringLiteral("FlexATX"), 190.50, 228.60, 3, false, false,
                     { { 33.02, 6.35 }, { 165.10, 6.35 }, { 10.16, 163.83 },
                       { 165.10, 163.83 }, { 10.16, 209.55 }, { 165.10, 209.55 } } };
        case Form::MiniITX:
            return { form, QStringLiteral("Mini-ITX"), 170, 170, 1, false, false,
                     { { 33.02, 6.35 }, { 165.10, 6.35 }, { 10.16, 163.83 }, { 165.10, 163.83 } } };
    }
    return profile(Form::ATX);
}

// machine.h supplies the machine family. These hints never modify the guest.
inline Profile
selectProfile(QString id, QString displayName, int type, int pci, bool agp, bool ps2,
              bool vlb, bool mca, bool eisa, bool isa16)
{
    id = id.toLower();

    // Explicit chassis designations win over chipset-era estimates. Test the
    // longer names first so e.g. microATX cannot be mistaken for ATX.
    QString name = displayName.toLower();
    name.replace(QStringLiteral("mini itx"), QStringLiteral("miniitx"));
    name.replace(QStringLiteral("baby at"), QStringLiteral("babyat"));
    name.replace(QStringLiteral("full at"), QStringLiteral("fullat"));
    name.remove(QLatin1Char('-'));
    static constexpr struct {
        const char *label;
        Form        form;
    } labels[] = {
        { "microatx", Form::MicroATX }, { "matx", Form::MicroATX },
        { "flexatx", Form::FlexATX }, { "miniitx", Form::MiniITX },
        { "microbtx", Form::MicroBTX }, { "picobtx", Form::PicoBTX },
        { "nanobtx", Form::NanoBTX }, { "btx", Form::BTX },
        { "babyat", Form::BabyAT }, { "fullat", Form::AT },
        { "lpx", Form::LPX }, { "nlx", Form::NLX }, { "atx", Form::ATX }
    };
    for (const auto &label : labels)
        if (name.contains(QLatin1String(label.label)))
            return profile(label.form);

    // Known exceptions, including OEM riser systems and late Baby AT boards.
    static constexpr struct {
        const char *id;
        Form        form;
    } overrides[] = {
        { "ibmat", Form::AT }, { "ibmatami", Form::AT },
        { "ibmatpx", Form::AT }, { "ibmatquadtel", Form::AT },
        { "cu430hx", Form::LPX }, { "ap440fx", Form::LPX },
        { "morrison32", Form::LPX }, { "tomahawk", Form::LPX },
        { "optiplexgxl", Form::LPX }, { "optiplexgn", Form::LPX },
        { "optiplexgxa", Form::LPX }, { "optiplexgx1", Form::LPX },
        { "optiplexe1", Form::LPX }, { "acerm21a", Form::LPX },
        { "thor", Form::ATX }, { "an430tx", Form::ATX }, { "tc430hx", Form::ATX },
        { "aurora", Form::ATX }, { "vs440fx", Form::ATX },
        { "al440lx", Form::ATX }, { "se440bx2", Form::ATX },
        { "rc440bx", Form::MicroATX }, { "bl440zx", Form::NLX },
        { "p6i440e2", Form::MicroATX }, { "m5ata", Form::BabyAT },
        { "ficva503a", Form::BabyAT }, { "ficva503p", Form::BabyAT },
        { "tx97", Form::BabyAT }, { "p55t2p4", Form::BabyAT }, { "p55tvp4", Form::BabyAT }, { "5aa", Form::BabyAT },
        { "m747", Form::BabyAT }, { "m748mr", Form::BabyAT }
    };
    for (const auto &entry : overrides)
        if (id == QLatin1String(entry.id))
            return profile(entry.form);

    if (id == QLatin1String("ibmpc") || id == QLatin1String("ibmpc82"))
        return { Form::XT, QStringLiteral("PC"), 279.4, 215.9, 5, false, false, {} };
    if (mca || eisa)
        return profile(Form::AT);
    if (vlb)
        return profile(Form::BabyAT);
    if (type == MACHINE_TYPE_8088 || type == MACHINE_TYPE_8086 || type == MACHINE_TYPE_186)
        return profile(Form::XT);
    if (type >= MACHINE_TYPE_286 && type <= MACHINE_TYPE_SOCKET7_3V)
        return profile(Form::BabyAT);
    if (type == MACHINE_TYPE_SOCKET7 || type == MACHINE_TYPE_SOCKETS7)
        return profile(ps2 ? Form::ATX : Form::BabyAT);

    // Reserve room for an ISA-only position when estimating a later board.
    // A small number of populated PCI entries alone cannot establish Mini-ITX.
    if (type >= MACHINE_TYPE_SLOT1 && type <= MACHINE_TYPE_SOCKET370 &&
        type != MACHINE_TYPE_SLOT2 && type != MACHINE_TYPE_SLOT1_2 &&
        pci > 0 && pci + int(agp) + int(isa16) <= 4)
        return profile(Form::MicroATX);
    return profile(Form::ATX);
}

} // namespace Templates
} // namespace Expansion
