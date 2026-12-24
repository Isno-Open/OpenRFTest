/* L'APPLICATION des limites de l'image client : ctrl.c tourne ici en vrai, face a une fausse radio et une horloge
 * simulee. Avant cet essai, retirer un appel de controle dans ctrl.c laissait tout au vert. */
#include <setjmp.h>
#include <stdio.h>
#include <string.h>
#define APP_VERSION "essai"
#include "../main/ctrl.c"

static int64_t now_us;
int lock_depth;
static bool started;             /* apres ctrl_init : plus aucun acces sans verrou */
static int unlocked;
#define TOUCH() do { if (started && lock_depth <= 0) unlocked++; } while (0)
static jmp_buf guard_out;
static int guard_left;           /* passes restantes de la vraie boucle de la garde */
static uint8_t marc[BOARD_RADIO_COUNT];
static int lost;                 /* arrets que la puce n'entendra pas */
static bool guard_created;
static int fails;
#define OK(c, m) do { if (!(c)) { printf("ECHEC %s (ligne %d)\n", m, __LINE__); fails++; } } while (0)

int64_t esp_timer_get_time(void) { return now_us; }
void vTaskDelay(int ms) { now_us += ms * 1000LL; if (guard_left && --guard_left == 0) longjmp(guard_out, 1); }
int xTaskCreate(void (*fn)(void *), const char *n, int s, void *a, int p, void *o)
{ (void)n; (void)s; (void)a; (void)p; (void)o; if (fn == tx_guard_task) guard_created = true; return pdPASS; }
int cc1101_setup(void) { memset(marc, 1, sizeof marc); return 0; }
bool cc1101_present(int r, uint8_t *p, uint8_t *v) { TOUCH(); (void)r; *p = 0; *v = 0x14; return true; }
bool cc1101_idle(int r) { TOUCH(); if (lost > 0) { lost--; return false; } marc[r] = 1; return true; }
uint8_t cc1101_marcstate(int r) { TOUCH(); return marc[r]; }
int cc1101_rssi_dbm(int r) { TOUCH(); (void)r; return -90; }
uint8_t cc1101_read(int r, uint8_t a) { TOUCH(); (void)r; return a; }
bool cc1101_apply(int r, const cc1101_state_t *st)
{ TOUCH(); for (int o = 0; o < BOARD_RADIO_COUNT; o++) marc[o] = 1; marc[r] = st->tx ? 0x13 : st->rx ? 0x0D : 1; return true; }

static bool on_air(void) { for (int r = 0; r < BOARD_RADIO_COUNT; r++) if (marc[r] == 0x13) return true; return false; }
/* Fait tourner la VRAIE tache de garde, pas seulement sa passe : une boucle vide doit se voir. */
static void run_ms(int ms)
{
    const int64_t end = now_us + ms * 1000LL;
    guard_left = ms / GUARD_MS + 1;
    if (setjmp(guard_out) == 0) tx_guard_task(NULL);
    guard_left = 0;
    if (now_us < end) now_us = end;
}
static void rest(void) { ctrl_tx(false); ctrl_select("868"); ctrl_set_mod("cw"); ctrl_set_freq_hz(868350000); run_ms(3600 * 1000); }
static int last_fail;
static bool not_checked;
static void seen(const char *radio, const char *label, ctrl_check_t res, void *arg)
{ (void)radio; (void)arg; (void)label; if (res == CTRL_CHECK_FAIL) last_fail++; if (res == CTRL_CHECK_SKIPPED) not_checked = true; }

