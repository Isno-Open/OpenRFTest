#!/usr/bin/env bash
# Les temoins d'OpenRFTest, sur poste, sans materiel ni docker : les registres
# recalcules contre des valeurs connues, le nom et le mot de passe du reseau,
# et le generateur d'en-tete sur les deux cartes.
set -uo pipefail
cd "$(dirname "$0")/.."
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
FAIL=0
essai() {
  local nom=$1; shift
  if cc -Wall -Wextra -Werror -Imain "$@" "test/test_$nom.c" -lm -o "$T/$nom" 2>"$T/err" && "$T/$nom" >"$T/out" 2>&1; then
    echo "ok    $nom  $(tail -1 "$T/out")"
  else
    echo "ECHEC $nom"; sed 's/^/      /' "$T/err" "$T/out" 2>/dev/null | head -12; FAIL=1
  fi
}
essai rf_regs main/rf_regs.c
essai ap main/ap.c
essai tx_budget main/tx_budget.c
# ctrl.c execute en vrai avec les limites de l'image client, face a une fausse radio.
mkdir -p "$T/client"
python3 tools/gen_board.py boards/isno-super.json "$T/client/board_pins.h" variants/client.json || FAIL=1
essai ctrl -Itest/shim -I"$T/client" main/rf_regs.c main/tx_budget.c
essai cc1101 -Itest/shim -I"$T/client" main/rf_regs.c
# Chaque appel de controle retire de ctrl.c, de cc1101.c ou de tx_budget.c doit faire echouer un essai.
if test/mutations.sh "$T/client" >"$T/mut" 2>&1; then echo "ok    mutations  $(tail -1 "$T/mut")"; else echo "ECHEC mutations"; sed 's/^/      /' "$T/mut"; FAIL=1; fi
python3 test/test_check_image.py || FAIL=1
for b in boards/*.json; do
  if python3 tools/gen_board.py "$b" "$T/h.h" && grep -q BOARD_RADIOS_INIT "$T/h.h"; then echo "ok    en-tete $(basename "$b")"; else echo "ECHEC en-tete $b"; FAIL=1; fi
done
# Le generateur doit REFUSER une carte dont les radios ne partagent pas le bus.
python3 - "$T/mut.json" <<'PY'
import json,sys
d=json.load(open('boards/isno-super.json')); d['radios'][1]['pins']['sck']=40
json.dump(d,open(sys.argv[1],'w'))
PY
if python3 tools/gen_board.py "$T/mut.json" "$T/m.h" 2>/dev/null; then echo "ECHEC le generateur accepte deux bus SPI"; FAIL=1; else echo "ok    le generateur refuse deux bus SPI"; fi
# L'image client : limites presentes, et une carte dont une radio n'a pas de sous-bande est refusee.
if python3 tools/gen_board.py boards/isno-super.json "$T/c.h" variants/client.json && grep -q 'BOARD_TX_LIMITED *1' "$T/c.h" && grep -q 'BOARD_TX_LIMITED *0' "$T/h.h"; then echo "ok    limites de l'image client"; else echo "ECHEC limites de l'image client"; FAIL=1; fi
for m in "d['tx_bands_khz'].pop('868')" "d['tx_bands_khz']['868'].update(high=871000)" "d.pop('max_tx_ms')" \
         "d.update(max_tx_ms=18000)" "d.update(max_tx_ms_per_hour=3600000)" "d.update(max_baud=500000)" "d.update(max_ook_baud=38400)" \
         "d.update(max_dev_hz=47000)" "d.update(raw_pa=True)" "d['tx_bands_khz']['868'].update(low=863000)" "d['tx_bands_khz']['868'].update(high=869000)"; do
  python3 -c "import json,sys;d=json.load(open('variants/client.json'));$m;json.dump(d,open(sys.argv[1],'w'))" "$T/v.json"
  if python3 tools/gen_board.py boards/isno-super.json "$T/m.h" "$T/v.json" 2>/dev/null; then echo "ECHEC le generateur accepte : $m"; FAIL=1; else echo "ok    le generateur refuse : $m"; fi
done
exit $FAIL
