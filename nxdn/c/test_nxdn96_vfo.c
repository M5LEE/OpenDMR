/* Host-only regression: exercise the actual application actions on a RAM VFO. */
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "codeplug.h"

static codeplug_channel_t current, channel, radio_ch;
static codeplug_channel_t *edit = &current;
static unsigned saved, shown;
static bool have_channel = true;
static codeplug_channel_t *vfo(void) { return &current; }
static int vfo_number;
static int vfo_screen_current(void) { return vfo_number; }
static codeplug_channel_t *vfo_screen_vfo(int n) { (void)n; return &current; }
static void vfo_screen_save(int n) { (void)n; saved++; }
static void vfo_screen_show(void) { shown++; }
static bool load_channel(void) { return have_channel; }
static void changed(void) {}
static void ui_key_beep(int beep) { (void)beep; }
enum { UI_EVENT_KEY_PRESS, UI_EVENT_KEY_RELEASE, UI_EVENT_KEY_LONG, UI_KEY_GREEN, UI_MODIFIER_SK2,
       UI_KEY_PTT, UI_KEY_FROM_VOX };
typedef struct { int type, key, modifiers, what; uint32_t ptt_press; } ui_event_t;
typedef struct { bool active; } scan_t;
static scan_t scan;
static int entry;
static void scan_stop(scan_t *s) { s->active = false; }
static void digit_entry_stop(int *d) { (void)d; }

static unsigned keyed_vfo[2], legacy;
static void tx_screen_open(const char *label, const char *title, const codeplug_channel_t *c)
{ (void)label; (void)title; (void)c; ++legacy; }
static void tx_screen_open_nxdn96(const char *label, const char *title, const codeplug_channel_t *c, uint32_t press)
{
    if (press && codeplug_channel_nxdn96_tx(c) && strcmp(label, "VFO") == 0) {
        keyed_vfo[0] += strcmp(title, "VFO A") == 0;
        keyed_vfo[1] += strcmp(title, "VFO B") == 0;
    }
}
static bool green_down;
static int normal_menu, detail_menu, channel_details_screen, main_menu, list_screen;
static void ui_push(int *which, void *arg) { (void)arg; detail_menu += which == &channel_details_screen; }
static void quick_menu_open_vfo(void) { normal_menu++; }
#define SOUND_KEY 1
#define SOUND_KEY_FIRST_ITEM 2
#define SOUND_ERROR 3
#define FLAG4_BANDWIDTH_25K 0x02
static void set_bit(uint8_t *value, uint8_t mask, bool on)
{
    *value = (uint8_t)((*value & ~mask) | (on ? mask : 0));
}

#include "nxdn96_vfo_test.inc"

static unsigned fails;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); fails++; } } while (0)

static void enable(void)
{
    current = (codeplug_channel_t){.mode = CODEPLUG_MODE_NXDN, .not_in_codeplug_flag = 0x03};
    memset(current.name, 'V', sizeof(current.name));
    codeplug_set_vfo_nxdn96(&current, true);
    CHECK(codeplug_channel_nxdn96(&current));
}

