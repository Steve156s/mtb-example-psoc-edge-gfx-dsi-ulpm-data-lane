/*******************************************************************************
 * File Name:   headset_link.c
 *
 * Description: Headless Bluetooth Classic headset manager for KIT_PSE84_AI.
 *              See headset_link.h for the user interaction model.
 *
 *              Drop this file (with headset_link_core.c/.h) into
 *              proj_cm33_ns/source/ of the Infineon A2DP Source code example
 *              and apply ../patches/0001-headless-headset-link.patch.
 *
 * Status:      written against mtb-example-psoc-edge-btstack-a2dp-source
 *              (release 2.2.0); not yet built or run on hardware.
 ******************************************************************************/
#include "headset_link.h"

#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"

#include "cybsp.h"
#include "cy_pdl.h"
#include "mtb_kvstore.h"

#include "wiced_bt_dev.h"
#include "wiced_bt_stack.h"

#include "a2dp_source.h"
#include "board.h"
#include "app_bt_utils/app_bt_bonding.h"

/* -------------------------------------------------------------------------- */
/* Symbols provided by the Infineon code example (a2dp_source.c)              */
/* -------------------------------------------------------------------------- */
extern volatile bool button_status_flag;     /* toggles test-audio streaming */
extern volatile wiced_bool_t bStreamingActive; /* set by button / AVRCP play */
extern wiced_result_t a2dp_source_bt_inquiry(uint8_t enable);
extern wiced_result_t a2dp_source_bt_set_visibility(uint8_t discoverability,
                                                    uint8_t connectability);
extern void           a2dp_source_bt_set_pairability(uint8_t pairing_allowed);
extern wiced_result_t a2dp_source_command_connect(wiced_bt_device_address_t bd_addr,
                                                  uint32_t len);
extern wiced_result_t a2dp_source_command_disconnect(void);
extern void           reset_link_keys(void);

/* -------------------------------------------------------------------------- */
/* Local definitions                                                          */
/* -------------------------------------------------------------------------- */
#define HL_TASK_STACK_WORDS      (1024U)
#define HL_TASK_PRIORITY         (tskIDLE_PRIORITY + 2U)
#define HL_TICK_MS               (20U)
#define HL_QUEUE_LEN             (24U)
#define HL_LINE_MAX              (80U)
#define HL_CONNECT_TIMEOUT_MS    (20000U)
#define HL_ERROR_SHOW_MS         (3000U)
#define HL_KV_KEY_LAST           "hl_last"
#define HL_KV_KEY_FILTER         "hl_filter"

typedef enum
{
    EV_BT_ENABLED,
    EV_INQ_RESULT,
    EV_INQ_DONE,
    EV_CONNECTED,
    EV_CONNECT_FAILED,
    EV_DISCONNECTED,
    EV_PAIRED,
    EV_PAIR_FAILED
} hl_ev_id_t;

typedef struct
{
    hl_ev_id_t     id;
    hl_candidate_t cand;        /* EV_INQ_RESULT / bda for others */
} hl_ev_t;

typedef enum
{
    SCAN_NONE = 0,
    SCAN_LIST_ONLY,             /* "scan" command                 */
    SCAN_AUTO                   /* button long press / "auto"     */
} scan_mode_t;

/* -------------------------------------------------------------------------- */
/* State                                                                      */
/* -------------------------------------------------------------------------- */
static QueueHandle_t   s_q;
static volatile hl_state_t s_state = HL_ST_BOOT;
static hl_state_t      s_state_after_error = HL_ST_IDLE;
static TickType_t      s_state_since;

static hl_candidate_t  s_cand[HL_MAX_CANDIDATES];
static uint32_t        s_cand_n;
static scan_mode_t     s_scan_mode;
static uint32_t        s_scan_round;

static uint8_t         s_last_bda[6];
static bool            s_have_last;
static uint8_t         s_target_bda[6];

static bool            s_user_disconnect;  /* suppress auto-reconnect once */
static uint32_t        s_reconnect_attempt;
static TickType_t      s_reconnect_at;
static bool            s_reconnect_armed;

static char            s_filter[HL_FILTER_MAX] = HL_DEFAULT_NAME_FILTER;

static char            s_line[HL_LINE_MAX];
static uint32_t        s_line_len;

