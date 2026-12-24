#!/usr/bin/env python3
"""Engendre board_pins.h depuis une declaration de carte.

    python3 tools/gen_board.py boards/isno-super.json build/board_pins.h [variants/client.json]

Meme format que les declarations d'isno-launcher : les broches, les radios et,
par radio, la plage autorisee, la porteuse et la puissance conduite maximale.
Le firmware lit ces valeurs, il n'en connait aucune. Appele par CMake a la
configuration : rien d'engendre n'est commis.
"""
import json, sys

# Plafonds de l'image client. Une variante peut etre plus stricte, jamais plus large : la hausse d'une valeur dans
# variants/client.json ne doit pas passer inapercue. 36 s = 1 % d'une heure (868,0 a 868,6 MHz).
CEILINGS = {"max_tx_ms": 5000, "max_tx_ms_per_hour": 36000, "max_baud": 38400, "max_ook_baud": 9600, "max_dev_hz": 20000}
TX_LEGAL_KHZ = {"433": (433050, 434790), "868": (868000, 868600)}

def limits(d, v):
    """Les limites d'emission d'une variante, verifiees contre la carte. Sans variante : aucune."""
    if v is None:
        return ["#define BOARD_TX_LIMITED    0"]
    missing = [k for k in ("max_tx_ms", "max_tx_ms_per_hour", "max_baud", "max_ook_baud", "max_dev_hz", "raw_pa", "tx_bands_khz") if k not in v]
    if missing:
        raise SystemExit("variante sans %s" % ", ".join(missing))
    if not 0 < v["max_tx_ms"] <= v["max_tx_ms_per_hour"] // 2:
        raise SystemExit("max_tx_ms : positif, et au plus la moitie de max_tx_ms_per_hour")
    for k, top in CEILINGS.items():
        if v[k] > top:
            raise SystemExit("%s : %s au-dela du plafond %s" % (k, v[k], top))
    if v["raw_pa"]:
        raise SystemExit("raw_pa : une valeur PATABLE brute contourne la puissance declaree")
    bands = {b["radio"]: b for b in d["bands_allowed_khz"]}
    rows = []
    for r in d["radios"]:
        t, b = v["tx_bands_khz"].get(r["band"]), bands[r["band"]]
        if t is None:
            raise SystemExit("variante sans sous-bande d'emission pour la radio %s" % r["band"])
        if not b["low"] <= t["low"] <= b["carrier_khz"] <= t["high"] <= b["high"]:
            raise SystemExit("sous-bande %s hors de la plage declaree, ou sans la porteuse" % r["band"])
        low, high = TX_LEGAL_KHZ[r["band"]]
        if not low <= t["low"] < t["high"] <= high:
            raise SystemExit("sous-bande %s hors de %d a %d kHz" % (r["band"], low, high))
        rows.append("{ %d, %d }" % (t["low"], t["high"]))
    return [
        "#define BOARD_TX_LIMITED    1",
        "#define BOARD_TX_MAX_MS     %d" % v["max_tx_ms"],
        "#define BOARD_TX_HOUR_MS    %d" % v["max_tx_ms_per_hour"],
        "#define BOARD_TX_MAX_BAUD   %d" % v["max_baud"],
        "#define BOARD_TX_MAX_OOK_BAUD %d" % v["max_ook_baud"],
        "#define BOARD_TX_MAX_DEV_HZ %d" % v["max_dev_hz"],
        "#define BOARD_TX_RAW_PA     %d" % (1 if v["raw_pa"] else 0),
        "#define BOARD_TX_BANDS_INIT { %s }   /* kHz, bornes incluses, dans l'ordre des radios */" % ", ".join(rows),
    ]

def header(d, variant=None):
    ui = d.get("ui", {})
    radios = d["radios"]
    spi = {(r["pins"]["sck"], r["pins"]["miso"], r["pins"]["mosi"]) for r in radios}
    if len(spi) != 1:
        raise SystemExit("les radios de %s ne partagent pas le meme bus SPI" % d["id"])
    bands = {b["radio"]: b for b in d["bands_allowed_khz"]}
    for r in radios:
        if r["band"] not in bands:
            raise SystemExit("radio %s sans plage declaree dans %s" % (r["band"], d["id"]))
    L = [
        "/* ENGENDRE par tools/gen_board.py depuis boards/%s.json. Ne pas modifier. */" % d["id"],
        "#ifndef OPENRFTEST_BOARD_PINS_H",
        "#define OPENRFTEST_BOARD_PINS_H",
        "",
        '#define BOARD_ID            "%s"' % d["id"],
        '#define BOARD_NAME          "%s"' % d["name"],
        '#define BOARD_AP_SLUG       "%s"' % d.get("ap_slug", d["id"]),
        "#define BOARD_PIN_BUTTON    %d" % ui.get("button", -1),
        "#define BOARD_PIN_LED       %d" % ui.get("led", -1),
        "#define BOARD_LED_ACTIVE_HIGH %d" % (1 if ui.get("led_active_high", True) else 0),
        # LED RGB declaree (Super v1.1) : -1 partout sinon, et le firmware garde la LED simple.
        "#define BOARD_PIN_LED_RED   %d" % ui.get("led_rgb", {}).get("red", -1),
        "#define BOARD_PIN_LED_GREEN %d" % ui.get("led_rgb", {}).get("green", -1),
        "#define BOARD_PIN_LED_BLUE  %d" % ui.get("led_rgb", {}).get("blue", -1),
        "#define BOARD_PIN_SPI_SCK   %d" % radios[0]["pins"]["sck"],
        "#define BOARD_PIN_SPI_MISO  %d" % radios[0]["pins"]["miso"],
        "#define BOARD_PIN_SPI_MOSI  %d" % radios[0]["pins"]["mosi"],
        "#define BOARD_RADIO_COUNT   %d" % len(radios),
        "typedef struct {",
        "    const char *band;       /* « 868 », « 433 » */",
        "    int cs, gdo0, gdo2;     /* GPIO */",
        "    int low_khz, high_khz;  /* plage autorisee, bornes incluses */",
        "    int carrier_khz;        /* porteuse par defaut */",
        "    int max_dbm;            /* puissance conduite maximale declaree */",
        "} board_radio_t;",
        "#define BOARD_RADIOS_INIT { \\",
    ]
    for r in radios:
        b = bands[r["band"]]
        L.append('    { "%s", %d, %d, %d, %d, %d, %d, %d }, \\' % (
            r["band"], r["pins"]["cs"], r["pins"]["gdo0"], r["pins"]["gdo2"],
            b["low"], b["high"], b["carrier_khz"], b["max_dbm"]))
    L += ["}", ""] + limits(d, variant) + ["", "#endif"]
    return "\n".join(L) + "\n"

if __name__ == "__main__":
    if len(sys.argv) not in (3, 4):
        raise SystemExit(__doc__)
    d = json.load(open(sys.argv[1], encoding="utf-8"))
    variant = json.load(open(sys.argv[3], encoding="utf-8")) if len(sys.argv) == 4 else None
    text = header(d, variant)
    try:
        if open(sys.argv[2], encoding="utf-8").read() == text:
            sys.exit(0)   # inchange : ne pas toucher au fichier, sinon tout recompile
    except FileNotFoundError:
        pass
    open(sys.argv[2], "w", encoding="utf-8").write(text)
