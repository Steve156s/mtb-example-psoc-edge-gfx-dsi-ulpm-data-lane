/*******************************************************************************
 * File Name:   headset_link_core.c
 *
 * Description: Platform-independent logic for headless headset pairing.
 *              See headset_link_core.h.
 ******************************************************************************/
#include "headset_link_core.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

/* EIR / AD types (Bluetooth Core Spec, Assigned Numbers) */
#define EIR_TYPE_SHORT_NAME     (0x08U)
#define EIR_TYPE_COMPLETE_NAME  (0x09U)

#define COD_MAJOR_MASK          (0x1FU)
#define COD_MAJOR_AUDIO_VIDEO   (0x04U)

static void copy_name(char *out, size_t out_len, const uint8_t *src, size_t n)
{
    size_t i;
    size_t k = 0U;

    for (i = 0U; (i < n) && (k + 1U < out_len); i++)
    {
        uint8_t ch = src[i];
        if (ch == 0U)
        {
            break;
        }
        /* keep UTF-8 bytes, replace control characters */
        out[k++] = (ch < 0x20U) ? '?' : (char)ch;
    }
    out[k] = '\0';
}

bool hl_eir_get_name(const uint8_t *eir, size_t eir_len, char *out, size_t out_len)
{
    size_t pos = 0U;
    bool   have_short = false;

    if ((out == NULL) || (out_len == 0U))
    {
        return false;
    }
    out[0] = '\0';
    if (eir == NULL)
    {
        return false;
    }

    while (pos < eir_len)
    {
        uint8_t len = eir[pos];
        uint8_t type;

        if (len == 0U)                      /* significant part ended      */
        {
            break;
        }
        if ((pos + 1U + len) > eir_len)     /* truncated structure         */
        {
            break;
        }
        type = eir[pos + 1U];

        if (type == EIR_TYPE_COMPLETE_NAME)
        {
            copy_name(out, out_len, &eir[pos + 2U], (size_t)len - 1U);
            return true;                    /* complete name wins          */
        }
        if ((type == EIR_TYPE_SHORT_NAME) && !have_short)
        {
            copy_name(out, out_len, &eir[pos + 2U], (size_t)len - 1U);
            have_short = true;              /* keep looking for complete   */
        }
        pos += 1U + (size_t)len;
    }
    return have_short;
}

bool hl_cod_is_audio(const uint8_t cod[3])
{
    if (cod == NULL)
    {
        return false;
    }
    return ((cod[1] & COD_MAJOR_MASK) == COD_MAJOR_AUDIO_VIDEO);
}

/* case-insensitive strstr on ASCII */
static bool contains_ci(const char *hay, const char *needle, size_t needle_len)
{
    size_t i;
    size_t j;
    size_t hay_len = strlen(hay);

    if (needle_len == 0U)
    {
        return false;
    }
    if (needle_len > hay_len)
    {
        return false;
    }
    for (i = 0U; i + needle_len <= hay_len; i++)
    {
        for (j = 0U; j < needle_len; j++)
        {
            if (tolower((unsigned char)hay[i + j]) != tolower((unsigned char)needle[j]))
            {
                break;
            }
        }
        if (j == needle_len)
        {
            return true;
        }
    }
    return false;
}

bool hl_name_matches(const char *name, const char *filter_csv)
{
    const char *p;

    if ((filter_csv == NULL) || (filter_csv[0] == '\0') ||
        ((filter_csv[0] == '*') && (filter_csv[1] == '\0')))
    {
        return true;
    }
    if ((name == NULL) || (name[0] == '\0'))
    {
        return false;
    }

    p = filter_csv;
    while (*p != '\0')
    {
        const char *start;
        const char *end;

        while ((*p == ',') || (*p == ' '))
        {
            p++;
        }
        start = p;
        while ((*p != ',') && (*p != '\0'))
        {
            p++;
        }
        end = p;
        while ((end > start) && (end[-1] == ' '))
        {
            end--;
        }
        if ((end > start) && contains_ci(name, start, (size_t)(end - start)))
        {
            return true;
        }
    }
    return false;
}

int hl_pick_best(const hl_candidate_t *c, size_t n, const char *filter_csv)
{
    size_t i;
    int    best = -1;
    bool   any_filter = !((filter_csv == NULL) || (filter_csv[0] == '\0') ||
                          ((filter_csv[0] == '*') && (filter_csv[1] == '\0')));

    if (c == NULL)
    {
        return -1;
    }
    for (i = 0U; i < n; i++)
    {
        bool ok;

        if (c[i].name[0] != '\0')
        {
            /* With a wildcard filter still require an audio device, so
             * phones / PCs nearby are never chosen automatically. */
            ok = hl_name_matches(c[i].name, filter_csv) &&
                 (any_filter || hl_cod_is_audio(c[i].cod));
        }
        else
        {
            ok = hl_cod_is_audio(c[i].cod) && !any_filter;
        }
        if (!ok)
        {
            continue;
        }
        if ((best < 0) || (c[i].rssi > c[(size_t)best].rssi))
        {
            best = (int)i;
        }
    }
    return best;
}

hl_btn_event_t hl_btn_classify(uint32_t press_ms)
{
    if (press_ms < HL_BTN_DEBOUNCE_MS)
    {
        return HL_BTN_NONE;
    }
    if (press_ms >= HL_BTN_VERY_LONG_MS)
    {
        return HL_BTN_VERY_LONG;
    }
    if (press_ms >= HL_BTN_LONG_MS)
    {
        return HL_BTN_LONG;
    }
    return HL_BTN_SHORT;
}

