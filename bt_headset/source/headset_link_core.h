/*******************************************************************************
 * File Name:   headset_link_core.h
 *
 * Description: Platform-independent logic for headless Bluetooth Classic
 *              headset pairing on KIT_PSE84_AI (no display):
 *                - EIR name parsing and Class-of-Device check
 *                - headset candidate selection (name filter + RSSI)
 *                - button press classification (short / long / very long)
 *                - LED blink patterns per link state
 *                - UART command-line parsing
 *                - reconnect back-off
 *
 *              No ModusToolbox / BTSTACK headers are used here so the file
 *              can be unit-tested on a PC (see ../tests).
 ******************************************************************************/
#ifndef HEADSET_LINK_CORE_H
#define HEADSET_LINK_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* -------------------------------------------------------------------------- */
/* Tunables                                                                   */
/* -------------------------------------------------------------------------- */
#define HL_NAME_MAX              (32U)   /* incl. terminating NUL            */
#define HL_FILTER_MAX            (64U)   /* comma separated, incl. NUL       */
#define HL_MAX_CANDIDATES        (9U)

/* Default name filter: SHOKZ ("OpenRun Pro 2 by Shokz") and E-books SS67, which
 * advertises as "E-EPA273" (confirmed by Ming Yi 2026-12-06).
 * "ss67" / "e-books" are kept as fallbacks;
 * confirm with the UART "scan" command and adjust with "filter". */
#define HL_DEFAULT_NAME_FILTER   "openrun,shokz,e-epa273,ss67,e-books"

/* Button timing (ms). The AI Kit has only one user button (SW1). */
#define HL_BTN_DEBOUNCE_MS       (40U)
#define HL_BTN_LONG_MS           (3000U)   /* >= 3 s  : enter pairing mode   */
#define HL_BTN_VERY_LONG_MS      (10000U)  /* >= 10 s : forget all headsets  */

/* Reconnect back-off */
#define HL_RECONNECT_FIRST_MS    (2000U)
#define HL_RECONNECT_MAX_MS      (30000U)
#define HL_RECONNECT_MAX_TRIES   (10U)

/* -------------------------------------------------------------------------- */
/* Types                                                                      */
/* -------------------------------------------------------------------------- */
typedef enum
{
    HL_ST_BOOT = 0,       /* BT stack not ready yet                          */
    HL_ST_IDLE,           /* no headset, page-scan only (headset may call in)*/
    HL_ST_RECONNECTING,   /* paging the last bonded headset                  */
    HL_ST_SCANNING,       /* inquiry running (pairing mode)                  */
    HL_ST_CONNECTING,     /* A2DP connect / SSP Just Works in progress       */
    HL_ST_CONNECTED,      /* A2DP signalling up, not streaming               */
    HL_ST_STREAMING,      /* SBC audio flowing                               */
    HL_ST_ERROR,          /* transient, shown for a few seconds              */
    HL_ST_COUNT
} hl_state_t;

typedef enum
{
    HL_BTN_NONE = 0,
    HL_BTN_SHORT,         /* < 3 s   : play / pause test audio               */
    HL_BTN_LONG,          /* 3–10 s  : pairing mode (scan + auto connect)    */
    HL_BTN_VERY_LONG      /* >= 10 s : forget all bonded headsets            */
} hl_btn_event_t;

typedef struct
{
    uint16_t on_ms;       /* 0  => LED off                                   */
    uint16_t off_ms;      /* 0  => LED solid on (if on_ms > 0)               */
} hl_led_pattern_t;

typedef struct
{
    uint8_t bda[6];
    uint8_t cod[3];       /* Class of Device, as delivered by BTSTACK        */
    int8_t  rssi;
    char    name[HL_NAME_MAX];
} hl_candidate_t;

typedef enum
{
    HL_CMD_NONE = 0,      /* empty line                                      */
    HL_CMD_HELP,          /* help | ?                                        */
    HL_CMD_STATUS,        /* status                                          */
    HL_CMD_SCAN,          /* scan            : inquiry, list only            */
    HL_CMD_LIST,          /* list                                            */
    HL_CMD_PAIR,          /* pair <n>        : pair/connect entry n (1-based)*/
    HL_CMD_AUTO,          /* auto            : scan + auto-pick best match   */
    HL_CMD_CONNECT,       /* connect         : reconnect last headset        */
    HL_CMD_DISCONNECT,    /* disconnect                                      */
    HL_CMD_FORGET,        /* forget          : delete all bonds              */
    HL_CMD_PLAY,          /* play | pause    : toggle test audio             */
    HL_CMD_FILTER,        /* filter <a,b,..> : set name filter ("*" = any)   */
    HL_CMD_INVALID
} hl_cmd_id_t;

typedef struct
{
    hl_cmd_id_t id;
    int         num;                    /* for HL_CMD_PAIR                    */
    char        str[HL_FILTER_MAX];     /* for HL_CMD_FILTER                  */
} hl_cmd_t;

/* -------------------------------------------------------------------------- */
/* API                                                                        */
/* -------------------------------------------------------------------------- */

/* Extract the (complete or shortened) local name from raw EIR data.
 * Returns true when a name was found. 'out' is always NUL terminated. */
bool hl_eir_get_name(const uint8_t *eir, size_t eir_len, char *out, size_t out_len);

/* True if Major Device Class is Audio/Video (0x04). The major class sits in
 * the middle byte (cod[1] & 0x1F) in both HCI little-endian and BTM
 * big-endian DEV_CLASS order, so either layout works. */
bool hl_cod_is_audio(const uint8_t cod[3]);

/* Case-insensitive match of 'name' against a comma separated list of
 * substrings. "*" or an empty filter matches everything. */
bool hl_name_matches(const char *name, const char *filter_csv);

/* Pick the best headset among 'n' candidates:
 *  - name must match the filter; if the name is empty (EIR missing), an
 *    Audio/Video Class-of-Device is accepted instead
 *  - among matches, strongest RSSI wins
 * Returns index, or -1 when nothing suitable was found. */
int hl_pick_best(const hl_candidate_t *c, size_t n, const char *filter_csv);

/* Classify a completed button press by its duration. */
hl_btn_event_t hl_btn_classify(uint32_t press_ms);

/* LED pattern for a given link state. */
hl_led_pattern_t hl_led_pattern(hl_state_t st);

/* Exponential back-off: 2 s, 4 s, 8 s, 16 s, 30 s, 30 s ...
 * Returns 0 when 'attempt' >= HL_RECONNECT_MAX_TRIES (give up). */
uint32_t hl_reconnect_delay_ms(uint32_t attempt);

/* Parse one command line (without CR/LF). */
hl_cmd_t hl_parse_cmd(const char *line);

/* Human readable state name for logs. */
const char *hl_state_name(hl_state_t st);

#ifdef __cplusplus
}
#endif

#endif /* HEADSET_LINK_CORE_H */
