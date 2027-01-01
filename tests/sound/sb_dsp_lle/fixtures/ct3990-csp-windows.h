/* SPDX-License-Identifier: BSD-3-Clause
 * Native CT3990 replay of original Windows driver memory probes.
 * See ct3990-csp-windows.json for provenance and scope.
 */
static const uint8_t windows_nt_before[4]     = { 0, 16, 0, 68 };
static const uint8_t windows_nt_complement[4] = { 255, 239, 255, 187 };
static const uint8_t windows_early_reads[3]   = { 0, 0, 0 };
