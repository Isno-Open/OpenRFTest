#include "ctrl.h"
#include "board_pins.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_timer.h"
#include "tx_budget.h"

static const board_radio_t RADIOS[BOARD_RADIO_COUNT] = BOARD_RADIOS_INIT;
static cc1101_state_t s_st[BOARD_RADIO_COUNT];
static int s_cur = 0;
static char s_msg[160];

/* Un mutex recursif serialise tous les reglages : la console et la page HTTP
 * appellent les memes ctrl_* depuis deux taches, sur le meme etat radio et le
 * meme SPI. Recursif car un reglage en appelle un autre (chan -> freq) et le
 * self-test enchaine tx/rx/reglages. Cree dans ctrl_init, avant toute tache. */
static SemaphoreHandle_t s_lock;
#define CTRL_LOCK()   xSemaphoreTakeRecursive(s_lock, portMAX_DELAY)
#define CTRL_UNLOCK() xSemaphoreGiveRecursive(s_lock)

#if BOARD_TX_LIMITED
/* Image client : emission bornee en duree, en temps par heure, en frequence et en largeur (variants/client.json). */
static const struct { int low_khz, high_khz; } TX_BANDS[BOARD_RADIO_COUNT] = BOARD_TX_BANDS_INIT;
/* Relue dans le binaire par la CI (tools/check_image.py) : l'image client la porte, l'image complete jamais. */
static const char TX_MARK[] = "ISNO-TX-LIMITED";
static tx_budget_t s_budget;
#endif

static rf_band_t band_of(int r) { return (rf_band_t){ RADIOS[r].low_khz, RADIOS[r].high_khz, RADIOS[r].max_dbm }; }
static int band_mhz(int r) { return atoi(RADIOS[r].band); }
/* Temoin lumineux : fixe allume au repos (preuve de vie), clignotant des qu'une
 * radio emet ou ecoute, eteint seulement si la carte n'a pas demarre. Une tache
 * dediee porte le clignotement ; les reglages ne font que poser l'etat actif. */
static volatile bool s_radio_active = false;

/* Carte a LED RGB declaree : le temoin est le canal VERT, en PWM a intensite douce (environ 8 %,
 * valeur validee par Olivier au banc de la Super v1.1 le 2026-12-18 : le plein feu genait sur un
 * banc allume en permanence). Les deux autres canaux restent eteints. Sinon, la LED simple en
 * tout-ou-rien, comme avant. */
#define LED_HAS_RGB (BOARD_PIN_LED_RED >= 0 && BOARD_PIN_LED_GREEN >= 0 && BOARD_PIN_LED_BLUE >= 0)
#define LED_SOFT_DUTY 20   /* sur 255 */
#define LED_CH_GREEN  1

static void led_raw(bool on)
{
#if LED_HAS_RGB
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LED_CH_GREEN, on ? LED_SOFT_DUTY : 0);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LED_CH_GREEN);
#else
    if (BOARD_PIN_LED >= 0) gpio_set_level(BOARD_PIN_LED, on == (bool)BOARD_LED_ACTIVE_HIGH);
#endif
}

/* Prepare la sortie du temoin. Rend false si la carte n'en declare aucun. */
static bool led_setup(void)
{
#if LED_HAS_RGB
    ledc_timer_config_t t = {.speed_mode = LEDC_LOW_SPEED_MODE, .duty_resolution = LEDC_TIMER_8_BIT,
                             .timer_num = LEDC_TIMER_0, .freq_hz = 5000, .clk_cfg = LEDC_AUTO_CLK};
    ledc_timer_config(&t);
    const int pins[3] = {BOARD_PIN_LED_RED, BOARD_PIN_LED_GREEN, BOARD_PIN_LED_BLUE};
    for (int i = 0; i < 3; i++) {
        /* Sortie inversee si la LED s'allume a l'etat bas (anode commune) : duty 0 = eteinte. */
        ledc_channel_config_t c = {.gpio_num = pins[i], .speed_mode = LEDC_LOW_SPEED_MODE, .channel = i,
                                   .timer_sel = LEDC_TIMER_0, .duty = 0,
                                   .flags.output_invert = BOARD_LED_ACTIVE_HIGH ? 0 : 1};
        ledc_channel_config(&c);
    }
    return true;
#else
    if (BOARD_PIN_LED < 0) return false;
    gpio_set_direction(BOARD_PIN_LED, GPIO_MODE_OUTPUT);
    return true;
#endif
}