int main(void)
{
    _Static_assert(offsetof(codeplug_channel_t, not_in_codeplug_flag) == STORED_SIZE, "stored layout changed");
    enable();
    toggle_mode();
    CHECK(current.mode != CODEPLUG_MODE_NXDN && current.not_in_codeplug_flag == 0x03);

    enable();
    change_details_mode(1);
    change_details_mode(-1);
    CHECK(current.mode == CODEPLUG_MODE_NXDN && !codeplug_channel_nxdn96(&current));
    CHECK(current.not_in_codeplug_flag == 0x03);

    enable();
    cli_set_t s = {.what = SET_MODE, .mode = CODEPLUG_MODE_NXDN};
    apply_values(&current, &s);
    CHECK(codeplug_channel_nxdn96(&current)); // reapplying the same mode does not retune the protocol
    s.mode = CODEPLUG_MODE_FM;
    apply_values(&current, &s);
    s.mode = CODEPLUG_MODE_NXDN;
    apply_values(&current, &s);
    CHECK(!codeplug_channel_nxdn96(&current) && current.not_in_codeplug_flag == 0x03);

    enable();
    channel = (codeplug_channel_t){.mode = CODEPLUG_MODE_NXDN, .rx_freq = 43500000, .tx_colour = 5};
    memset(channel.name, 'C', sizeof(channel.name));
    have_channel = false;
    channel_to_vfo();
    CHECK(codeplug_channel_nxdn96(&current) && saved == 0 && shown == 0);
    have_channel = true;
    channel_to_vfo();
    CHECK(!codeplug_channel_nxdn96(&current) && current.not_in_codeplug_flag == 0x03);
    CHECK(memcmp(&current, &channel, STORED_SIZE) != 0 && current.name[0] == 'V');
    CHECK(memcmp((uint8_t *)&current + NAME_OFFSET, (uint8_t *)&channel + NAME_OFFSET,
                 STORED_SIZE - NAME_OFFSET) == 0 && saved == 1 && shown == 1);

    channel.tx_freq = channel.rx_freq;
    channel.flag4 |= CODEPLUG_FLAG4_RX_ONLY;
    codeplug_set_channel_nxdn96(&channel, true);
    channel.flag4 &= (uint8_t)~CODEPLUG_FLAG4_RX_ONLY;
    CHECK(codeplug_set_nxdn96_tx(&channel, true));
    channel_to_vfo();
    CHECK(codeplug_channel_nxdn96(&current) && codeplug_channel_rx_only(&current));
    CHECK(current.flag4 & CODEPLUG_FLAG4_RX_ONLY); // a later toggle to narrow still cannot silently enable TX
    const unsigned copied = saved;

    enable();
    current.rx_freq = current.tx_freq = 43000000u; // synthetic host fixture
    CHECK(codeplug_set_vfo_nxdn96_tx(&current, true));
    CHECK(!codeplug_channel_rx_only(&current) && saved == copied);
    CHECK(codeplug_set_vfo_nxdn96_tx(&current, false));
    CHECK(codeplug_channel_rx_only(&current));
    CHECK(codeplug_set_vfo_nxdn96_tx(&current, true));
    s = (cli_set_t){.what = SET_TX, .tx = current.rx_freq + 1};
    apply_values(&current, &s);
    CHECK(codeplug_channel_rx_only(&current));
    s.tx = current.rx_freq;
    apply_values(&current, &s);
    CHECK(codeplug_channel_rx_only(&current)); // returning to simplex does not restore permission
    current.tx_freq++;
    CHECK(!codeplug_set_vfo_nxdn96_tx(&current, true));
    CHECK(codeplug_channel_rx_only(&current));
    current.tx_freq--;
    CHECK(codeplug_channel_rx_only(&current));

    ui_event_t green = {.type = UI_EVENT_KEY_PRESS, .key = UI_KEY_GREEN, .modifiers = UI_MODIFIER_SK2};
    home_menu(&green);
    green.type = UI_EVENT_KEY_RELEASE;
    home_menu(&green);
    CHECK(detail_menu == 1 && !normal_menu && codeplug_channel_rx_only(&current));
    for (int n = 0; n < 2; n++) {
        vfo_number = n;
        enable();
        current.rx_freq = current.tx_freq = 43000000u;
        CHECK(codeplug_set_vfo_nxdn96_tx(&current, true));
        radio_ch = current;
        ui_event_t ptt = {.type = UI_EVENT_KEY_PRESS, .key = UI_KEY_PTT, .ptt_press = 41u};
        home_ptt(&ptt);
        CHECK(keyed_vfo[n] == 1 && !legacy);
        ptt.what = UI_KEY_FROM_VOX;
        home_ptt(&ptt);
        CHECK(keyed_vfo[n] == 1 && !legacy);
        ptt.what = 0;
        ptt.ptt_press = 0;
        home_ptt(&ptt);
        CHECK(keyed_vfo[n] == 1 && !legacy);
        ptt.ptt_press = 43u;
        scan.active = true;
        home_ptt(&ptt);
        CHECK(!scan.active && keyed_vfo[n] == 1);
        ptt.ptt_press += 2;
        home_ptt(&ptt);
        CHECK(keyed_vfo[n] == 2 && !legacy);
    }
    if (!fails) {
        puts("PASS: NXDN96 VFO A/B plain PTT, scan-stop and RAM-only opt-in.");
    }
    return fails != 0;
}