/* -------------------------------------------------------------------------- */
/* Helpers                                                                    */
/* -------------------------------------------------------------------------- */
static void print_bda(const uint8_t *b)
{
    printf("%02X:%02X:%02X:%02X:%02X:%02X", b[0], b[1], b[2], b[3], b[4], b[5]);
}

static void set_state(hl_state_t st)
{
    if (st != s_state)
    {
        printf("[HL] %s -> %s\r\n", hl_state_name(s_state), hl_state_name(st));
        s_state = st;
        s_state_since = xTaskGetTickCount();
    }
}

static void show_error(hl_state_t then)
{
    s_state_after_error = then;
    set_state(HL_ST_ERROR);
}

static void post(hl_ev_id_t id, const uint8_t *bda)
{
    hl_ev_t ev;

    memset(&ev, 0, sizeof(ev));
    ev.id = id;
    if (bda != NULL)
    {
        memcpy(ev.cand.bda, bda, 6U);
    }
    if (s_q != NULL)
    {
        (void)xQueueSend(s_q, &ev, 0U);
    }
}

static void kv_load(void)
{
    uint32_t size = sizeof(s_last_bda);

    s_have_last = (CY_RSLT_SUCCESS ==
                   mtb_kvstore_read(&kvstore_obj, HL_KV_KEY_LAST, s_last_bda, &size)) &&
                  (size == sizeof(s_last_bda));

    size = sizeof(s_filter) - 1U;
    if (CY_RSLT_SUCCESS ==
        mtb_kvstore_read(&kvstore_obj, HL_KV_KEY_FILTER, (uint8_t *)s_filter, &size))
    {
        s_filter[size] = '\0';
    }
}

static void kv_save_last(const uint8_t bda[6])
{
    memcpy(s_last_bda, bda, 6U);
    s_have_last = true;
    (void)mtb_kvstore_write(&kvstore_obj, HL_KV_KEY_LAST, s_last_bda, 6U);
}

static void led_apply(TickType_t now)
{
    hl_led_pattern_t p   = hl_led_pattern(s_state);
    bool             on;

    if (p.on_ms == 0U)
    {
        on = false;
    }
    else if (p.off_ms == 0U)
    {
        on = true;
    }
    else
    {
        uint32_t period = (uint32_t)p.on_ms + p.off_ms;
        uint32_t t      = (uint32_t)((now - s_state_since) * portTICK_PERIOD_MS) % period;
        on = (t < p.on_ms);
    }
#if HL_LED_INVERT
    on = !on;
#endif
    board_led_set_state(on ? LED_ON : LED_OFF);
}

/* -------------------------------------------------------------------------- */
/* Actions                                                                    */
/* -------------------------------------------------------------------------- */
static void start_scan(scan_mode_t mode)
{
    if ((s_state == HL_ST_CONNECTED) || (s_state == HL_ST_STREAMING))
    {
        printf("[HL] Already connected. Type 'disconnect' first.\r\n");
        return;
    }
    s_reconnect_armed = false;
    s_cand_n          = 0U;
    s_scan_mode       = mode;
    s_scan_round++;
    a2dp_source_bt_set_pairability(WICED_TRUE);
    if (WICED_BT_SUCCESS == a2dp_source_bt_inquiry(WICED_TRUE))
    {
        set_state(HL_ST_SCANNING);
        printf("[HL] Scanning ~%u s (round %lu). Put the headset in pairing mode:\r\n"
               "     OpenRun Pro 2: power OFF, then hold Volume+ until LED flashes red/blue.\r\n",
               (unsigned)((HL_INQUIRY_DURATION * 128U) / 100U), (unsigned long)s_scan_round);
    }
    else
    {
        printf("[HL] Inquiry start failed.\r\n");
        show_error(HL_ST_IDLE);
    }
}

static void connect_to(const uint8_t bda[6], const char *why)
{
    memcpy(s_target_bda, bda, 6U);
    printf("[HL] Connecting (%s) to ", why);
    print_bda(bda);
    printf(" ...\r\n");

    (void)a2dp_source_bt_set_visibility(WICED_FALSE, WICED_TRUE);
    if (WICED_BT_SUCCESS == a2dp_source_command_connect((uint8_t *)bda, 6U))
    {
        set_state(HL_ST_CONNECTING);
    }
    else
    {
        printf("[HL] Connect request rejected by stack.\r\n");
        show_error(HL_ST_IDLE);
    }
}