/* Actif = au moins une radio en TX ou RX. Recalcule a chaque changement d'etat. */
static void led_refresh(void)
{
    bool active = false;
    for (int r = 0; r < BOARD_RADIO_COUNT; r++) if (s_st[r].tx || s_st[r].rx) active = true;
    s_radio_active = active;
}

static void led_task(void *arg)
{
    (void)arg;
    bool phase = false;
    for (;;) {
        if (s_radio_active) { phase = !phase; led_raw(phase); }
        else                { phase = false;  led_raw(true);  }
        vTaskDelay(pdMS_TO_TICKS(120));
    }
}

static const char *refuse(const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt);
    vsnprintf(s_msg, sizeof s_msg, fmt, ap);
    va_end(ap);
    return s_msg;
}

/* Arrete TOUTE emission, quelle que soit la radio choisie : apres un changement de radio, « tx off » ne mettait au repos
 * que la nouvelle, et l'ancienne continuait d'emettre alors que l'etat la disait arretee. */
static bool stop_tx(void)
{
    bool quiet = true;
    for (int r = 0; r < BOARD_RADIO_COUNT; r++) {
        s_st[r].tx = false;
        if (!s_st[r].rx) quiet &= cc1101_idle(r);   /* meme si l'etat la dit deja au repos : c'est la puce qui compte */
    }
#if BOARD_TX_LIMITED
    tx_budget_stop(&s_budget, esp_timer_get_time());
#endif
    led_refresh();
    return quiet;
}

/* Ce que l'image client refuse d'emettre. NULL : permis (toujours, sur l'image complete). */
static const char *tx_forbidden(int r)
{
#if BOARD_TX_LIMITED
    const uint32_t khz = s_st[r].freq_hz / 1000;
    if (khz < (uint32_t)TX_BANDS[r].low_khz || khz > (uint32_t)TX_BANDS[r].high_khz)
        return refuse("REFUSE : cette version n'emet que de %d a %d kHz sur la radio %s", TX_BANDS[r].low_khz, TX_BANDS[r].high_khz, RADIOS[r].band);
    if (s_st[r].mod != RF_MOD_CW && s_st[r].baud > BOARD_TX_MAX_BAUD)
        return refuse("REFUSE : cette version emet au plus a %d bauds", BOARD_TX_MAX_BAUD);
    if (s_st[r].mod == RF_MOD_OOK && s_st[r].baud > BOARD_TX_MAX_OOK_BAUD)
        return refuse("REFUSE : cette version emet en OOK au plus a %d bauds (largeur du signal)", BOARD_TX_MAX_OOK_BAUD);
    if (s_st[r].mod == RF_MOD_2FSK && s_st[r].dev_hz > BOARD_TX_MAX_DEV_HZ)
        return refuse("REFUSE : cette version emet avec au plus %d Hz de deviation", BOARD_TX_MAX_DEV_HZ);
#else
    (void)r;
#endif
    return NULL;
}

#if BOARD_TX_LIMITED
#define GUARD_MS    50
#define GUARD_WATCH 20   /* une relecture des puces toutes les 20 passes, soit 1 s */
#define MARC_TX     0x13

/* Une passe de la garde : coupe a la duree permise, et rattrape une puce qui emet alors que l'etat la dit arretee. */
static void tx_guard_pass(unsigned pass)
{
    CTRL_LOCK();
    if (tx_budget_expired(&s_budget, esp_timer_get_time())) stop_tx();
    if (pass % GUARD_WATCH == 0)
        for (int r = 0; r < BOARD_RADIO_COUNT; r++)
            if (!s_st[r].tx && cc1101_marcstate(r) == MARC_TX) cc1101_idle(r);
    CTRL_UNLOCK();
}