hl_led_pattern_t hl_led_pattern(hl_state_t st)
{
    static const hl_led_pattern_t table[HL_ST_COUNT] =
    {
        [HL_ST_BOOT]         = {   0U,    0U },   /* off                     */
        [HL_ST_IDLE]         = { 100U, 2900U },   /* short blip every 3 s    */
        [HL_ST_RECONNECTING] = { 500U,  500U },   /* 1 Hz                    */
        [HL_ST_SCANNING]     = { 100U,  100U },   /* fast 5 Hz = pairing     */
        [HL_ST_CONNECTING]   = { 250U,  250U },   /* 2 Hz                    */
        [HL_ST_CONNECTED]    = { 1U,      0U },   /* solid on                */
        [HL_ST_STREAMING]    = { 1900U, 100U },   /* on with short dip       */
        [HL_ST_ERROR]        = {  50U,   50U },   /* very fast flicker       */
    };

    if ((unsigned)st >= (unsigned)HL_ST_COUNT)
    {
        hl_led_pattern_t off = { 0U, 0U };
        return off;
    }
    return table[st];
}

uint32_t hl_reconnect_delay_ms(uint32_t attempt)
{
    uint32_t d;

    if (attempt >= HL_RECONNECT_MAX_TRIES)
    {
        return 0U;
    }
    if (attempt >= 5U)
    {
        return HL_RECONNECT_MAX_MS;
    }
    d = HL_RECONNECT_FIRST_MS << attempt;
    return (d > HL_RECONNECT_MAX_MS) ? HL_RECONNECT_MAX_MS : d;
}

static bool word_eq(const char *a, size_t alen, const char *lit)
{
    size_t i;
    size_t llen = strlen(lit);

    if (alen != llen)
    {
        return false;
    }
    for (i = 0U; i < alen; i++)
    {
        if (tolower((unsigned char)a[i]) != lit[i])
        {
            return false;
        }
    }
    return true;
}

hl_cmd_t hl_parse_cmd(const char *line)
{
    hl_cmd_t    cmd;
    const char *p = line;
    const char *w;
    size_t      wlen;

    memset(&cmd, 0, sizeof(cmd));
    cmd.id = HL_CMD_NONE;
    if (line == NULL)
    {
        return cmd;
    }

    while (isspace((unsigned char)*p))
    {
        p++;
    }
    if (*p == '\0')
    {
        return cmd;
    }

    w = p;
    while ((*p != '\0') && !isspace((unsigned char)*p))
    {
        p++;
    }
    wlen = (size_t)(p - w);
    while (isspace((unsigned char)*p))
    {
        p++;
    }

    if (word_eq(w, wlen, "help") || word_eq(w, wlen, "?") || word_eq(w, wlen, "h"))
    {
        cmd.id = HL_CMD_HELP;
    }
    else if (word_eq(w, wlen, "status") || word_eq(w, wlen, "st"))
    {
        cmd.id = HL_CMD_STATUS;
    }
    else if (word_eq(w, wlen, "scan"))
    {
        cmd.id = HL_CMD_SCAN;
    }
    else if (word_eq(w, wlen, "list") || word_eq(w, wlen, "ls"))
    {
        cmd.id = HL_CMD_LIST;
    }
    else if (word_eq(w, wlen, "auto"))
    {
        cmd.id = HL_CMD_AUTO;
    }
    else if (word_eq(w, wlen, "connect") || word_eq(w, wlen, "c"))
    {
        cmd.id = HL_CMD_CONNECT;
    }
    else if (word_eq(w, wlen, "disconnect") || word_eq(w, wlen, "dc"))
    {
        cmd.id = HL_CMD_DISCONNECT;
    }
    else if (word_eq(w, wlen, "forget"))
    {
        cmd.id = HL_CMD_FORGET;
    }
    else if (word_eq(w, wlen, "play") || word_eq(w, wlen, "pause") || word_eq(w, wlen, "p"))
    {
        cmd.id = HL_CMD_PLAY;
    }
    else if (word_eq(w, wlen, "pair"))
    {
        char *end = NULL;
        long  v   = strtol(p, &end, 10);

        if ((end != p) && (v >= 1L) && (v <= (long)HL_MAX_CANDIDATES))
        {
            cmd.id  = HL_CMD_PAIR;
            cmd.num = (int)v;
        }
        else
        {
            cmd.id = HL_CMD_INVALID;
        }
    }
    else if ((wlen == 1U) && (w[0] >= '1') && (w[0] <= (char)('0' + HL_MAX_CANDIDATES)))
    {
        /* bare digit = "pair <n>", like the original Infineon menu */
        cmd.id  = HL_CMD_PAIR;
        cmd.num = w[0] - '0';
    }
    else if (word_eq(w, wlen, "filter"))
    {
        size_t n = strlen(p);

        while ((n > 0U) && isspace((unsigned char)p[n - 1U]))
        {
            n--;
        }
        if ((n == 0U) || (n >= sizeof(cmd.str)))
        {
            cmd.id = HL_CMD_INVALID;
        }
        else
        {
            cmd.id = HL_CMD_FILTER;
            memcpy(cmd.str, p, n);
            cmd.str[n] = '\0';
        }
    }
    else
    {
        cmd.id = HL_CMD_INVALID;
    }
    return cmd;
}

const char *hl_state_name(hl_state_t st)
{
    static const char *const names[HL_ST_COUNT] =
    {
        "BOOT", "IDLE", "RECONNECTING", "SCANNING(PAIRING)",
        "CONNECTING", "CONNECTED", "STREAMING", "ERROR"
    };
    return ((unsigned)st < (unsigned)HL_ST_COUNT) ? names[st] : "?";
}
