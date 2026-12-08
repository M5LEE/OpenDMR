#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "codeplug.h"
#include "crc.h"

#define CHANNEL_SIZE 56u
#define FLASH_SECTOR_SIZE 4096u
#define ADDR_CHANNEL_EEPROM 0x3790u
#define CHANNEL_BANKS 1
#define CHANNELS_PER_BANK 128
#define BANK_HEADER_SIZE 16u
#define ADDR_VFO_A 0x7590u
#define VFO_DEFAULT_FREQUENCY 14400000u
#define VFO_STEP_MASK 0xF0u
#define SQUELCH_MAX 21u
#define SQUELCH_DEFAULT 10u
#define TONES_DCS 0x8000u
#define TONES_DCS_CODE 0x0FFFu
#define FLAG4_RX_ONLY CODEPLUG_FLAG4_RX_ONLY
#define FLAG4_BANDWIDTH_25K 0x02u
#define FLAG1_FORCE_DMO 0x04u
#define FLAG2_TIMESLOT_2 0x40u
#define UI_MODIFIER_SK1 1u
#define UI_KEY_FROM_VOX 1u

enum { UI_KEY_PTT = 1, UI_KEY_UP, UI_KEY_DOWN, UI_KEY_COUNT, UI_KEY_STAR, UI_KEY_SK1, UI_KEY_SK2 };
enum { UI_EVENT_KEY_PRESS, UI_EVENT_KEY_RELEASE, UI_EVENT_KEY_LONG };
enum { SOUND_KEY = 1, SOUND_KEY_FIRST_ITEM, SOUND_ACK, SOUND_ERROR, TEMP_WIDE, TEMP_NX96 };
enum { STATE_SCANNING, STATE_HELD };
#define STAR_HOLD_MS 500
typedef struct { uint8_t key, type, modifiers; uint16_t what; uint32_t ptt_press; } ui_event_t;
typedef enum { SCAN_KEY_NONE, SCAN_KEY_USED, SCAN_KEY_STOPPED, SCAN_KEY_AGAIN,
               SCAN_KEY_SKIP, SCAN_KEY_SKIP_SAVED } scan_key_t;
typedef struct {
    bool active, star_held, move_now, stopped;
    uint8_t swallow_key, state;
    int8_t direction;
    uint32_t due_ms;
} scan_t;
typedef int keymap_action_t;
static codeplug_channel_t channel, radio_ch;
static bool has_channel = true, reversed, talkaround;
static int target;
static scan_t scan;
static unsigned ordinary_starts, guarded_starts;
static int scan_skipped_channels, position;
static int zone_channel(int at) { return at + 1; }
static bool scan_skipped_add(int *list, uint32_t item) { (void)list; (void)item; return true; }
static bool skip_for_good(int n) { (void)n; return true; }
static void scan_begin(int direction) { (void)direction; scan.active = true; }
static void radio_set_scanning(bool on) { (void)on; }
static void dual_watch_scan_ended(void) {}
static uint32_t systime_get_ms(void) { return 1000; }
static bool quick_menu_talkaround(void) { return talkaround; }
static bool lockouts_followed_group(bool save) { (void)save; return false; }
static void ui_key_beep(int beep) { (void)beep; }
static void tx_target_toggle_timeslot(const codeplug_channel_t *c) { (void)c; }
static void tx_target_apply(codeplug_channel_t *c, int *t) { (void)c; (void)t; }
static void keep(uint8_t v) { (void)v; }
static void keymap_action(const ui_event_t *ev, int screen) { (void)ev; (void)screen; }
#define KEYMAP_SCREEN_CHANNEL 1
static void format_names(char *zone, size_t zonelen, char *name, size_t namelen)
{
    snprintf(zone, zonelen, "zone");
    snprintf(name, namelen, "memory");
}
static void tx_screen_open(const char *zone, const char *name, const codeplug_channel_t *c)
{ (void)zone; (void)name; (void)c; ordinary_starts++; }
static void tx_screen_open_nxdn96(const char *zone, const char *name, const codeplug_channel_t *c, uint32_t press)
{ (void)zone; (void)name; if (codeplug_channel_nxdn96_tx(c) && press) guarded_starts++; }

