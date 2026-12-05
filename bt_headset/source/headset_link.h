/*******************************************************************************
 * File Name:   headset_link.h
 *
 * Description: Headless Bluetooth Classic headset manager for KIT_PSE84_AI
 *              (PSOC Edge E84 + on-board CYW55513), built on top of Infineon's
 *              mtb-example-psoc-edge-btstack-a2dp-source code example.
 *
 *              The kit has no display, so pairing is driven by:
 *                - SW1 (user button)  : short = play/pause,
 *                                       hold 3 s  = pairing mode,
 *                                       hold 10 s = forget headsets
 *                - USER LED (RGB blue via CYBSP_PWM_LED_CTRL) : state patterns
 *                - KitProg3 UART 115200 8N1 : text commands (type "help")
 *                - the headset's own voice prompts ("Connected")
 *
 *              Security: SSP with IO capability NoInputNoOutput (Just Works),
 *              link keys stored in kv-store (QSPI flash) by app_bt_bonding.c.
 *              The last connected headset is stored as kv-store key "hl_last"
 *              and is reconnected automatically at boot.
 *
 *              Threading: the hl_on_* hooks are called from BTSTACK callback
 *              context and only post to a queue; all BT API calls happen in
 *              the headset-link task.
 ******************************************************************************/
#ifndef HEADSET_LINK_H
#define HEADSET_LINK_H

#include <stdbool.h>
#include <stdint.h>

#include "wiced_bt_dev.h"
#include "headset_link_core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Set to 1 if the LED pattern looks inverted on your board revision. */
#ifndef HL_LED_INVERT
#define HL_LED_INVERT            (0)
#endif

/* Inquiry length per scan round in 1.28 s units (8 => ~10 s). */
#ifndef HL_INQUIRY_DURATION
#define HL_INQUIRY_DURATION      (8U)
#endif

/* Pairing mode gives up after this many scan rounds without a match. */
#ifndef HL_PAIRING_MAX_ROUNDS
#define HL_PAIRING_MAX_ROUNDS    (6U)      /* ~60 s */
#endif

/* Create the headset-link task. Call once from application_start() after
 * wiced_bt_stack_init(). */
void hl_init(void);

/* ---- hooks called from a2dp_source.c (BTSTACK context) ---------------- */
void hl_on_bt_enabled(void);
void hl_on_inquiry_result(const wiced_bt_dev_inquiry_scan_result_t *p_result,
                          const uint8_t *p_eir);
void hl_on_inquiry_complete(void);
void hl_on_a2dp_connected(const uint8_t bda[6]);
void hl_on_a2dp_connect_failed(const uint8_t bda[6]);
void hl_on_a2dp_disconnected(void);
void hl_on_pairing_complete(const uint8_t bda[6], bool success);

/* Current state (for other tasks, e.g. HUD or prompt-tone player). */
hl_state_t hl_get_state(void);

#ifdef __cplusplus
}
#endif

#endif /* HEADSET_LINK_H */
