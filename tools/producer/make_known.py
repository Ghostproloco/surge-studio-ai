#!/usr/bin/env python3
"""Las peticiones que SURGE PRODUCER ya sabe hacer, sacadas de los bancos de frases (tests/data/producer_banco_*.tsv).

    python3 tools/producer/make_known.py

Escribe services/producer/known_phrases.inc. Lo usa similar.cpp para ofrecer lo más parecido cuando no se entiende algo.
Solo entran las que hacen algo concreto y sirven para cualquier canción: sin tiempos, números, nombres propios ni letra.
"""
import glob
import os
import re
import unicodedata

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SKIP = re.compile(r"\d|\b(minutos?|segundos?|bpm|compas(es)?|llama(la|da|do)?|nombre|titulo|letra|dice|rima|verano|noche|cien|ciento|ochenta|noventa|treinta|cuarenta|cincuenta|veinte|quince|diez|"
                  r"abre|abreme|cierra|guarda|guardala|wasap|whatsapp|cambia la palabra|bad bunny|anuel|rauw|feid|karol|rosalia|quevedo|mierda|cono|puta|joder|hostia)\b")
# Lo que se deshace o depende de lo que se acaba de decir no se le puede ofrecer a quien pide otra cosa.
NOT_DEEDS = re.compile(r"history\.|producer\.(listen|undo_all|auto)|project\.(open|close|new|save|folder)|app\.|transport\.(stop|seek)|view\.|compose\.|song\.(open|rewrite)")


def plain(text):
    text = unicodedata.normalize("NFD", text.lower())
    return re.sub(r"[^a-z0-9 ]+", " ", "".join(c for c in text if unicodedata.category(c) != "Mn")).strip()


def main():
    seen, out = set(), []
    for path in sorted(glob.glob(os.path.join(os.environ.get('BANCOS', ROOT), "tests/data/producer_banco_*.tsv")), key=lambda p: int(re.search(r"(\d+)\.tsv", p).group(1))):
        for line in open(path, encoding="utf8"):
            cell = line.rstrip("\n").split("\t")
            if line.startswith("#") or len(cell) < 4 or ">>" in cell[2]:
                continue
            phrase, wanted = plain(cell[2]), cell[3]
            words = phrase.split()
            if not wanted.startswith(("^", "x2 ^")) or NOT_DEEDS.search(wanted) or SKIP.search(phrase) or not 2 <= len(words) <= 9 or phrase in seen:
                continue
            seen.add(phrase)
            out.append(phrase)
    out.sort()
    with open(os.path.join(ROOT, "services/producer/known_phrases.inc"), "w", encoding="utf8") as f:
        f.write("// Hecho por tools/producer/make_known.py a partir de los bancos de frases. No se toca a mano.\n")
        for p in out:
            f.write('"%s\\n"\n' % p)
    print(len(out), "frases")


if __name__ == "__main__":
    main()