static uint8_t mem[2][CHANNEL_SIZE], vfo[2][CHANNEL_SIZE];
static uint8_t cps_sector[FLASH_SECTOR_SIZE];
static uint8_t cps_bank[BANK_HEADER_SIZE + CHANNELS_PER_BANK * CHANNEL_SIZE];
static bool cps_fixture;
static codeplug_channel_t *edit;
static bool arm_vfo96_on_save;
static uint32_t channel_address(int number)
{
    return cps_fixture ? ADDR_CHANNEL_EEPROM + (uint32_t)(number - 1) * CHANNEL_SIZE : (uint32_t)number * CHANNEL_SIZE;
}
static uint32_t bank_header_address(int bank) { (void)bank; return ADDR_CHANNEL_EEPROM - BANK_HEADER_SIZE; }
static uint8_t *sector(uint32_t addr, size_t len)
{
    const uint32_t header = bank_header_address(0);
    if (cps_fixture && addr >= header && (addr - header) + len <= sizeof(cps_bank)) return cps_bank + addr - header;
    if (len != CHANNEL_SIZE) return NULL;
    if (addr == channel_address(1) || addr == channel_address(2)) return mem[addr / CHANNEL_SIZE - 1u];
    if (addr == ADDR_VFO_A || addr == ADDR_VFO_A + CHANNEL_SIZE) return vfo[(addr - ADDR_VFO_A) / CHANNEL_SIZE];
    return NULL;
}
static bool flash_read(uint32_t addr, uint8_t *data, size_t len)
{
    uint8_t *r = sector(addr, len);
    if (!r) return false;
    memcpy(data, r, len);
    return true;
}
static bool flash_write(uint32_t addr, const uint8_t *data, size_t len)
{
    uint8_t *r = sector(addr, len);
    if (!r) return false;
    memcpy(r, data, len);
    return true;
}
static bool is_vfo(void) { return (edit->not_in_codeplug_flag & CODEPLUG_RAM_VFO) != 0; }
static bool is_nxdn(void) { return edit->mode == CODEPLUG_MODE_NXDN; }
static bool is_m17(void) { return edit->mode == CODEPLUG_MODE_M17; }
static bool is_ysf(void) { return edit->mode == CODEPLUG_MODE_YSF; }
static bool is_dstar(void) { return edit->mode == CODEPLUG_MODE_DSTAR; }
static void set_bit(uint8_t *v, uint8_t bit, bool on) { *v = (uint8_t)(on ? (*v | bit) : (*v & ~bit)); }
#include "nxdn96_memories.inc"

static unsigned fails;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "NXDN96 memory line %d: %s\n", __LINE__, #x); ++fails; } } while (0)

