/*
 * 86Box    Expansion card selection and preview.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef QT_EXPANSION_PICKER_HPP
#define QT_EXPANSION_PICKER_HPP

#include <QCoreApplication>
#include <QDialog>
#include <QIcon>
#include <QVariant>
#include <QVector>

class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QTreeWidget;
class SettingsDisplay;
struct _device_;

namespace Expansion {
namespace CardArt {
    class Library;
    class Preview;
    struct Model;
}

QIcon          settingsIcon(const QString &name);
CardArt::Model configuredCard(const CardArt::Library &library, const QString &id,
                              const QByteArray &binding, const _device_ *device, const SettingsDisplay *display);

struct CardCategory {
    QString id, title, icon;
};

struct CardChoice {
    QByteArray      binding;
    CardCategory    category;
    QString         id, title, bus;
    QString         manufacturer, chipset;
    int             year = 0;
    QVariant        value;
    bool            installed = false;
    QString         replacesPrimary;
    const _device_ *device           = nullptr;
    bool            replacesInternal = false;
};

class CardPicker final : public QDialog {
    Q_DECLARE_TR_FUNCTIONS(SettingsExpansion)

public:
    CardPicker(QWidget *parent, const QVector<CardChoice> &cards, const QString &slot,
               const QString &current, const SettingsDisplay *display);

    enum { NoCard     = -1,
           RemoveCard = -2 };
    int choice = NoCard;

private:
    bool matchesCategory(const CardChoice &card) const;
    void populateVendors();
    void updatePreview();
    void refill();

    const QVector<CardChoice> choices;
    const SettingsDisplay    *display;
    const bool                replacing;
    QString                   graphics;
    QListWidget              *categories;
    QComboBox                *role;
    QComboBox                *vendorFilter;
    QLineEdit                *search;
    QTreeWidget              *list;
    CardArt::Preview         *thumbnail;
    QLabel                   *placeholder;
    QLabel                   *empty;
    QPushButton              *apply;
};

} // namespace Expansion

#endif