/* Priorite au-dessus de la console et de la page. */
static void tx_guard_task(void *arg)
{
    (void)arg;
    for (unsigned pass = 0;; pass++) { tx_guard_pass(pass); vTaskDelay(pdMS_TO_TICKS(GUARD_MS)); }
}
#endif

/* Un reglage change pendant que la radio est active est reapplique sur-le-champ. */
static const char *reapply(int r)
{
    if (!s_st[r].tx && !s_st[r].rx) return NULL;
    if (s_st[r].tx) {
        const char *no = tx_forbidden(r);
        if (no) { stop_tx(); return no; }   /* reglage devenu interdit pendant l'emission : on coupe */
    }
    return cc1101_apply(r, &s_st[r]) ? NULL : refuse("registres impossibles a calculer pour ce reglage");
}

void ctrl_init(void)
{
    s_lock = xSemaphoreCreateRecursiveMutex();
    if (led_setup()) {
        led_raw(true);   /* allumee des l'init : la carte vit, radio au repos */
        xTaskCreate(led_task, "led", 2048, NULL, 1, NULL);
    }
    cc1101_setup();
    for (int r = 0; r < BOARD_RADIO_COUNT; r++) {
        uint8_t pa = 0x00;
        rf_patable(band_mhz(r), 0, &pa);
        s_st[r] = (cc1101_state_t){ .freq_hz = (uint32_t)RADIOS[r].carrier_khz * 1000, .mod = RF_MOD_CW,
                                    .baud = 1200, .dev_hz = 5157, .dbm = 0, .pa = pa };
    }
#if BOARD_TX_LIMITED
    tx_budget_init(&s_budget, BOARD_TX_MAX_MS, BOARD_TX_HOUR_MS, esp_timer_get_time());
    printf("%s : %d ms par emission, %d ms par heure\n", TX_MARK, BOARD_TX_MAX_MS, BOARD_TX_HOUR_MS);
    /* Sans cette tache, rien ne couperait l'emission : mieux vaut ne pas demarrer. */
    if (xTaskCreate(tx_guard_task, "tx_guard", 3072, NULL, 10, NULL) != pdPASS) abort();
#endif
}

int ctrl_radio_count(void) { return BOARD_RADIO_COUNT; }
const char *ctrl_band_name(int r) { return RADIOS[r].band; }
int ctrl_current(void) { return s_cur; }
const cc1101_state_t *ctrl_state(int r) { return &s_st[r]; }

static const char *ctrl_select_l(const char *band)
{
    for (int r = 0; r < BOARD_RADIO_COUNT; r++)
        if (strcmp(band, RADIOS[r].band) == 0) { if (r != s_cur) stop_tx(); s_cur = r; return NULL; }
    return refuse("radio inconnue : %s", band);
}

static const char *ctrl_set_freq_hz_l(uint32_t hz)
{
    rf_band_t b = band_of(s_cur);
    if (!rf_in_band(hz, &b))
        return refuse("REFUSE : %lu kHz hors de la plage declaree %d a %d kHz de la radio %s",
                      (unsigned long)(hz / 1000), b.low_khz, b.high_khz, RADIOS[s_cur].band);
    s_st[s_cur].freq_hz = hz;
    return reapply(s_cur);
}

static const char *ctrl_set_chan_l(const char *w)
{
    const board_radio_t *R = &RADIOS[s_cur];
#if BOARD_TX_LIMITED
    const int low = TX_BANDS[s_cur].low_khz, high = TX_BANDS[s_cur].high_khz;   /* sinon le bouton mene a un refus d'emettre */
#else
    const int low = R->low_khz, high = R->high_khz;
#endif
    uint32_t khz = strcmp(w, "low") == 0 ? low : strcmp(w, "high") == 0 ? high
                 : strcmp(w, "mid") == 0 ? R->carrier_khz : 0;
    if (!khz) return refuse("chan low | mid | high");
    return ctrl_set_freq_hz(khz * 1000);
}

