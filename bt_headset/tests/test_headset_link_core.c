/* Host unit test for headset_link_core.c :  make -C bt_headset/tests */
#include "headset_link_core.h"
#include <stdio.h>
#include <string.h>

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static void eir_put(uint8_t *b, size_t *pos, uint8_t type, const char *s)
{
    size_t n = strlen(s);
    b[(*pos)++] = (uint8_t)(n + 1U);
    b[(*pos)++] = type;
    memcpy(&b[*pos], s, n);
    *pos += n;
}

static void test_eir(void)
{
    uint8_t eir[240] = {0};
    size_t  pos = 0;
    char    name[HL_NAME_MAX];

    /* flags + 16-bit UUIDs + complete name, like a typical headset EIR */
    eir[pos++] = 3; eir[pos++] = 0x03; eir[pos++] = 0x0B; eir[pos++] = 0x11; /* A2DP sink UUID */
    eir_put(eir, &pos, 0x09, "OpenRun Pro 2 by Shokz");
    CHECK(hl_eir_get_name(eir, sizeof(eir), name, sizeof(name)));
    CHECK(strcmp(name, "OpenRun Pro 2 by Shokz") == 0);

    /* shortened name only */
    memset(eir, 0, sizeof(eir)); pos = 0;
    eir_put(eir, &pos, 0x08, "OpenRun");
    CHECK(hl_eir_get_name(eir, sizeof(eir), name, sizeof(name)));
    CHECK(strcmp(name, "OpenRun") == 0);

    /* short first, complete later -> complete wins */
    memset(eir, 0, sizeof(eir)); pos = 0;
    eir_put(eir, &pos, 0x08, "OR");
    eir_put(eir, &pos, 0x09, "OpenRun Pro 2 by Shokz");
    CHECK(hl_eir_get_name(eir, sizeof(eir), name, sizeof(name)));
    CHECK(strcmp(name, "OpenRun Pro 2 by Shokz") == 0);

    /* truncation to buffer */
    char small[8];
    CHECK(hl_eir_get_name(eir, sizeof(eir), small, sizeof(small)));
    CHECK(strcmp(small, "OpenRun") == 0);

    /* no name, malformed length */
    uint8_t bad[4] = { 10, 0x09, 'A', 'B' };
    CHECK(!hl_eir_get_name(bad, sizeof(bad), name, sizeof(name)));
    CHECK(name[0] == '\0');
    CHECK(!hl_eir_get_name(NULL, 0, name, sizeof(name)));
}

static void test_cod_and_filter(void)
{
    uint8_t headset[3] = { 0x24, 0x04, 0x04 }; /* Audio, Wearable headset (0x240404) */
    uint8_t phone[3]   = { 0x5A, 0x02, 0x0C }; /* Phone, smartphone                 */
    CHECK(hl_cod_is_audio(headset));
    CHECK(!hl_cod_is_audio(phone));

    CHECK(hl_name_matches("OpenRun Pro 2 by Shokz", HL_DEFAULT_NAME_FILTER));
    CHECK(hl_name_matches("SHOKZ OpenSwim", "openrun, shokz"));
    CHECK(!hl_name_matches("Pixel 9", HL_DEFAULT_NAME_FILTER));
    CHECK(hl_name_matches("anything", "*"));
    CHECK(hl_name_matches("anything", ""));
    CHECK(!hl_name_matches("", "shokz"));
    CHECK(hl_name_matches("Cardo Packtalk", "openrun,cardo"));
    CHECK(hl_name_matches("E-books SS67", HL_DEFAULT_NAME_FILTER));
    CHECK(hl_name_matches("SS67", HL_DEFAULT_NAME_FILTER));
    CHECK(hl_name_matches("E-EPA273", HL_DEFAULT_NAME_FILTER));
}

