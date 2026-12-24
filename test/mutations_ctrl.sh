#!/usr/bin/env bash
# Retire un a un les appels qui appliquent les limites, dans une COPIE de ctrl.c : l'essai doit echouer a chaque fois.
set -uo pipefail
cd "$(dirname "$0")/.."; HDR=$1; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
mkdir -p "$T/main" "$T/test"; cp main/*.[ch] "$T/main/"; cp test/test_ctrl.c "$T/test/"; cp -r test/shim "$T/test/"
MUT=(
  's/if \(xTaskCreate\(tx_guard_task.*abort\(\);//'
  's/if \(tx_budget_expired\(&s_budget, esp_timer_get_time\(\)\)\) stop_tx\(\);//'
  's/if \(!s_st\[r\]\.tx && cc1101_marcstate\(r\) == MARC_TX\) cc1101_idle\(r\);/;/'
  's/if \(!s_st\[r\]\.rx\) cc1101_idle\(r\);.*//'
  's/if \(khz < \(uint32_t\)TX_BANDS.*$/if (0)/'
  's/s_st\[r\]\.baud > BOARD_TX_MAX_OOK_BAUD/0/'
  's/s_st\[r\]\.dev_hz > BOARD_TX_MAX_DEV_HZ/0/'
  's/if \(no\) return no;//'
  's/if \(no\) \{ stop_tx\(\); return no; \}/(void)no;/'
  's/if \(!tx_budget_start\(&s_budget, esp_timer_get_time\(\), &wait_s\)\)/tx_budget_start(\&s_budget, esp_timer_get_time(), \&wait_s); if (0)/'
  's/if \(r != s_cur\) stop_tx\(\);//'
  's/return refuse\("REFUSE : valeur PATABLE.*$//'
  's/if \(!rf_power_allowed\(dbm, &b\)\)/if (0)/'
  's/s_st\[r\]\.mod = RF_MOD_CW;$//'
)
survived=0; n=0
for m in "${MUT[@]}"; do
  n=$((n+1)); sed -E "$m" main/ctrl.c > "$T/main/ctrl.c"
  if cmp -s main/ctrl.c "$T/main/ctrl.c"; then echo "SANS EFFET : $m"; survived=1; continue; fi
  if cc -w -I"$T/main" -I"$T/test/shim" -I"$HDR" "$T/main/rf_regs.c" "$T/main/tx_budget.c" "$T/test/test_ctrl.c" -lm -o "$T/x" 2>"$T/e"; then
    timeout 20 "$T/x" >/dev/null 2>&1 && { echo "SURVIT : $m"; survived=1; }
  else echo "NE COMPILE PAS : $m"; head -3 "$T/e"; survived=1; fi
done
[ $survived = 0 ] && echo "$n/$n detectees"
exit $survived