static void arm_reconnect(bool first)
{
    uint32_t delay;

    if (!s_have_last)
    {
        set_state(HL_ST_IDLE);
        return;
    }
    if (first)
    {
        s_reconnect_attempt = 0U;
    }
    delay = hl_reconnect_delay_ms(s_reconnect_attempt);
    if (delay == 0U)
    {
        printf("[HL] Gave up reconnecting. Staying connectable; power-cycle the headset\r\n"
               "     or press SW1 3 s to pair again.\r\n");
        s_reconnect_armed = false;
        set_state(HL_ST_IDLE);
        return;
    }
    s_reconnect_at    = xTaskGetTickCount() + pdMS_TO_TICKS(delay);
    s_reconnect_armed = true;
    set_state(HL_ST_RECONNECTING);
}

static void print_list(void)
{
    uint32_t i;

    if (s_cand_n == 0U)
    {
        printf("[HL] No devices. Type 'scan'.\r\n");
        return;
    }
    for (i = 0U; i < s_cand_n; i++)
    {
        const hl_candidate_t *c = &s_cand[i];
        printf("  %lu) ", (unsigned long)(i + 1U));
        print_bda(c->bda);
        printf("  RSSI %4d  %s  %s%s\r\n", c->rssi,
               hl_cod_is_audio(c->cod) ? "AUDIO" : "     ",
               (c->name[0] != '\0') ? c->name : "(no name)",
               hl_name_matches(c->name, s_filter) && (c->name[0] != '\0') ? "  <= match" : "");
    }
}

static void print_status(void)
{
    printf("[HL] state=%s  filter=\"%s\"  last=", hl_state_name(s_state), s_filter);
    if (s_have_last)
    {
        print_bda(s_last_bda);
    }
    else
    {
        printf("(none)");
    }
    printf("\r\n");
}

static void print_help(void)
{
    printf("\r\n---- E84 headset link (no-display pairing) ----\r\n"
           " SW1 short       play / pause test audio\r\n"
           " SW1 hold 3 s    pairing mode: scan + auto-connect best match\r\n"
           " SW1 hold 10 s   forget all headsets (then reboots)\r\n"
           " LED  blip/3 s = idle, 1 Hz = reconnecting, 5 Hz = pairing,\r\n"
           "      2 Hz = connecting, solid = connected, solid+dip = streaming\r\n"
           " UART commands:\r\n"
           "  auto            scan and auto-connect (same as SW1 3 s)\r\n"
           "  scan / list     scan only / show results\r\n"
           "  pair <n> | <n>  pair + connect entry n\r\n"
           "  connect         reconnect last headset\r\n"
           "  disconnect      drop the link\r\n"
           "  play            toggle test audio\r\n"
           "  filter <a,b>    name filter, now \"%s\" (\"*\" = any audio device)\r\n"
           "  forget          delete all bonds (reboots)\r\n"
           "  status | help\r\n"
           "-----------------------------------------------\r\n", s_filter);
}

static void do_forget(void)
{
    printf("[HL] Forgetting all headsets and rebooting...\r\n");
    reset_link_keys();          /* clears kv-store (bonds + hl_last)    */
    vTaskDelay(pdMS_TO_TICKS(200U));
    NVIC_SystemReset();
}

static void toggle_play(void)
{
    if ((s_state == HL_ST_CONNECTED) || (s_state == HL_ST_STREAMING))
    {
        button_status_flag = true;  /* audio thread toggles streaming */
    }
    else
    {
        printf("[HL] Not connected.\r\n");
    }
}

/* -------------------------------------------------------------------------- */
/* Event handling                                                             */
/* -------------------------------------------------------------------------- */
static void on_inquiry_done(void)
{
    int best;

    if (s_state != HL_ST_SCANNING)
    {
        return;
    }
    printf("[HL] Scan finished, %lu device(s):\r\n", (unsigned long)s_cand_n);
    print_list();

    if (s_scan_mode == SCAN_LIST_ONLY)
    {
        printf("[HL] Type 'pair <n>' to connect.\r\n");
        s_scan_mode = SCAN_NONE;
        set_state(HL_ST_IDLE);
        return;
    }

    best = hl_pick_best(s_cand, s_cand_n, s_filter);
    if (best >= 0)
    {
        printf("[HL] Auto-selected %d) %s\r\n", best + 1, s_cand[best].name);
        s_scan_mode = SCAN_NONE;
        connect_to(s_cand[best].bda, "pairing");
    }
    else if (s_scan_round < HL_PAIRING_MAX_ROUNDS)
    {
        printf("[HL] No headset matching \"%s\" yet, scanning again.\r\n", s_filter);
        start_scan(SCAN_AUTO);
    }
    else
    {
        printf("[HL] Pairing timed out. Use 'list' + 'pair <n>' or 'filter *'.\r\n");
        s_scan_mode = SCAN_NONE;
        show_error(s_have_last ? HL_ST_RECONNECTING : HL_ST_IDLE);
    }
}

