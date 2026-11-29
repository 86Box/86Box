#ifndef EMU_PC98_LOG_H
#define EMU_PC98_LOG_H

#if defined(ENABLE_PC98_LOG) && ENABLE_PC98_LOG && !defined(RELEASE_BUILD)
#    define PC98_LOG_ENABLED 1
#    define pc98_log(...) pclog(__VA_ARGS__)
#else
#    define PC98_LOG_ENABLED 0
#    define pc98_log(...) ((void) 0)
#endif

#endif /* EMU_PC98_LOG_H */
