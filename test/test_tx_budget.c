/* Le temps d'emission de l'image client : jamais plus que permis, quoi que fasse l'utilisateur. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include "tx_budget.h"

#define SEC 1000000LL
#define HOUR 3600

int main(void)
{
    static unsigned char on[4 * HOUR * 10];   /* par dixieme de seconde */
    tx_budget_t b;
    uint32_t wait = 0;
    tx_budget_init(&b, 5000, 36000, 0);
    const int64_t step = SEC / 10;
    const int n = (int)sizeof on;
    /* Le pire utilisateur : il redemande l'emission a chaque dixieme de seconde. */
    for (int i = 0; i < n; i++) {
        if (tx_budget_expired(&b, i * step)) tx_budget_stop(&b, i * step);
        tx_budget_start(&b, i * step, &wait);
        on[i] = b.on;
    }
    int sum = 0, worst = 0, run = 0, longest = 0;
    for (int i = 0; i < n; i++) {
        sum += on[i]; if (i >= HOUR * 10) sum -= on[i - HOUR * 10];
        if (sum > worst) worst = sum;
        run = on[i] ? run + 1 : 0; if (run > longest) longest = run;
    }
    assert(worst > 200 && worst <= 360);   /* 36 s par heure glissante, et l'image reste utilisable */
    /* Redemander pendant l'emission ne la prolonge pas. */
    tx_budget_init(&b, 5000, 36000, 0);
    for (int i = 0; i < 50; i++) { assert(tx_budget_start(&b, i * step, &wait)); assert(!tx_budget_expired(&b, i * step)); }
    assert(tx_budget_expired(&b, 5 * SEC));
    tx_budget_stop(&b, 5 * SEC); assert(!tx_budget_expired(&b, 60 * SEC));
    /* Epuise : refuse, et l'attente annoncee est la bonne. */
    int64_t t = 5 * SEC;
    while (tx_budget_start(&b, t, &wait)) { t += 5 * SEC; tx_budget_stop(&b, t); }
    assert(wait > 0 && !tx_budget_start(&b, t + (wait - 2) * SEC, NULL) && tx_budget_start(&b, t + wait * SEC, NULL));
    printf("pire heure %d,%d s sur 36, attente %u s apres epuisement\n", worst / 10, worst % 10, (unsigned)wait);
    return 0;
}
