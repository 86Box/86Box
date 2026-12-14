#ifndef QT_DEFS_HPP
#define QT_DEFS_HPP

#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
#    define IMG_FLIPPED flipped(Qt::Vertical)
#else
#    define IMG_FLIPPED mirrored(false, true)
#endif

#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
#    define CHECK_STATE_CHANGED checkStateChanged
#else
#    define CHECK_STATE_CHANGED stateChanged
#endif

#ifdef RELEASE_BUILD
#    define EMU_ICON_PATH ":/settings/qt/icons/86Box-green.ico"
#elif defined ALPHA_BUILD
#    define EMU_ICON_PATH ":/settings/qt/icons/86Box-red.ico"
#elif defined BETA_BUILD
#    define EMU_ICON_PATH ":/settings/qt/icons/86Box-yellow.ico"
#else
#    define EMU_ICON_PATH ":/settings/qt/icons/86Box-gray.ico"
#endif

#define SETTINGS_CHANGED            1
#define SETTINGS_REQUIRE_HARD_RESET 2
#define SETTINGS_VIDEO_INPUT_CHANGED 4

#endif // QT_DEFS_HPP
