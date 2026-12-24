#!/usr/bin/env bash
# Retire un a un les controles qui bornent ou arretent l'emission, dans une COPIE des sources : un essai doit echouer.
set -uo pipefail
cd "$(dirname "$0")/.."; HDR=$1; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
mkdir -p "$T/test"; cp -r test/shim test/test_ctrl.c test/test_cc1101.c "$T/test/"
MUT=(
  'ctrl.c|s/if \(xTaskCreate\(tx_guard_task.*abort\(\);//'
  'ctrl.c|s/tx_guard_pass\(pass\); vTaskDelay/vTaskDelay/'
  'ctrl.c|s/if \(tx_budget_expired\(&s_budget, esp_timer_get_time\(\)\)\) stop_tx\(\);//'
  'ctrl.c|s/if \(!s_st\[r\]\.tx && cc1101_marcstate\(r\) == MARC_TX\) cc1101_idle\(r\);/;/'
  'ctrl.c|s/if \(!s_st\[r\]\.rx\) quiet &= cc1101_idle\(r\);.*//'
  'ctrl.c|s/return quiet \? NULL : refuse/return 1 ? NULL : refuse/'
  'ctrl.c|s/if \(khz < \(uint32_t\)TX_BANDS.*$/if (0)/'
  'ctrl.c|s/s_st\[r\]\.baud > BOARD_TX_MAX_BAUD/0/'
  'ctrl.c|s/s_st\[r\]\.baud > BOARD_TX_MAX_OOK_BAUD/0/'
  'ctrl.c|s/s_st\[r\]\.dev_hz > BOARD_TX_MAX_DEV_HZ/0/'
  'ctrl.c|s/if \(no\) return no;//'
  'ctrl.c|s/if \(no\) \{ stop_tx\(\); return no; \}/(void)no;/'
  'ctrl.c|s/if \(!tx_budget_start\(&s_budget, esp_timer_get_time\(\), &wait_s\)\)/tx_budget_start(\&s_budget, esp_timer_get_time(), \&wait_s); if (0)/'
  'ctrl.c|s/if \(r != s_cur\) stop_tx\(\);//'
  'ctrl.c|s/return refuse\("REFUSE : valeur PATABLE.*$//'
  'ctrl.c|s/if \(!rf_power_allowed\(dbm, &b\)\)/if (0)/'
  'ctrl.c|s/s_st\[r\]\.mod = RF_MOD_CW;$//'
  'ctrl.c|/^static void tx_guard_pass/,/^}/s/CTRL_(LOCK|UNLOCK)\(\);//'
  'ctrl.c|/^const char \*ctrl_tx\(/,/}/s/CTRL_(LOCK|UNLOCK)\(\);//g'
  'cc1101.c|s/^bool cc1101_idle\(int r\)$/bool cc1101_idle(int r) { return r >= 0; }\nbool unused_idle(int r)/'
  'cc1101.c|s/i < 3 \? SIDLE : SRES/SIDLE/'
  'cc1101.c|s/for \(int i = 0; i < 4; i\+\+\) \{/for (int i = 0; i < 1; i++) {/'
  'cc1101.c|s/if \(o != r && !cc1101_idle\(o\).*$/;/'
  'cc1101.c|s/for \(int i = 0; i < 3 && e != ESP_OK; i\+\+\) e = (spi_device_polling_transmit\(s_dev\[r\], &t\));/e = \1; if (e) abort();/'
  'tx_budget.c|s/if \(b->on\) b->spent_us \+= dt;//'
)
survived=0; n=0
for x in "${MUT[@]}"; do
  f=${x%%|*}; m=${x#*|}; n=$((n+1)); rm -rf "$T/main"; mkdir "$T/main"; cp main/*.[ch] "$T/main/"
  sed -E "$m" "main/$f" > "$T/main/$f"
  if cmp -s "main/$f" "$T/main/$f"; then echo "SANS EFFET : $x"; survived=1; continue; fi
  I=(-w -I"$T/main" -I"$T/test/shim" -I"$HDR"); caught=0
  for t in ctrl cc1101; do
    src=("$T/main/rf_regs.c" "$T/test/test_$t.c"); [ $t = ctrl ] && src+=("$T/main/tx_budget.c")
    if ! cc "${I[@]}" "${src[@]}" -lm -o "$T/x" 2>"$T/e"; then echo "NE COMPILE PAS : $x"; head -3 "$T/e"; survived=1; continue; fi
    (ulimit -c 0; timeout 20 "$T/x") >/dev/null 2>&1 || caught=1
  done
  [ $caught = 1 ] || { echo "SURVIT : $x"; survived=1; }
done
[ $survived = 0 ] && echo "$n/$n detectees"
exit $survived