static const char *ctrl_set_mod_l(const char *n)
{
    if (strcmp(n, "cw") == 0) s_st[s_cur].mod = RF_MOD_CW;
    else if (strcmp(n, "ook") == 0) s_st[s_cur].mod = RF_MOD_OOK;
    else if (strcmp(n, "2fsk") == 0) s_st[s_cur].mod = RF_MOD_2FSK;
    else return refuse("modulation inconnue : %s (cw, ook, 2fsk)", n);
    return reapply(s_cur);
}

static const char *ctrl_set_rate_l(uint32_t baud)
{
    uint8_t e, m;
    if (!rf_datarate_regs(baud, &e, &m)) return refuse("REFUSE : debit %lu hors plage", (unsigned long)baud);
    s_st[s_cur].baud = baud;
    return reapply(s_cur);
}

static const char *ctrl_set_dev_l(uint32_t hz)
{
    uint8_t dv;
    if (!rf_deviation_reg(hz, &dv)) return refuse("REFUSE : deviation %lu Hz hors plage", (unsigned long)hz);
    s_st[s_cur].dev_hz = hz;
    return reapply(s_cur);
}

static const char *ctrl_set_power_l(int dbm)
{
    rf_band_t b = band_of(s_cur);
    if (!rf_power_allowed(dbm, &b)) return refuse("REFUSE : %d dBm au-dela des %d dBm declares", dbm, b.max_dbm);
    uint8_t pa;
    if (!rf_patable(band_mhz(s_cur), dbm, &pa))
        return refuse("REFUSE : %d dBm n'est pas dans la table ; donner une valeur PATABLE brute mesuree", dbm);
    s_st[s_cur].dbm = dbm; s_st[s_cur].pa = pa;
    return reapply(s_cur);
}

static const char *ctrl_set_pa_l(unsigned pa)
{
    if (pa > 0xFF) return refuse("PATABLE : un octet");
#if BOARD_TX_LIMITED && !BOARD_TX_RAW_PA
    return refuse("REFUSE : valeur PATABLE brute reservee a la version de laboratoire");
#endif
    s_st[s_cur].dbm = -128; s_st[s_cur].pa = (uint8_t)pa;
    return reapply(s_cur);
}

static const char *ctrl_set_closein_l(unsigned db)
{
    if (db != 0 && db != 6 && db != 12 && db != 18)
        return refuse("closein 0 | 6 | 12 | 18  (attenuation RX d'entree, dB)");
    s_st[s_cur].close_in = (uint8_t)db;
    return reapply(s_cur);
}

static const char *ctrl_tx_l(bool on)
{
    if (!on) {
        s_st[s_cur].rx = false;
        const bool quiet = stop_tx();
        led_refresh();
        return quiet ? NULL : refuse("ARRET NON CONFIRME : une radio ne repond pas. Dans le doute, debrancher la carte.");
    }
    const char *no = tx_forbidden(s_cur);
    if (no) return no;
#if BOARD_TX_LIMITED
    uint32_t wait_s = 0;
    if (!tx_budget_start(&s_budget, esp_timer_get_time(), &wait_s))
        return refuse("REFUSE : temps d'emission permis atteint, reessayer dans %lu s", (unsigned long)wait_s);
#endif
    for (int r = 0; r < BOARD_RADIO_COUNT; r++) { s_st[r].tx = false; s_st[r].rx = false; }
    s_st[s_cur].tx = true;
    if (!cc1101_apply(s_cur, &s_st[s_cur])) { stop_tx(); return refuse("emission impossible"); }
    led_refresh();
    return NULL;
}

static const char *ctrl_rx_l(bool on)
{
    stop_tx();
    s_st[s_cur].rx = on;
    if (on) { if (!cc1101_apply(s_cur, &s_st[s_cur])) { s_st[s_cur].rx = false; return refuse("ecoute impossible"); } }
    else cc1101_idle(s_cur);
    led_refresh();
    return NULL;
}

