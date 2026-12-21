#include <QApplication>
#include <QImage>
#include <QImageReader>
#include <QPainter>
#include <QSize>
#include <QStyleOption>
#include <QVector>
#include "qt_iconindicators.hpp"

QIcon
getIndicatorIcon(IconIndicator indicator)
{
    switch (indicator) {
        case Play:
            return QIcon(":/menuicons/qt/icons/run.ico");
        case Pause:
            return QIcon(":/menuicons/qt/icons/pause.ico");
        case Active:
            return QIcon(":/settings/qt/icons/active.ico");
        case WriteActive:
            return QIcon(":/settings/qt/icons/write_active.ico");
        case Record:
            return QIcon(":/settings/qt/icons/record.ico");
        case Disabled:
            return QIcon(":/settings/qt/icons/disabled.ico");
        case WriteProtected:
            return QIcon(":/settings/qt/icons/write_protected.ico");
        case New:
            return QIcon(":/settings/qt/icons/new.ico");
        case Browse:
            return QIcon(":/settings/qt/icons/browse.ico");
        case Eject:
            return QIcon(":/settings/qt/icons/eject.ico");
        case Export:
            return QIcon(":/settings/qt/icons/export.ico");
        default:
            return QIcon();
    }
}

QPixmap
getIconWithIndicator(const QIcon &icon, const QSize &size, QIcon::Mode iconMode, IconIndicator indicator)
{
    QPixmap iconPixmap;
    if (iconMode == QIcon::Disabled) {
        // Qt 5 sets the device pixel ratio after generating the disabled icon.
        // Give the style the final ratio before it applies the checkerboard.
        QStyleOption option;
        iconPixmap = QApplication::style()->generatedIconPixmap(iconMode, icon.pixmap(size), &option);
    } else
        iconPixmap = icon.pixmap(size, iconMode);

    if (indicator == None)
        return iconPixmap;

    auto painter         = QPainter(&iconPixmap);
    auto indicatorPixmap = getIndicatorIcon((indicator == ReadWriteActive || indicator == WriteProtectedActive
                                            || indicator == PlayActive || indicator == PauseActive) ? Active :
                                            (indicator == RecordWriteActive) ? Record : indicator)
                                            .pixmap((indicator == Play || indicator == Pause || indicator == Record || indicator == RecordWriteActive) ? size / 2. : size);

    if (indicator == WriteProtectedBrowse)
        indicatorPixmap = getIndicatorIcon(WriteProtected).pixmap(size);

    if (indicator == Record || indicator == RecordWriteActive)
        painter.drawPixmap(size.width() / 2, size.height() / 2, indicatorPixmap);
    else
        painter.drawPixmap(0, (indicator == Play || indicator == Pause) ? (size.height() / 2) : 0, indicatorPixmap);
    if (indicator == PlayActive || indicator == PauseActive) {
        auto playPauseIndicatorPixmap = getIndicatorIcon(indicator == PlayActive ? Play : Pause).pixmap(size / 2.);
        painter.drawPixmap(0, size.height() / 2, playPauseIndicatorPixmap);
    } else if ((indicator == ReadWriteActive) || (indicator == WriteProtectedActive) || (indicator == RecordWriteActive)) {
        auto writeIndicatorPixmap = getIndicatorIcon(indicator == WriteProtectedActive ? WriteProtected : WriteActive).pixmap(size);
        painter.drawPixmap(0, 0, writeIndicatorPixmap);
    } else if (indicator == WriteProtectedBrowse) {
        auto browseIndicatorPixmap = getIndicatorIcon(Browse).pixmap(size);
        painter.drawPixmap(0, 0, browseIndicatorPixmap);
    }
    painter.end();

    return iconPixmap;
}

static QString
iconPath(const QString &name)
{
    return QStringLiteral(":/settings/qt/icons/%1.ico").arg(name);
}

/* Every size in the icon file. QIcon::pixmap() would scale them for the display. */
static QVector<QImage>
loadSizes(const QString &name)
{
    QVector<QImage> images;
    QImageReader    reader(iconPath(name));
    const int       count = reader.imageCount();

    for (int i = 0; i < count; i++) {
        if (reader.jumpToImage(i))
            images.append(reader.read());
    }

    return images;
}

QIcon
getMediaIcon(const QString &medium, MediaIcon icon)
{
    QString overlayName;

    switch (icon) {
        case MediaIcon::Drive:
            return QIcon(iconPath(medium));
        case MediaIcon::Image:
            overlayName = QStringLiteral("overlay_image");
            break;
        case MediaIcon::Folder:
            overlayName = QStringLiteral("overlay_folder");
            break;
        case MediaIcon::Playlist:
            overlayName = QStringLiteral("overlay_playlist");
            break;
        case MediaIcon::Unmute:
            overlayName = QStringLiteral("overlay_unmute");
            break;
        case MediaIcon::Host:
            break;
    }

    const auto bases    = loadSizes(medium + QStringLiteral("_small"));
    const auto overlays = overlayName.isEmpty() ? QVector<QImage>() : loadSizes(overlayName);
    QIcon      result;

    for (const QImage &base : bases) {
        QImage overlay;
        for (const QImage &candidate : overlays) {
            if (candidate.size() == base.size())
                overlay = candidate;
        }
        /* Leave out a size the overlay does not come in. */
        if (!overlayName.isEmpty() && overlay.isNull())
            continue;

        /* The small icon fills the top left three quarters of its canvas. */
        const int shift = base.width() / 4;
        QImage    image(base.size(), QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);

        QPainter painter(&image);
        painter.drawImage(0, (icon == MediaIcon::Unmute) ? shift : 0, base);
        if (icon == MediaIcon::Host)
            painter.drawImage(shift, shift, base);
        if (!overlay.isNull())
            painter.drawImage(0, 0, overlay);
        painter.end();

        result.addPixmap(QPixmap::fromImage(image));
    }

    return result;
}
