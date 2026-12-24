"""Le controle d'image refuse les deux confusions possibles, et accepte les deux bonnes images."""
import os, sys
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
from check_image import MARK, problems

def image(version, mark):
    return b"x" * 40 + b"\x32\x54\xcd\xab" + bytes(12) + version.encode().ljust(32, b"\0") + b"y" * 50 + (MARK if mark else b"")

cases = [(("0.2.0", False), "", True), (("0.2.0-client", True), "client", True), (("0.2.0", False), "client", False),
         (("0.2.0-client", False), "client", False), (("0.2.0", True), "", False), (("0.2.0-client", True), "", False)]
bad = [c for c in cases if (not problems(image(*c[0]), c[1])) != c[2]]
print("ECHEC controle d'image %s" % bad if bad else "ok    controle d'image, %d cas" % len(cases))
sys.exit(bool(bad))