int main(void)
{
    ctrl_init();
    started = true;
    OK(guard_created, "la garde est creee");
    rest();

    OK(ctrl_tx(true) == NULL && on_air(), "une emission permise part");
    run_ms(BOARD_TX_MAX_MS - 200); OK(on_air(), "elle dure");
    run_ms(400); OK(!on_air(), "elle s'arrete seule a la duree permise");

    rest(); int granted = 0;
    for (int i = 0; i < 40; i++) { if (ctrl_tx(true) == NULL) granted++; run_ms(BOARD_TX_MAX_MS + 100); }
    OK(granted > 0 && granted <= BOARD_TX_HOUR_MS / BOARD_TX_MAX_MS, "le temps par heure est tenu");

    rest(); ctrl_set_freq_hz(864000000); OK(ctrl_tx(true) != NULL && !on_air(), "hors sous-bande : refus");
    rest(); ctrl_tx(true); OK(ctrl_set_freq_hz(864000000) != NULL && !on_air(), "sortie de sous-bande pendant l'emission : coupure");
    rest(); ctrl_set_mod("ook"); ctrl_set_rate(BOARD_TX_MAX_OOK_BAUD); OK(ctrl_tx(true) == NULL, "OOK au debit permis");
    rest(); ctrl_set_mod("ook"); ctrl_set_rate(BOARD_TX_MAX_BAUD); OK(ctrl_tx(true) != NULL, "OOK trop rapide : refus");
    rest(); ctrl_set_mod("2fsk"); ctrl_set_rate(BOARD_TX_MAX_BAUD); ctrl_set_dev(19040); OK(ctrl_tx(true) == NULL, "io-homecontrol permis");
    rest(); ctrl_set_mod("2fsk"); ctrl_set_dev(47000); OK(ctrl_tx(true) != NULL, "deviation trop large : refus");
    ctrl_set_dev(5157);
    OK(ctrl_set_pa(0xC0) != NULL, "PATABLE brute refusee");
    ctrl_select("433");   /* 10 dBm est dans la table, mais au-dela des 8 dBm declares en 433 */
    { const char *no = ctrl_set_power(10); OK(no && strstr(no, "declares"), "puissance au-dela du declare refusee"); }
    rest(); ctrl_set_chan("low"); OK(ctrl_tx(true) == NULL, "le bas de bande propose est emissible");
    rest(); ctrl_set_chan("high"); OK(ctrl_tx(true) == NULL, "le haut de bande propose est emissible");

    rest(); ctrl_tx(true); ctrl_select("433"); OK(!on_air(), "changer de radio coupe");
    rest(); ctrl_tx(true); ctrl_rx(true); OK(!on_air() && marc[s_cur] == 0x0D, "ecouter coupe");
    rest(); ctrl_tx(true); lost = 2; OK(ctrl_tx(false) != NULL, "un arret non confirme se dit"); OK(on_air(), "(temoin : la puce n'a pas entendu)"); run_ms(1100); OK(!on_air(), "un arret perdu est rattrape");
    rest(); ctrl_tx(true); lost = 2; ctrl_select("433"); OK(on_air(), "(temoin)"); ctrl_tx(false); OK(!on_air(), "« tx off » arrete aussi l'autre radio, meme dite au repos");

    rest(); ctrl_set_freq_hz(864000000); ctrl_set_mod("ook"); last_fail = 0; not_checked = false;
    OK(ctrl_selftest(seen, NULL) == 0 && last_fail == 0 && !not_checked, "auto-test sain quels que soient les reglages");
    OK(ctrl_state(0)->mod == RF_MOD_OOK || ctrl_state(1)->mod == RF_MOD_OOK, "auto-test : reglages rendus");
    rest(); while (ctrl_tx(true) == NULL) run_ms(BOARD_TX_MAX_MS + 100);
    not_checked = false; OK(ctrl_selftest(seen, NULL) == 0 && not_checked, "temps epuise : « non verifiee », pas une panne");

    rest(); ctrl_set_mod("2fsk"); s_st[s_cur].baud = BOARD_TX_MAX_BAUD + 1; OK(ctrl_tx(true) != NULL, "debit au-dela du permis en 2-FSK : refus");
    s_st[s_cur].baud = 1200;
    uint8_t p, v; char json[2048];
    ctrl_present(0, &p, &v); ctrl_marcstate(0); ctrl_rssi_dbm(0); ctrl_read_reg(0, 0); ctrl_state_json(json, sizeof json);
    OK(unlocked == 0 && lock_depth == 0, "toute radio se touche verrou pris");

    printf(fails ? "%d echec(s)\n" : "ctrl : tout est bon\n", fails);
    return fails != 0;
}