static bool default_follows_rx_only(void)
{
    const codeplug_channel_t simplex = {.mode = CODEPLUG_MODE_NXDN, .rx_freq = 43200000, .tx_freq = 43200000};
    for (int path = 0; path < 3; ++path) { // saved memory, VFO A, VFO B
        codeplug_channel_t c = simplex;
        c.not_in_codeplug_flag = path == 0 ? 0 : CODEPLUG_RAM_VFO | (path == 2 ? 2u : 0u);
        edit = &c;
        arm_vfo96_on_save = false;
        change_details(true, true);
        if (!codeplug_channel_nxdn96_tx(&c) || codeplug_channel_rx_only(&c)) {
            fprintf(stderr, "NXDN96 setup turned a TX-capable simplex %s receive-only\n",
                    path ? (path == 1 ? "VFO A" : "VFO B") : "saved memory");
            return false;
        }
        change_details(true, true);
        if (!codeplug_channel_nxdn96_tx(&c) || arm_vfo96_on_save != (path != 0)) {
            fputs("Repeating 12.5 kHz changed an eligible channel's TX setting\n", stderr);
            return false;
        }
        c = simplex;
        c.not_in_codeplug_flag = path == 0 ? 0 : CODEPLUG_RAM_VFO | (path == 2 ? 2u : 0u);
        c.flag4 = FLAG4_RX_ONLY;
        change_details(true, true);
        if (!codeplug_channel_nxdn96(&c) || !codeplug_channel_rx_only(&c) || codeplug_channel_nxdn96_tx(&c) ||
            !(c.flag4 & FLAG4_RX_ONLY)) return false;
        c.flag4 = 0;
        change_details(true, false);
        c.tx_freq++;
        change_details(true, true);
        if (!codeplug_channel_nxdn96(&c) || !codeplug_channel_rx_only(&c) || codeplug_channel_nxdn96_tx(&c)) return false;
        c = simplex;
        c.rx_freq = c.tx_freq = 12500000u; // hardware receive-only band
        c.not_in_codeplug_flag = path == 0 ? 0 : CODEPLUG_RAM_VFO | (path == 2 ? 2u : 0u);
        change_details(true, true);
        if (!codeplug_channel_nxdn96(&c) || !codeplug_channel_rx_only(&c) || codeplug_channel_nxdn96_tx(&c)) return false;
    }
    return true;
}

static bool load_hex(const char *hex, uint8_t *to)
{
    if (strlen(hex) != 2 * CHANNEL_SIZE) return false;
    for (unsigned i = 0; i < CHANNEL_SIZE; i++) {
        unsigned x;
        if (sscanf(hex + 2 * i, "%2x", &x) != 1) return false;
        to[i] = (uint8_t)x;
    }
    return true;
}

static void test_cps_legacy_inhibit(const codeplug_channel_t *enabled)
{
    // This slot straddles a sector boundary. Drive the real converter and the sector validator on both halves.
    enum { number = 39 };
    const uint32_t header = bank_header_address(0);
    const uint32_t at = ADDR_CHANNEL_EEPROM + (number - 1u) * CHANNEL_SIZE;
    const uint32_t high = (at & ~(FLASH_SECTOR_SIZE - 1u)) + FLASH_SECTOR_SIZE;
    const uint32_t split = high - at;
    const size_t flag = offsetof(codeplug_channel_t, flag4);
    CHECK(split < flag);
    cps_fixture = true;
    cps_bank[(number - 1u) / 8u] = (uint8_t)(1u << ((number - 1u) % 8u));
    codeplug_channel_t got;
    CHECK(codeplug_write_channel(number, enabled));
    CHECK(codeplug_get_channel(number, &got) && codeplug_channel_nxdn96_tx(&got));
    memset(cps_sector, 0, sizeof(cps_sector));
    const size_t remain = sizeof(cps_bank) - (high - header);
    memcpy(cps_sector, cps_bank + high - header, remain < FLASH_SECTOR_SIZE ? remain : FLASH_SECTOR_SIZE);
    CHECK(codeplug_cps_channel_sector_allowed(high, cps_sector));
    cps_bank[at - header + flag] &= (uint8_t)~FLAG4_RX_ONLY; // inherited invalid record, not a live write
    CHECK(codeplug_get_channel(number, &got) && codeplug_channel_nxdn96(&got) && codeplug_channel_rx_only(&got));
    // Saved sector retains the older valid flag; restoring it alone must be refused.
    CHECK(!codeplug_cps_channel_sector_allowed(high, cps_sector));
    CHECK(codeplug_get_channel(number, &got) && codeplug_channel_rx_only(&got));
    cps_fixture = false;
}

