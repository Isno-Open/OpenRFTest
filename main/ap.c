#include "ap.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

/* Ni 0 ni O, ni 1 ni I ni l : le mot de passe se lit et se recopie a la main. */
static const char ALPHABET[] = "23456789abcdefghjkmnpqrstuvwxyz";   /* 31 symboles */

void ap_password_from_random(const unsigned char rnd[AP_PASSWORD_LEN], char *out, size_t sz)
{
    size_t n = sizeof ALPHABET - 1;
    size_t i = 0;
    for (; i < AP_PASSWORD_LEN && i + 1 < sz; i++) out[i] = ALPHABET[rnd[i] % n];
    out[i] = 0;
}

bool ap_ssid_build(const unsigned char mac[6], const char *slug, char *out, size_t sz)
{
    int n = snprintf(out, sz, "OpenRFTest-%s-%02X%02X", slug, mac[4], mac[5]);
    return n > 0 && (size_t)n < sz;
}

bool ap_host_ok(const char *host)
{
    size_t n = strcspn(host, ":");   /* le port est libre */
    if (n == 0) return false;
    static const char *const NAMES[] = { AP_HOST_NAME, AP_HOST_NAME ".local" };
    for (size_t i = 0; i < sizeof NAMES / sizeof NAMES[0]; i++)
        if (strlen(NAMES[i]) == n && strncasecmp(host, NAMES[i], n) == 0) return true;
    return strspn(host, "0123456789.") == n;
}

#ifdef ESP_PLATFORM
#include "board_pins.h"
#include "esp_timer.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_wifi.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "mdns.h"

static const char *TAG = "ap";
static char s_sta_ip[16] = "";

static bool password_get_or_create(char *out, size_t sz)
{
    nvs_handle_t h;
    if (nvs_open("openrftest", NVS_READWRITE, &h) != ESP_OK) return false;
    size_t len = sz;
    if (nvs_get_str(h, "ap_pw", out, &len) == ESP_OK && strlen(out) == AP_PASSWORD_LEN) { nvs_close(h); return true; }
    unsigned char rnd[AP_PASSWORD_LEN];
    esp_fill_random(rnd, sizeof rnd);   /* apres esp_wifi_init : alea materiel */
    ap_password_from_random(rnd, out, sz);
    bool ok = nvs_set_str(h, "ap_pw", out) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}

/* --- identifiants station (LAN) en NVS, pour le pilotage reseau a distance --- */
static bool sta_creds_get(char *ssid, size_t ss, char *pass, size_t ps)
{
    nvs_handle_t h;
    if (nvs_open("openrftest", NVS_READONLY, &h) != ESP_OK) return false;
    size_t a = ss, b = ps;
    bool ok = nvs_get_str(h, "sta_ssid", ssid, &a) == ESP_OK && ssid[0]
           && nvs_get_str(h, "sta_pass", pass, &b) == ESP_OK;
    nvs_close(h);
    return ok;
}

#if BOARD_TX_LIMITED
/* Image client seulement : l'image complete, qui emet sans limite, ne rejoint un reseau que si on le lui demande.
 * Le Wi-Fi que le launcher ISNO a deja recu du proprietaire et depose pour les firmwares qu'il lance (contrat :
 * isno-launcher, isno_core/wifi_share.h). Lu a chaque demarrage, jamais recopie ; un reseau saisi ici prime. */
static bool launcher_creds_get(char *ssid, size_t ss, char *pass, size_t ps)
{
    nvs_handle_t h;
    if (nvs_open("isno_wifi", NVS_READONLY, &h) != ESP_OK) return false;
    size_t a = ss, b = ps;
    bool ok = nvs_get_str(h, "ssid", ssid, &a) == ESP_OK && ssid[0]
           && nvs_get_str(h, "pass", pass, &b) == ESP_OK && (pass[0] == 0 || strlen(pass) >= 8);
    nvs_close(h);
    return ok;
}
#endif

bool ap_sta_set_creds(const char *ssid, const char *pass)
{
    nvs_handle_t h;
    if (nvs_open("openrftest", NVS_READWRITE, &h) != ESP_OK) return false;
    bool ok = nvs_set_str(h, "sta_ssid", ssid) == ESP_OK
           && nvs_set_str(h, "sta_pass", pass) == ESP_OK
           && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}

