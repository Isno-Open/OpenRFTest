/*
 * ap : le point d'acces Wi-Fi du firmware de test, et son mot de passe.
 *
 * Meme regle que le launcher ISNO, pour la meme raison (EN 18031-1, mot de
 * passe non facultatif) : WPA2 obligatoire, mot de passe tire au sort au premier
 * demarrage, range en NVS, affiche sur la console. Jamais de repli ouvert.
 * Nom : « OpenRFTest-<slug>-<4 hex de la MAC> ».
 */
#ifndef AP_H
#define AP_H
#include <stdbool.h>
#include <stddef.h>

#define AP_PASSWORD_LEN 12
/* Engendre un mot de passe depuis 12 octets d'alea, sur un alphabet sans
 * caracteres ambigus. Fonction pure, testee sur poste. */
void ap_password_from_random(const unsigned char rnd[AP_PASSWORD_LEN], char *out, size_t sz);
/* Construit le nom du reseau. Fonction pure. */
bool ap_ssid_build(const unsigned char mac[6], const char *slug, char *out, size_t sz);
#define AP_HOST_NAME "openrftest"   /* http://openrftest.local/ sur le reseau du proprietaire */
/* L'en-tete Host d'une requete vise-t-il bien la carte ? Une adresse IPv4, ou son nom. Un site qui ferait pointer son
 * propre nom vers la carte (DNS rebinding) est refuse. Fonction pure. */
bool ap_host_ok(const char *host);
/* Leve le point d'acces. Rend false sans mot de passe. Si des identifiants
 * station sont enregistres (ap_sta_set_creds), leve aussi le mode station
 * (APSTA) pour rejoindre le LAN : l'API web devient joignable sur l'IP du LAN. */
bool ap_start(const char *slug);

/* Identifiants station (LAN), ranges en NVS. Prennent effet au prochain demarrage.
 * Permet de piloter deux cartes a distance par HTTP sur le reseau, pas seulement
 * sur le point d'acces local. Le mot de passe n'est jamais en dur : on provisionne
 * par la console (« wifi <ssid> <pass> »). */
bool ap_sta_set_creds(const char *ssid, const char *pass);
void ap_sta_clear_creds(void);
/* IP station courante, ou "" si non connectee. */
const char *ap_sta_ip(void);
#endif