static void test_pick(void)
{
    hl_candidate_t c[4];
    memset(c, 0, sizeof(c));
    uint8_t headset[3] = { 0x24, 0x04, 0x04 };
    uint8_t phone[3]   = { 0x5A, 0x02, 0x0C };

    strcpy(c[0].name, "Pixel 9");                 memcpy(c[0].cod, phone, 3);   c[0].rssi = -30;
    strcpy(c[1].name, "OpenRun Pro 2 by Shokz");  memcpy(c[1].cod, headset, 3); c[1].rssi = -70;
    strcpy(c[2].name, "OpenRun Pro 2 by Shokz");  memcpy(c[2].cod, headset, 3); c[2].rssi = -45;
    c[3].name[0] = '\0';                          memcpy(c[3].cod, headset, 3); c[3].rssi = -20;

    CHECK(hl_pick_best(c, 4, HL_DEFAULT_NAME_FILTER) == 2);  /* strongest SHOKZ  */
    CHECK(hl_pick_best(c, 4, "*") == 3);                     /* any audio device */
    CHECK(hl_pick_best(c, 1, HL_DEFAULT_NAME_FILTER) == -1); /* phone only       */
    CHECK(hl_pick_best(c, 1, "*") == -1);                    /* phone never auto */
    CHECK(hl_pick_best(NULL, 0, "*") == -1);
}

static void test_button_led_backoff(void)
{
    CHECK(hl_btn_classify(10) == HL_BTN_NONE);
    CHECK(hl_btn_classify(200) == HL_BTN_SHORT);
    CHECK(hl_btn_classify(2999) == HL_BTN_SHORT);
    CHECK(hl_btn_classify(3000) == HL_BTN_LONG);
    CHECK(hl_btn_classify(9999) == HL_BTN_LONG);
    CHECK(hl_btn_classify(10000) == HL_BTN_VERY_LONG);

    CHECK(hl_led_pattern(HL_ST_CONNECTED).on_ms > 0 && hl_led_pattern(HL_ST_CONNECTED).off_ms == 0);
    CHECK(hl_led_pattern(HL_ST_BOOT).on_ms == 0);
    CHECK(hl_led_pattern(HL_ST_SCANNING).on_ms == 100);
    CHECK(hl_led_pattern((hl_state_t)99).on_ms == 0);

    CHECK(hl_reconnect_delay_ms(0) == 2000);
    CHECK(hl_reconnect_delay_ms(1) == 4000);
    CHECK(hl_reconnect_delay_ms(3) == 16000);
    CHECK(hl_reconnect_delay_ms(4) == 30000);
    CHECK(hl_reconnect_delay_ms(9) == 30000);
    CHECK(hl_reconnect_delay_ms(10) == 0);
}

static void test_cmd(void)
{
    hl_cmd_t c;
    c = hl_parse_cmd("");            CHECK(c.id == HL_CMD_NONE);
    c = hl_parse_cmd("  scan ");     CHECK(c.id == HL_CMD_SCAN);
    c = hl_parse_cmd("LIST");        CHECK(c.id == HL_CMD_LIST);
    c = hl_parse_cmd("pair 2");      CHECK(c.id == HL_CMD_PAIR && c.num == 2);
    c = hl_parse_cmd("pair");        CHECK(c.id == HL_CMD_INVALID);
    c = hl_parse_cmd("pair 0");      CHECK(c.id == HL_CMD_INVALID);
    c = hl_parse_cmd("pair 10");     CHECK(c.id == HL_CMD_INVALID);
    c = hl_parse_cmd("3");           CHECK(c.id == HL_CMD_PAIR && c.num == 3);
    c = hl_parse_cmd("auto");        CHECK(c.id == HL_CMD_AUTO);
    c = hl_parse_cmd("connect");     CHECK(c.id == HL_CMD_CONNECT);
    c = hl_parse_cmd("dc");          CHECK(c.id == HL_CMD_DISCONNECT);
    c = hl_parse_cmd("forget");      CHECK(c.id == HL_CMD_FORGET);
    c = hl_parse_cmd("p");           CHECK(c.id == HL_CMD_PLAY);
    c = hl_parse_cmd("status");      CHECK(c.id == HL_CMD_STATUS);
    c = hl_parse_cmd("?");           CHECK(c.id == HL_CMD_HELP);
    c = hl_parse_cmd("filter openrun,cardo  ");
    CHECK(c.id == HL_CMD_FILTER && strcmp(c.str, "openrun,cardo") == 0);
    c = hl_parse_cmd("filter");      CHECK(c.id == HL_CMD_INVALID);
    c = hl_parse_cmd("reboot");      CHECK(c.id == HL_CMD_INVALID);
    CHECK(strcmp(hl_state_name(HL_ST_STREAMING), "STREAMING") == 0);
}

int main(void)
{
    test_eir();
    test_cod_and_filter();
    test_pick();
    test_button_led_backoff();
    test_cmd();
    if (fails == 0) { printf("headset_link_core: all tests passed\n"); return 0; }
    printf("headset_link_core: %d failure(s)\n", fails);
    return 1;
}