/* Duree d'une emission annoncee a la page ; 0 : sans limite. */
#if BOARD_TX_LIMITED
#define TX_MAX_MS BOARD_TX_MAX_MS
#else
#define TX_MAX_MS 0
#endif

static size_t ctrl_state_json_l(char *out, size_t sz)
{
    static const char *M[] = { "cw", "ook", "2fsk" };
    size_t n = snprintf(out, sz, "{\"current\":\"%s\",\"version\":\"%s\",\"tx_max_ms\":%d,\"radios\":[", RADIOS[s_cur].band, APP_VERSION, TX_MAX_MS);
    for (int r = 0; r < BOARD_RADIO_COUNT; r++) {
        uint8_t p, v;
        bool present = cc1101_present(r, &p, &v);
        const cc1101_state_t *s = &s_st[r];
        n += snprintf(out + n, sz > n ? sz - n : 0,
            "%s{\"band\":\"%s\",\"present\":%s,\"partnum\":%u,\"version\":%u,\"low_khz\":%d,\"high_khz\":%d,"
            "\"carrier_khz\":%d,\"max_dbm\":%d,\"freq_khz\":%lu,\"mod\":\"%s\",\"baud\":%lu,\"dev_hz\":%lu,"
            "\"dbm\":%d,\"pa\":%u,\"close_in\":%u,\"tx\":%s,\"rx\":%s,\"marc\":%u,\"rssi\":%d}",
            r ? "," : "", RADIOS[r].band, present ? "true" : "false", p, v,
            RADIOS[r].low_khz, RADIOS[r].high_khz, RADIOS[r].carrier_khz, RADIOS[r].max_dbm,
            (unsigned long)(s->freq_hz / 1000), M[s->mod], (unsigned long)s->baud, (unsigned long)s->dev_hz,
            s->dbm, s->pa, s->close_in, s->tx ? "true" : "false", s->rx ? "true" : "false",
            cc1101_marcstate(r), s->rx ? cc1101_rssi_dbm(r) : 0);
    }
    n += snprintf(out + n, sz > n ? sz - n : 0, "]}");
    return n;
}

/* Attend que la MARCSTATE atteigne l'etat vise (calibration, PLL), au plus ms. */
static uint8_t wait_marc(int r, uint8_t want, int ms)
{
    uint8_t m = cc1101_marcstate(r);
    for (int i = 0; i < ms / 5 && m != want; i++) { vTaskDelay(pdMS_TO_TICKS(5)); m = cc1101_marcstate(r); }
    return m;
}

static int ctrl_selftest_l(ctrl_check_cb_t cb, void *arg)
{
    int fail = 0;
#define CHECK(cond, label) do { bool _c = (cond); cb(RADIOS[r].band, label, _c ? CTRL_CHECK_PASS : CTRL_CHECK_FAIL, arg); if (!_c) fail++; } while (0)
    for (int r = 0; r < BOARD_RADIO_COUNT; r++) {
        s_cur = r;
        uint8_t p, v;
        /* Reglages connus pendant l'essai, rendus ensuite : sur la bande basse ou en OOK rapide, l'image client refuse
         * d'emettre, et l'auto-test annoncait une panne sur une carte saine. */
        const cc1101_state_t kept = s_st[r];
        s_st[r].freq_hz = (uint32_t)RADIOS[r].carrier_khz * 1000;
        s_st[r].mod = RF_MOD_CW;
        CHECK(cc1101_present(r, &p, &v) && v != 0x00, "CC1101 present");
        ctrl_tx(false);
        CHECK(wait_marc(r, 0x01, 100) == 0x01, "repos, MARCSTATE 0x01");
        const bool started = ctrl_tx(true) == NULL;
#if BOARD_TX_LIMITED
        uint32_t wait_s = 0;
        if (!started && !tx_budget_ready(&s_budget, esp_timer_get_time(), &wait_s))
            cb(RADIOS[r].band, "emission : temps permis atteint, a verifier plus tard", CTRL_CHECK_SKIPPED, arg);
        else
#endif
        CHECK(started && wait_marc(r, 0x13, 200) == 0x13, "emission, MARCSTATE 0x13");
        ctrl_tx(false);
        ctrl_rx(true);
        CHECK(wait_marc(r, 0x0D, 200) == 0x0D, "ecoute, MARCSTATE 0x0D");
        int rssi = cc1101_rssi_dbm(r);
        CHECK(rssi < 0 && rssi > -140, "RSSI lisible");
        ctrl_rx(false);
        CHECK(ctrl_set_freq_hz(100000u * 1000u) != NULL, "frequence hors plage refusee");
        CHECK(ctrl_set_power(30) != NULL, "puissance au-dela du declare refusee");
        s_st[r] = kept; s_st[r].tx = s_st[r].rx = false;
    }
    s_cur = 0;
    return fail;
#undef CHECK
}