void ap_sta_clear_creds(void)
{
    nvs_handle_t h;
    if (nvs_open("openrftest", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_erase_key(h, "sta_ssid");
    nvs_erase_key(h, "sta_pass");
    nvs_commit(h);
    nvs_close(h);
}

const char *ap_sta_ip(void) { return s_sta_ip; }

/* Reconnexion espacee, de 1 s a 60 s, et suspendue tant que quelqu'un est sur le point d'acces : la station cherche le
 * reseau avec la meme radio, et une recherche sans fin rendrait injoignable le seul recours quand la box a change. */
static esp_timer_handle_t s_retry;
static int s_retry_s = 1;

static void retry_cb(void *arg)
{
    (void)arg;
    wifi_sta_list_t guests;
    if (esp_wifi_ap_get_sta_list(&guests) == ESP_OK && guests.num > 0) esp_timer_start_once(s_retry, 10 * 1000000LL);
    else esp_wifi_connect();
}

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        s_sta_ip[0] = 0;
        esp_timer_start_once(s_retry, s_retry_s * 1000000LL);
        s_retry_s = s_retry_s >= 30 ? 60 : s_retry_s * 2;
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = data;
        s_retry_s = 1;
        snprintf(s_sta_ip, sizeof s_sta_ip, IPSTR, IP2STR(&e->ip_info.ip));
        ESP_LOGW(TAG, "station connectee, IP LAN : %s  (API : http://%s/)", s_sta_ip, s_sta_ip);
    }
}

bool ap_start(const char *slug)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) { nvs_flash_erase(); err = nvs_flash_init(); }
    if (err != ESP_OK) return false;
    if (esp_netif_init() != ESP_OK) return false;
    if (esp_event_loop_create_default() != ESP_OK) return false;

    char sta_ssid[33] = {0}, sta_pass[65] = {0};
    bool have_sta = sta_creds_get(sta_ssid, sizeof sta_ssid, sta_pass, sizeof sta_pass);
#if BOARD_TX_LIMITED
    if (!have_sta) have_sta = launcher_creds_get(sta_ssid, sizeof sta_ssid, sta_pass, sizeof sta_pass);
#endif

    /* AP toujours ; si des identifiants station sont ranges, APSTA pour rejoindre
     * le LAN sans perdre le point d'acces. L'AP suit alors le canal de la station
     * (une seule radio), ce qui est normal et fonctionne. */
    esp_netif_create_default_wifi_ap();
    if (have_sta) {
        esp_netif_set_hostname(esp_netif_create_default_wifi_sta(), AP_HOST_NAME);
        if (mdns_init() == ESP_OK && mdns_hostname_set(AP_HOST_NAME) == ESP_OK)
            mdns_service_add("OpenRFTest", "_http", "_tcp", 80, NULL, 0);
    }
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    if (esp_wifi_init(&cfg) != ESP_OK) return false;
    if (esp_wifi_set_mode(have_sta ? WIFI_MODE_APSTA : WIFI_MODE_AP) != ESP_OK) return false;

    static char pw[AP_PASSWORD_LEN + 1], ssid[33];
    if (!password_get_or_create(pw, sizeof pw)) { ESP_LOGE(TAG, "pas de mot de passe : point d'acces NON leve"); return false; }
    unsigned char mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    if (!ap_ssid_build(mac, slug, ssid, sizeof ssid)) return false;

    wifi_config_t wc = {0};
    strncpy((char *)wc.ap.ssid, ssid, sizeof wc.ap.ssid - 1);
    wc.ap.ssid_len = strlen(ssid);
    strncpy((char *)wc.ap.password, pw, sizeof wc.ap.password - 1);
    wc.ap.max_connection = 4;
    wc.ap.authmode = WIFI_AUTH_WPA2_PSK;
    if (esp_wifi_set_config(WIFI_IF_AP, &wc) != ESP_OK) return false;

    if (have_sta) {
        wifi_config_t sc = {0};
        memcpy(sc.sta.ssid, sta_ssid, strlen(sta_ssid));         /* 32 et 64 octets permis, sans zero final */
        memcpy(sc.sta.password, sta_pass, strlen(sta_pass));
        const esp_timer_create_args_t t = { .callback = retry_cb, .name = "sta_retry" };
        if (esp_wifi_set_config(WIFI_IF_STA, &sc) == ESP_OK && esp_timer_create(&t, &s_retry) == ESP_OK) {
            esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL, NULL);
            esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi, NULL, NULL);
        } else ESP_LOGE(TAG, "reglage du reseau refuse : point d'acces seul");   /* il doit demarrer quoi qu'il arrive */
    }
    if (esp_wifi_start() != ESP_OK) return false;
    ESP_LOGW(TAG, "point d'acces : %s", ssid);
    ESP_LOGW(TAG, "mot de passe  : %s", pw);
    ESP_LOGW(TAG, "page          : http://192.168.4.1/");
    if (have_sta) ESP_LOGW(TAG, "station : connexion a \"%s\" (IP LAN annoncee a la connexion)", sta_ssid);
    return true;
}
#endif
