/*
 * 86Box    Expansion slot assignments and Settings device controls.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once

#include "qt_expansion_controls.hpp"
#include "qt_expansion_layout.hpp"

class Settings;
class QVariant;
struct _device_;

namespace Expansion {
enum class Match { No,
                   BusOnly,
                   Verified };

Match           compatible(const Physical &card, const Physical &socket);
bool            extender(const QByteArray &id);
QString         adapterName(const QByteArray &id);
QString         cleanName(QString name);
QString         cardIcon(const CardBinding *binding);
const _device_ *selectedCard(Settings *settings, const CardBinding &binding, QString *title = nullptr);
int             emptyCardSelection(const QByteArray &binding);
bool            setCardSelection(Settings *settings, const QByteArray &id, const QVariant &value);
QVariant        cardSelection(Settings *settings, const QByteArray &id);
} // namespace Expansion