int main(int argc, char **argv)
{
    _Static_assert(offsetof(codeplug_channel_t, not_in_codeplug_flag) == CHANNEL_SIZE, "stored layout changed");
    if (!default_follows_rx_only()) return 1;
    codeplug_channel_t a = {.mode = CODEPLUG_MODE_NXDN, .rx_freq = 43200000, .tx_freq = 43200000,
                            .tx_colour = 7, .encrypt = 0x45, .rx_tone = CODEPLUG_CSS_NONE, .tx_tone = CODEPLUG_CSS_NONE};
    codeplug_channel_t b = {0};
    CHECK(codeplug_write_channel(1, &a));
    CHECK(codeplug_get_channel(1, &a));
    CHECK(!codeplug_channel_nxdn96(&a) && !codeplug_channel_rx_only(&a));
    uint8_t narrow[CHANNEL_SIZE];
    memcpy(narrow, mem[0], sizeof(narrow));
    edit = &a;
    change_details(true, true); // choose 12.5 kHz on the saved memory
    CHECK(codeplug_channel_nxdn96_tx(&a) && !codeplug_channel_rx_only(&a));
    CHECK(codeplug_write_channel(1, &a) && codeplug_get_channel(1, &a));
    CHECK(codeplug_channel_nxdn96_tx(&a));
    change_details(false, true); // an explicitly selected Rx Only must still block
    CHECK(codeplug_write_channel(1, &a) && codeplug_get_channel(1, &a));
    CHECK(codeplug_channel_nxdn96(&a) && !codeplug_channel_nxdn96_tx(&a));
    CHECK(mem[0][offsetof(codeplug_channel_t, mode)] == narrow[offsetof(codeplug_channel_t, mode)]);
    CHECK(mem[0][offsetof(codeplug_channel_t, opendmr_mode)] == narrow[offsetof(codeplug_channel_t, opendmr_mode)]);
    CHECK(mem[0][offsetof(codeplug_channel_t, flag4)] & FLAG4_RX_ONLY); // old firmware sees safe NXDN48 RX only
    CHECK(codeplug_nxdn_ran(&a) == 7 && a.rx_freq == 43200000 && a.rx_freq == a.tx_freq);
    change_details(false, false); // turning Rx Only back off must work too
    CHECK(codeplug_channel_nxdn96_tx(&a) && !codeplug_channel_rx_only(&a));
    CHECK(codeplug_write_channel(1, &a) && codeplug_get_channel(1, &b) && codeplug_channel_nxdn96_tx(&b));
    CHECK(b.encrypt == a.encrypt && mem[0][offsetof(codeplug_channel_t, encrypt)] == a.encrypt);
    CHECK(mem[0][offsetof(codeplug_channel_t, flag4)] & FLAG4_RX_ONLY);
    CHECK(memcmp(mem[1], (uint8_t[CHANNEL_SIZE]){0}, CHANNEL_SIZE) == 0);

    // Optional bridge for the offline test of the official CPS JavaScript and the real C record codec.
    if (argc >= 2 && strcmp(argv[1], "export-wide") == 0) {
        if (argc == 3 && strcmp(argv[2], "noncanonical-ran") == 0) {
            a.tx_colour = 0x93; // a VFO previously used in P25 mode can leave this in the field
            CHECK(codeplug_nxdn_ran(&a) == 1 && codeplug_write_channel(1, &a));
        }
        for (unsigned i = 0; i < CHANNEL_SIZE; i++) printf("%02x", (unsigned)mem[0][i]);
        putchar('\n');
        return fails != 0;
    }
    if (argc == 4 && strcmp(argv[1], "import-wide") == 0) {
        if (!load_hex(argv[2], mem[0])) return 2;
        CHECK(codeplug_get_channel(1, &b) && codeplug_channel_nxdn96(&b));
        CHECK(codeplug_channel_nxdn96_tx(&b) == (strcmp(argv[3], "tx") == 0));
        return fails != 0;
    }
    if (argc == 5 && strcmp(argv[1], "cps-edit") == 0) {
        if (!load_hex(argv[2], mem[0]) || !load_hex(argv[3], cps_sector + ADDR_CHANNEL_EEPROM % FLASH_SECTOR_SIZE)) return 2;
        cps_fixture = true;
        cps_bank[0] = 1;
        memcpy(cps_bank + BANK_HEADER_SIZE, mem[0], CHANNEL_SIZE);
        cps_sector[(ADDR_CHANNEL_EEPROM - 16) % FLASH_SECTOR_SIZE] = 1;
        CHECK(codeplug_cps_channel_sector_allowed(0x3000, cps_sector) == (strcmp(argv[4], "allow") == 0));
        cps_sector[(ADDR_CHANNEL_EEPROM - 16) % FLASH_SECTOR_SIZE] = 0; // deletion retains the raw record in the legacy CPS
        CHECK(!codeplug_cps_channel_sector_allowed(0x3000, cps_sector));
        return fails != 0;
    }
    if (argc == 3 && strcmp(argv[1], "cps-reactivate") == 0) {
        if (!load_hex(argv[2], cps_sector + ADDR_CHANNEL_EEPROM % FLASH_SECTOR_SIZE)) return 2;
        change_details(false, true);
        CHECK(codeplug_write_channel(1, &a));
        cps_fixture = true;
        cps_bank[0] = 1;
        memcpy(cps_bank + BANK_HEADER_SIZE, mem[0], CHANNEL_SIZE);
        cps_sector[(ADDR_CHANNEL_EEPROM - 16) % FLASH_SECTOR_SIZE] = 1;
        CHECK(!codeplug_cps_channel_sector_allowed(0x3000, cps_sector));
        return fails != 0;
    }

    test_cps_legacy_inhibit(&a);

    // A CPS that does not understand the extension can leave the TX marker in a changed record.
    const uint8_t tx_ran = mem[0][offsetof(codeplug_channel_t, tx_colour)];
    mem[0][offsetof(codeplug_channel_t, tx_colour)] ^= 1u;
    CHECK(codeplug_get_channel(1, &b) && codeplug_channel_nxdn96(&b) && codeplug_channel_rx_only(&b));
    mem[0][offsetof(codeplug_channel_t, tx_colour)] = tx_ran;
    CHECK(codeplug_get_channel(1, &b) && codeplug_channel_nxdn96_tx(&b));
    mem[0][offsetof(codeplug_channel_t, flag4)] &= (uint8_t)~FLAG4_RX_ONLY;
    CHECK(codeplug_get_channel(1, &b) && codeplug_channel_nxdn96(&b) && codeplug_channel_rx_only(&b));
    mem[0][offsetof(codeplug_channel_t, flag4)] |= FLAG4_RX_ONLY;
    memcpy(mem[1], mem[0], CHANNEL_SIZE);
    CHECK(codeplug_get_channel(2, &b) && codeplug_channel_nxdn96(&b) && codeplug_channel_rx_only(&b));
    CHECK(codeplug_get_channel(1, &b) && codeplug_channel_nxdn96_tx(&b));

    channel = b;
    compute_radio_channel();
    CHECK(codeplug_channel_nxdn96_tx(&radio_ch));
    ui_event_t ev = {.key = UI_KEY_PTT, .type = UI_EVENT_KEY_PRESS, .ptt_press = 41};
    home_ptt(&ev);
    CHECK(!ordinary_starts && guarded_starts == 1); // one physical PTT, still through the guarded path
    ev.what = UI_KEY_FROM_VOX;
    home_ptt(&ev);
    CHECK(!ordinary_starts && guarded_starts == 1);
    ev.what = 0;
    ev.ptt_press = 0;
    home_ptt(&ev);
    CHECK(!ordinary_starts && guarded_starts == 1);
    ev.ptt_press = 43;
    reversed = true;
    compute_radio_channel();
    CHECK(codeplug_channel_rx_only(&radio_ch));
    reversed = false;
    talkaround = true;
    compute_radio_channel();
    CHECK(codeplug_channel_rx_only(&radio_ch));
    talkaround = false;
    scan.active = true;
    compute_radio_channel();
    CHECK(codeplug_channel_rx_only(&radio_ch));
    home_ptt(&ev);
    CHECK(!scan.active && guarded_starts == 1); // the scan-stopping press must not key the scoped channel
    ev.ptt_press += 2;
    home_ptt(&ev);
    CHECK(guarded_starts == 2);
    home_bandwidth();
    CHECK(!codeplug_channel_nxdn96(&channel) && codeplug_channel_rx_only(&channel));
    home_bandwidth();
    CHECK(codeplug_channel_nxdn96(&channel) && codeplug_channel_rx_only(&channel));
    CHECK(codeplug_get_channel(1, &b) && codeplug_channel_nxdn96_tx(&b)); // shortcut preview did not write

    a.tx_freq += 100;
    CHECK(!codeplug_channel_nxdn96_tx(&a));
    change_details(false, false);
    CHECK(!codeplug_channel_nxdn96_tx(&a));
    CHECK(codeplug_write_channel(1, &a) && codeplug_get_channel(1, &b));
    CHECK(codeplug_channel_nxdn96(&b) && codeplug_channel_rx_only(&b));
    change_details(true, false);
    CHECK(!codeplug_channel_nxdn96(&a) && codeplug_channel_rx_only(&a));
    CHECK(codeplug_write_channel(1, &a) && codeplug_get_channel(1, &b) && !codeplug_channel_nxdn96(&b));

    // Bare markers, changed rate and other modes must not accidentally revive a saved permission.
    memcpy(mem[0], narrow, sizeof(narrow));
    uint8_t *raw = mem[0];
    raw[offsetof(codeplug_channel_t, unused2)] = NXDN96_MEMORY_TX;
    CHECK(codeplug_get_channel(1, &b) && !codeplug_channel_nxdn96(&b));
    memcpy(mem[0], mem[1], CHANNEL_SIZE); // original wide TX record for slot 1
    raw[offsetof(codeplug_channel_t, opendmr_mode)] = OPENDMR_MODE_P25;
    raw[offsetof(codeplug_channel_t, flag4)] &= (uint8_t)~FLAG4_RX_ONLY;
    CHECK(codeplug_get_channel(1, &b) && b.mode == CODEPLUG_MODE_P25 && codeplug_channel_rx_only(&b));
    CHECK(codeplug_write_channel(1, &b));
    raw[offsetof(codeplug_channel_t, opendmr_mode)] = OPENDMR_MODE_NXDN;
    CHECK(codeplug_get_channel(1, &b) && !codeplug_channel_nxdn96(&b) && codeplug_channel_rx_only(&b));

    a.rx_freq = a.tx_freq = 43200000;
    a.not_in_codeplug_flag = CODEPLUG_RAM_VFO;
    codeplug_set_vfo_nxdn96(&a, true);
    CHECK(a.flag4 & FLAG4_RX_ONLY);
    change_details(false, false);
    CHECK(codeplug_channel_rx_only(&a) && (a.flag4 & FLAG4_RX_ONLY)); // wide edit must not clear saved narrow protection
    a.flag4 &= (uint8_t)~FLAG4_RX_ONLY;
    change_details(false, false); // VFO row was read-only in TX8; now it grants a temporary arm
    CHECK(codeplug_channel_nxdn96_tx(&a));
    CHECK(codeplug_write_vfo(CODEPLUG_VFO_A, &a) && codeplug_read_vfo(CODEPLUG_VFO_A, &b));
    CHECK(b.mode == CODEPLUG_MODE_NXDN && !codeplug_channel_nxdn96(&b));
    CHECK(codeplug_write_channel(2, &a) && codeplug_get_channel(2, &b));
    CHECK(codeplug_channel_nxdn96(&b) && codeplug_channel_rx_only(&b)); // VFO arm is never copied into a memory
    change_details(false, true);
    CHECK(codeplug_channel_rx_only(&a) && !(a.flag4 & FLAG4_RX_ONLY)); // disarming wide must not change narrow either

    memcpy(mem[0], narrow, sizeof(narrow));
    CHECK(codeplug_get_channel(1, &b) && !codeplug_channel_nxdn96(&b));
    CHECK(codeplug_write_channel(1, &b) && memcmp(mem[0], narrow, sizeof(narrow)) == 0);
    if (!fails) puts("Saved NXDN96: rate and explicit simplex TX round-trip; rollback, split and VFO opt-in remain safe.");
    return fails != 0;
}
