/*
 * VARCem   Virtual ARchaeological Computer EMulator.
 *          An emulator of (mostly) x86-based PC systems and devices,
 *          using the ISA,EISA,VLB,MCA  and PCI system buses, roughly
 *          spanning the era between 1981 and 1995.
 *
 *          Definitions for the ISAMEM cards.
 *
 * Authors: Fred N. van Kempen, <decwiz@yahoo.com>
 *
 *          Copyright 2018 Fred N. van Kempen.
 *
 *          Redistribution and  use  in source  and binary forms, with
 *          or  without modification, are permitted  provided that the
 *          following conditions are met:
 *
 *          1. Redistributions of  source  code must retain the entire
 *             above notice, this list of conditions and the following
 *             disclaimer.
 *
 *          2. Redistributions in binary form must reproduce the above
 *             copyright  notice,  this list  of  conditions  and  the
 *             following disclaimer in  the documentation and/or other
 *             materials provided with the distribution.
 *
 *          3. Neither the  name of the copyright holder nor the names
 *             of  its  contributors may be used to endorse or promote
 *             products  derived from  this  software without specific
 *             prior written permission.
 *
 * THIS SOFTWARE  IS  PROVIDED BY THE  COPYRIGHT  HOLDERS AND CONTRIBUTORS
 * "AS IS" AND  ANY EXPRESS  OR  IMPLIED  WARRANTIES,  INCLUDING, BUT  NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A
 * PARTICULAR PURPOSE  ARE  DISCLAIMED. IN  NO  EVENT  SHALL THE COPYRIGHT
 * HOLDER OR  CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL,  EXEMPLARY,  OR  CONSEQUENTIAL  DAMAGES  (INCLUDING,  BUT  NOT
 * LIMITED TO, PROCUREMENT OF SUBSTITUTE  GOODS OR SERVICES;  LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED  AND ON  ANY
 * THEORY OF  LIABILITY, WHETHER IN  CONTRACT, STRICT  LIABILITY, OR  TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING  IN ANY  WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */
#ifndef EMU_ISAMEM_H
#define EMU_ISAMEM_H

#define ISAMEM_MAX 4 /* max #cards in system */

#ifdef __cplusplus
extern "C" {
#endif

/* Functions. */
extern void isamem_reset(void);

extern const char     *isamem_get_name(int t);
extern const char     *isamem_get_internal_name(int t);
extern int             isamem_get_from_internal_name(const char *str);
extern const device_t *isamem_get_device(int t);
extern int             isamem_has_config(int board);

#ifdef EMU_DEVICE_H
extern const device_t ec1834_mem_device;
extern const device_t ibm_xma_isa_2mb_device;

/* Intel Above Board family, isamem_iab.c */
extern const device_t iab_pc_device;
extern const device_t iab_pspc_device;
extern const device_t iab_at_device;
extern const device_t iab_psat_device;
extern const device_t iab_286_device;
extern const device_t iab_plus_device;
extern const device_t iab_plus8_device;
extern const device_t iab_mmc_device;

/* Everex EV-158A and EV-178, isamem_everex.c */
extern const device_t ev158a_device;
extern const device_t ev178_device;

/* AST SixPak 286 (isamem_sixpak286.c) */
extern const device_t sixpak286_device;
#endif

#ifdef __cplusplus
}
#endif

#endif /*EMU_ISAMEM_H*/