static void handle_event(const hl_ev_t *ev)
{
    switch (ev->id)
    {
    case EV_BT_ENABLED:
        kv_load();
        print_help();
        print_status();
        (void)a2dp_source_bt_set_visibility(WICED_FALSE, WICED_TRUE);
        if (s_have_last)
        {
            /* try right away, then back off */
            connect_to(s_last_bda, "boot");
        }
        else
        {
            printf("[HL] No headset paired yet. Hold SW1 3 s (or type 'auto').\r\n");
            set_state(HL_ST_IDLE);
        }
        break;

    case EV_INQ_RESULT:
    {
        uint32_t i;
        for (i = 0U; i < s_cand_n; i++)
        {
            if (0 == memcmp(s_cand[i].bda, ev->cand.bda, 6U))
            {
                /* duplicate: keep the newest RSSI and any name we learn */
                s_cand[i].rssi = ev->cand.rssi;
                if ((s_cand[i].name[0] == '\0') && (ev->cand.name[0] != '\0'))
                {
                    memcpy(s_cand[i].name, ev->cand.name, sizeof(s_cand[i].name));
                }
                break;
            }
        }
        if ((i == s_cand_n) && (s_cand_n < HL_MAX_CANDIDATES))
        {
            s_cand[s_cand_n++] = ev->cand;
        }
        break;
    }

    case EV_INQ_DONE:
        on_inquiry_done();
        break;

    case EV_CONNECTED:
        s_reconnect_armed = false;
        s_scan_round      = 0U;
        kv_save_last(ev->cand.bda);
        printf("[HL] Headset connected: ");
        print_bda(ev->cand.bda);
        printf("  (press SW1 or type 'play' for test audio)\r\n");
        set_state(HL_ST_CONNECTED);
        break;

    case EV_CONNECT_FAILED:
        if (s_state != HL_ST_CONNECTING)
        {
            /* Late failure for an attempt we already gave up on (our own
             * connect timeout fired first): ignore, or the retry would be
             * counted twice and the backoff doubled. */
            break;
        }
        printf("[HL] Connect failed.\r\n");
        if (s_have_last && (0 == memcmp(ev->cand.bda, s_last_bda, 6U)))
        {
            s_reconnect_attempt++;
            arm_reconnect(false);
        }
        else
        {
            show_error(s_have_last ? HL_ST_RECONNECTING : HL_ST_IDLE);
        }
        break;

    case EV_DISCONNECTED:
        printf("[HL] Headset disconnected.\r\n");
        if (s_user_disconnect)
        {
            /* user asked for it ('disconnect' or SW1 3 s): no auto-reconnect */
            s_user_disconnect = false;
            if ((s_state == HL_ST_CONNECTED) || (s_state == HL_ST_STREAMING))
            {
                set_state(HL_ST_IDLE);
            }
        }
        else if ((s_state == HL_ST_CONNECTED) || (s_state == HL_ST_STREAMING))
        {
            /* link loss (out of range, headset off): page it again */
            arm_reconnect(true);
        }
        break;

    case EV_PAIRED:
        printf("[HL] Paired (link key saved): ");
        print_bda(ev->cand.bda);
        printf("\r\n");
        break;

    case EV_PAIR_FAILED:
        printf("[HL] Pairing failed. Is the headset still in pairing mode?\r\n");
        show_error(s_have_last ? HL_ST_RECONNECTING : HL_ST_IDLE);
        break;

    default:
        break;
    }
}

