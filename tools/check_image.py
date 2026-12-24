#!/usr/bin/env python3
"""Refuse une image qui ne porte pas le nom qu'on lui donne : la version et la marque de limitation se relisent DANS le binaire.

    python3 tools/check_image.py build/openrftest.bin [client]

Avant ce controle, une variante perdue en route par CMake donnait l'image complete sous le nom de l'image client, CI verte.
"""
import re, sys

MARK = b"ISNO-TX-LIMITED"

def problems(image, variant):
    # descripteur d'application ESP-IDF : magie 0xABCD5432, version a +16 sur 32 octets
    i = image.find(b"\x32\x54\xcd\xab")
    version = image[i + 16:i + 48].split(b"\0")[0].decode("ascii", "replace") if i >= 0 else ""
    out = []
    if not re.fullmatch(r"\d+\.\d+\.\d+" + (re.escape("-" + variant) if variant else ""), version):
        out.append("version « %s » pour la variante « %s »" % (version, variant or "complete"))
    if (MARK in image) != bool(variant):
        out.append("marque de limitation " + ("absente de l'image client" if variant else "presente dans l'image complete"))
    return out

if __name__ == "__main__":
    if len(sys.argv) not in (2, 3):
        raise SystemExit(__doc__)
    bad = problems(open(sys.argv[1], "rb").read(), sys.argv[2] if len(sys.argv) == 3 else "")
    if bad:
        raise SystemExit("image refusee : " + " ; ".join(bad))
    print("image conforme :", sys.argv[2] if len(sys.argv) == 3 and sys.argv[2] else "complete")
