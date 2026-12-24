/*
 * tx_budget : le temps d'emission permis, en unite pure (essayee sur poste, test/test_tx_budget.c).
 *
 * Un seau qui se vide : chaque milliseconde emise le remplit, il se vide en continu. Il tient la MOITIE du temps permis
 * par heure et se vide de l'autre moitie en une heure : sur n'importe quelle heure glissante, on n'emet donc jamais plus
 * que le total, meme en partant d'un seau vide.
 */
#ifndef TX_BUDGET_H
#define TX_BUDGET_H
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t max_ms, hour_ms;   /* une emission ; le total permis sur une heure */
    int64_t spent_us;           /* contenu du seau */
    int64_t seen_us;            /* dernier calcul */
    int64_t started_us;         /* debut de l'emission commandee */
    bool on;
} tx_budget_t;

void tx_budget_init(tx_budget_t *b, uint32_t max_ms, uint32_t hour_ms, int64_t now_us);
/* Commence une emission si le seau peut contenir une emission entiere. Sinon false, et *wait_s dit l'attente. */
bool tx_budget_start(tx_budget_t *b, int64_t now_us, uint32_t *wait_s);
/* Le seau peut-il contenir une emission de plus ? Sans la commencer. */
bool tx_budget_ready(tx_budget_t *b, int64_t now_us, uint32_t *wait_s);
void tx_budget_stop(tx_budget_t *b, int64_t now_us);
/* true : la duree permise est atteinte, il faut couper. */
bool tx_budget_expired(tx_budget_t *b, int64_t now_us);
#endif