static void handle_cmd(const char *line)
{
    hl_cmd_t c = hl_parse_cmd(line);

    switch (c.id)
    {
    case HL_CMD_NONE:
        break;
    case HL_CMD_HELP:
        print_help();
        break;
    case HL_CMD_STATUS:
        print_status();
        break;
    case HL_CMD_SCAN:
        s_scan_round = 0U;
        start_scan(SCAN_LIST_ONLY);
        break;
    case HL_CMD_AUTO:
        s_scan_round = 0U;
        start_scan(SCAN_AUTO);
        break;
    case HL_CMD_LIST:
        print_list();
        break;
    case HL_CMD_PAIR:
        if ((uint32_t)c.num <= s_cand_n)
        {
            if (s_state == HL_ST_SCANNING)
            {
                (void)a2dp_source_bt_inquiry(WICED_FALSE);
            }
            s_scan_mode = SCAN_NONE;
            connect_to(s_cand[c.num - 1].bda, "manual");
        }
        else
        {
            printf("[HL] No entry %d. Type 'list'.\r\n", c.num);
        }
        break;
    case HL_CMD_CONNECT:
        if (s_have_last)
        {
            connect_to(s_last_bda, "manual");
        }
        else
        {
            printf("[HL] No headset remembered yet.\r\n");
        }
        break;
    case HL_CMD_DISCONNECT:
        s_reconnect_armed = false;
        s_user_disconnect = true;
        (void)a2dp_source_command_disconnect();
        break;
    case HL_CMD_FORGET:
        do_forget();
        break;
    case HL_CMD_PLAY:
        toggle_play();
        break;
    case HL_CMD_FILTER:
        strncpy(s_filter, c.str, sizeof(s_filter) - 1U);
        s_filter[sizeof(s_filter) - 1U] = '\0';
        (void)mtb_kvstore_write(&kvstore_obj, HL_KV_KEY_FILTER,
                                (const uint8_t *)s_filter, (uint32_t)strlen(s_filter));
        printf("[HL] Name filter = \"%s\" (saved)\r\n", s_filter);
        break;
    default:
        printf("[HL] Unknown command. Type 'help'.\r\n");
        break;
    }
}

/* Non-blocking read of the KitProg3 debug UART (retarget-io uses it for TX). */
static void poll_uart(void)
{
    uint32_t ch;

    while (CY_SCB_UART_RX_NO_DATA != (ch = Cy_SCB_UART_Get(CYBSP_DEBUG_UART_HW)))
    {
        if ((ch == '\r') || (ch == '\n'))
        {
            if (s_line_len > 0U)
            {
                printf("\r\n");
                s_line[s_line_len] = '\0';
                handle_cmd(s_line);
                s_line_len = 0U;
            }
        }
        else if ((ch == 0x08U) || (ch == 0x7FU))       /* backspace */
        {
            if (s_line_len > 0U)
            {
                s_line_len--;
                printf("\b \b");
            }
        }
        else if ((s_line_len < (HL_LINE_MAX - 1U)) && (ch >= 0x20U) && (ch < 0x7FU))
        {
            s_line[s_line_len++] = (char)ch;
            printf("%c", (char)ch);                       /* local echo */
        }
        (void)fflush(stdout);   /* stdout is line buffered: show echo now */
    }
}

static void poll_button(TickType_t now)
{
    static bool       was_down;
    static TickType_t down_at;
    static bool       long_hint;
    bool              down = (BUTTON_PRESSED == Cy_GPIO_Read(CYBSP_USER_BTN_PORT,
                                                             CYBSP_USER_BTN_PIN));

    if (down && !was_down)
    {
        down_at   = now;
        long_hint = false;
    }
    else if (down && was_down)
    {
        uint32_t held = (uint32_t)((now - down_at) * portTICK_PERIOD_MS);
        if (!long_hint && (held >= HL_BTN_LONG_MS))
        {
            long_hint = true;
            printf("[HL] Release now for pairing mode, keep holding to 10 s to forget all.\r\n");
        }
    }
    else if (!down && was_down)
    {
        uint32_t held = (uint32_t)((now - down_at) * portTICK_PERIOD_MS);
        switch (hl_btn_classify(held))
        {
        case HL_BTN_SHORT:
            toggle_play();
            break;
        case HL_BTN_LONG:
            if ((s_state == HL_ST_CONNECTED) || (s_state == HL_ST_STREAMING))
            {
                printf("[HL] Dropping current headset to pair a new one.\r\n");
                s_reconnect_armed = false;
                s_user_disconnect = true;
                (void)a2dp_source_command_disconnect();
                vTaskDelay(pdMS_TO_TICKS(500U));
                set_state(HL_ST_IDLE);
            }
            s_scan_round = 0U;
            start_scan(SCAN_AUTO);
            break;
        case HL_BTN_VERY_LONG:
            do_forget();
            break;
        default:
            break;
        }
    }
    was_down = down;
}