/* --- Enrobages verrouilles : point d'entree public de chaque reglage. --- */
const char *ctrl_select(const char *band)
{ CTRL_LOCK(); const char * r = ctrl_select_l(band); CTRL_UNLOCK(); return r; }
const char *ctrl_set_freq_hz(uint32_t hz)
{ CTRL_LOCK(); const char * r = ctrl_set_freq_hz_l(hz); CTRL_UNLOCK(); return r; }
const char *ctrl_set_chan(const char *w)
{ CTRL_LOCK(); const char * r = ctrl_set_chan_l(w); CTRL_UNLOCK(); return r; }
const char *ctrl_set_mod(const char *n)
{ CTRL_LOCK(); const char * r = ctrl_set_mod_l(n); CTRL_UNLOCK(); return r; }
const char *ctrl_set_rate(uint32_t baud)
{ CTRL_LOCK(); const char * r = ctrl_set_rate_l(baud); CTRL_UNLOCK(); return r; }
const char *ctrl_set_dev(uint32_t hz)
{ CTRL_LOCK(); const char * r = ctrl_set_dev_l(hz); CTRL_UNLOCK(); return r; }
const char *ctrl_set_power(int dbm)
{ CTRL_LOCK(); const char * r = ctrl_set_power_l(dbm); CTRL_UNLOCK(); return r; }
const char *ctrl_set_pa(unsigned pa)
{ CTRL_LOCK(); const char * r = ctrl_set_pa_l(pa); CTRL_UNLOCK(); return r; }
const char *ctrl_set_closein(unsigned db)
{ CTRL_LOCK(); const char * r = ctrl_set_closein_l(db); CTRL_UNLOCK(); return r; }
const char *ctrl_tx(bool on)
{ CTRL_LOCK(); const char * r = ctrl_tx_l(on); CTRL_UNLOCK(); return r; }
const char *ctrl_rx(bool on)
{ CTRL_LOCK(); const char * r = ctrl_rx_l(on); CTRL_UNLOCK(); return r; }
int ctrl_selftest(ctrl_check_cb_t cb, void *arg)
{ CTRL_LOCK(); int r = ctrl_selftest_l(cb, arg); CTRL_UNLOCK(); return r; }
/* Lectures directes, sous le meme verrou : deux acces SPI simultanes a une puce rendent une erreur. */
bool ctrl_present(int r, uint8_t *p, uint8_t *v)
{ CTRL_LOCK(); bool ok = cc1101_present(r, p, v); CTRL_UNLOCK(); return ok; }
uint8_t ctrl_marcstate(int r)
{ CTRL_LOCK(); uint8_t m = cc1101_marcstate(r); CTRL_UNLOCK(); return m; }
int ctrl_rssi_dbm(int r)
{ CTRL_LOCK(); int d = cc1101_rssi_dbm(r); CTRL_UNLOCK(); return d; }
uint8_t ctrl_read_reg(int r, uint8_t a)
{ CTRL_LOCK(); uint8_t x = cc1101_read(r, a); CTRL_UNLOCK(); return x; }
size_t ctrl_state_json(char *out, size_t sz)
{ CTRL_LOCK(); size_t r = ctrl_state_json_l(out, sz); CTRL_UNLOCK(); return r; }
