/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QT_NETWORKLINK_HPP
#define QT_NETWORKLINK_HPP

/* How a network card is connected, as chosen in the settings, saved or not. */
struct NetworkLink {
    int  type    = 0;     /* NET_TYPE_* */
    int  intf    = 0;     /* PCap: an index of network_devs, 0 for none */
    bool netboot = false; /* SLiRP: it has a TFTP folder or a boot file */
};

#endif