static void hl_task(void *arg)
{
    hl_ev_t ev;

    (void)arg;
    s_state_since = xTaskGetTickCount();

    for (;;)
    {
        TickType_t now;

        while (pdPASS == xQueueReceive(s_q, &ev, pdMS_TO_TICKS(HL_TICK_MS)))
        {
            handle_event(&ev);
        }

        now = xTaskGetTickCount();
        poll_uart();
        poll_button(now);

        if (s_reconnect_armed && ((int32_t)(now - s_reconnect_at) >= 0))
        {
            s_reconnect_armed = false;
            connect_to(s_last_bda, "auto-reconnect");
        }

        if ((s_state == HL_ST_CONNECTING) &&
            ((now - s_state_since) > pdMS_TO_TICKS(HL_CONNECT_TIMEOUT_MS)))
        {
            printf("[HL] Connect timeout.\r\n");
            hl_ev_t f;
            memset(&f, 0, sizeof(f));
            f.id = EV_CONNECT_FAILED;
            memcpy(f.cand.bda, s_target_bda, 6U);
            handle_event(&f);
        }

        if ((s_state == HL_ST_ERROR) &&
            ((now - s_state_since) > pdMS_TO_TICKS(HL_ERROR_SHOW_MS)))
        {
            if (s_state_after_error == HL_ST_RECONNECTING)
            {
                arm_reconnect(true);
            }
            else
            {
                set_state(s_state_after_error);
            }
        }

        /* mirror play/pause done by SW1, 'play' or the headset's own button */
        if ((s_state == HL_ST_CONNECTED) && bStreamingActive)
        {
            set_state(HL_ST_STREAMING);
        }
        else if ((s_state == HL_ST_STREAMING) && !bStreamingActive)
        {
            set_state(HL_ST_CONNECTED);
        }

        led_apply(now);
    }
}

/* -------------------------------------------------------------------------- */
/* Public API                                                                 */
/* -------------------------------------------------------------------------- */
void hl_init(void)
{
    if (s_q != NULL)
    {
        return;
    }
    s_q = xQueueCreate(HL_QUEUE_LEN, sizeof(hl_ev_t));
    if ((s_q == NULL) ||
        (pdPASS != xTaskCreate(hl_task, "hl", HL_TASK_STACK_WORDS, NULL,
                               HL_TASK_PRIORITY, NULL)))
    {
        printf("[HL] init failed\r\n");
    }
}

hl_state_t hl_get_state(void)
{
    return s_state;
}

void hl_on_bt_enabled(void)
{
    post(EV_BT_ENABLED, NULL);
}

void hl_on_inquiry_result(const wiced_bt_dev_inquiry_scan_result_t *p_result,
                          const uint8_t *p_eir)
{
    hl_ev_t ev;

    if ((p_result == NULL) || (s_q == NULL))
    {
        return;
    }
    memset(&ev, 0, sizeof(ev));
    ev.id = EV_INQ_RESULT;
    memcpy(ev.cand.bda, p_result->remote_bd_addr, 6U);
    memcpy(ev.cand.cod, p_result->dev_class, 3U);
    ev.cand.rssi = p_result->rssi;
    (void)hl_eir_get_name(p_eir, MAX_EIR_LEN, ev.cand.name, sizeof(ev.cand.name));
    (void)xQueueSend(s_q, &ev, 0U);
}

void hl_on_inquiry_complete(void)
{
    post(EV_INQ_DONE, NULL);
}

void hl_on_a2dp_connected(const uint8_t bda[6])
{
    post(EV_CONNECTED, bda);
}

void hl_on_a2dp_connect_failed(const uint8_t bda[6])
{
    post(EV_CONNECT_FAILED, bda);
}

void hl_on_a2dp_disconnected(void)
{
    post(EV_DISCONNECTED, NULL);
}

void hl_on_pairing_complete(const uint8_t bda[6], bool success)
{
    post(success ? EV_PAIRED : EV_PAIR_FAILED, bda);
}
