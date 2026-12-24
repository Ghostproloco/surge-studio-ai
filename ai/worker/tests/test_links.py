"""Pruebas del audio desde enlaces (surge_voice/links*.py, media.py y commands_links.py).

Uso: <python del entorno> tests/test_links.py [-v]

Se baja de verdad con yt-dlp desde un servidor propio (links_server.py) y se abren archivos de verdad hechos con
ffmpeg. No sale nada a internet. YouTube no se toca: sus errores se provocan metiendo respuestas suyas en el
extractor real de yt-dlp. Para probar con un vídeo propio en un PC con internet:

  SURGE_LINKS_REAL=1  SURGE_LINKS_URL=https://www.youtube.com/watch?v=...   <python> tests/test_links.py RealTest"""
import gc
import hashlib
import importlib.util
import ipaddress
import json
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import urllib.parse
import warnings
import zlib
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
WORKER = os.path.join(os.path.dirname(HERE), "voice_worker.py")
sys.path[:0] = [os.path.dirname(HERE), HERE]

import numpy as np  # noqa: E402

import links_server  # noqa: E402
from surge_voice import links, links_tools  # noqa: E402
from surge_voice.audio_io import read_wav, wav_info  # noqa: E402
from surge_voice.links_errors import MESSAGES, LinkError, explain  # noqa: E402

TOOLS = all(importlib.util.find_spec(m) for m in ("yt_dlp", "av", "deno")) and shutil.which("ffmpeg")
OWN = {"basis": "own", "confirmed": True}
RUN = "SURGE_LINKS_TEST_RUN"  # marca en el entorno de todo lo que arrancan estas pruebas
SITE = MEDIA = FILES = None


def setUpModule():
    global SITE, MEDIA, FILES
    MEDIA = tempfile.mkdtemp(prefix="surge-prueba-")
    unittest.addModuleCleanup(shutil.rmtree, MEDIA, ignore_errors=True)
    # Una carpeta temporal solo para esta ejecución: si queda algo suelto se ve, haya o no otras pruebas a la vez.
    temp = os.path.join(MEDIA, "temp")
    os.mkdir(temp)
    env = mock.patch.dict(os.environ, {links.TEST_LOCAL: "1", RUN: str(os.getpid()), "TMPDIR": temp, "TEMP": temp, "TMP": temp})
    env.start()
    unittest.addModuleCleanup(env.stop)
    tempfile.tempdir = None  # que se vuelva a mirar dónde está
    unittest.addModuleCleanup(setattr, tempfile, "tempdir", None)
    if TOOLS:
        FILES = links_server.make_media(MEDIA)
        SITE = links_server.Site()
        unittest.addModuleCleanup(SITE.stop)


def tone_error(x, sr, hz=(330, 495)):
    """Cuánto se aparta el audio de un tono puro en cada canal (0 = idéntico). Señala huecos, saltos y cambios."""
    t, worst = np.arange(len(x)) / sr, 0.0
    for c in range(x.shape[1]):
        basis = np.stack([np.sin(2 * np.pi * hz[c] * t), np.cos(2 * np.pi * hz[c] * t)], 1)
        fit, *_ = np.linalg.lstsq(basis, x[:, c].astype(np.float64), rcond=None)
        rest = x[:, c] - basis @ fit
        worst = max(worst, float(np.sqrt((rest ** 2).mean() / (x[:, c] ** 2).mean())))
    return worst


# ------------------------------------------------------------------------------------------------ sin red

class ParseTest(unittest.TestCase):
    def one(self, text):
        return links.parse_links(text)["links"]

    def codes(self, text):
        return [r["code"] for r in links.parse_links(text)["rejected"]]

    def test_todas_las_formas_del_mismo_video_son_una(self):
        forms = ["https://www.youtube.com/watch?v=aB3-_xYz012", "https://youtu.be/aB3-_xYz012?si=Rastreo123",
                 "http://m.youtube.com/watch?app=desktop&v=aB3-_xYz012&feature=share", "youtu.be/aB3-_xYz012",
                 "https://www.youtube.com/shorts/aB3-_xYz012?feature=share", "https://youtube.com/live/aB3-_xYz012?t=90",
                 "https://www.youtube.com/embed/aB3-_xYz012", "https://music.youtube.com/watch?v=aB3-_xYz012&si=x",
                 "https://www.youtube-nocookie.com/embed/aB3-_xYz012", "www.youtube.com/watch?v=aB3-_xYz012#t=5",
                 "https://studio.youtube.com/video/aB3-_xYz012/edit", "HTTPS://YOUTU.BE/aB3-_xYz012"]
        for form in forms:
            with self.subTest(form):
                self.assertEqual([x["url"] for x in self.one(form)], ["https://www.youtube.com/watch?v=aB3-_xYz012"])
        r = links.parse_links("\n".join(forms))
        self.assertEqual((len(r["links"]), len(r["repeated"]), r["rejected"]), (1, len(forms) - 1, []))

    def test_texto_alrededor(self):
        text = ("Mira (https://youtu.be/AAAAAAAAAAA), «https://youtu.be/BBBBBBBBBB_» y https://youtu.be/CCCCCCCCCC-. "
                "[vídeo](https://youtu.be/DDDDDDDDDDD) <a href=\"https://youtu.be/EEEEEEEEEEE\">x</a> *https://youtu.be/FFFFFFFFFFF*\r\n"
                "https://youtu.be/GGGGGGGGGGGhttps://youtu.be/HHHHHHHHHHH \u200bhttps://youtu.be/IIIIIIIIIII\u200b\ufeff "
                "https://www.youtube.com/watch?feature=x&amp;v=JJJJJJJJJJJ")
        r = links.parse_links(text)
        self.assertEqual([x["key"][8:] for x in r["links"]],
                         ["A" * 11, "B" * 10 + "_", "C" * 10 + "-", "D" * 11, "E" * 11, "F" * 11, "G" * 11, "H" * 11,
                          "I" * 11, "J" * 11])
        self.assertEqual(r["rejected"], [])

    def test_enlaces_pegados_sin_espacio(self):
        """Como llegan de una hoja de cálculo, de un CSV o de una lista escrita deprisa: no se puede perder ninguno."""
        kinds = {"youtu.be": "https://youtu.be/AAAAAAAAAA%d", "watch": "https://www.youtube.com/watch?v=BBBBBBBBBB%d",
                 "con parámetros": "https://www.youtube.com/watch?v=CCCCCCCCCC%d&t=9s", "otra web": "https://vimeo.com/10%d"}
        for name, form in kinds.items():
            urls = [form % n for n in range(4)]
            want = [links.parse_one(u)["url"] for u in urls]
            # En YouTube ningún enlace lleva otro dentro: da igual con qué se hayan pegado.
            extra = () if name == "otra web" else ("/", "+", ":", "?", "#")
            for glue in (",", ";", ", ", "; ", ".", ")", ")(", "](", "|", "\n", "\t", "", "\u2026", "!", "&", " - ", *extra):
                with self.subTest(name, glue=glue):
                    r = links.parse_links(glue.join(urls))
                    self.assertEqual(([x["url"] for x in r["links"]], r["rejected"]), (want, []))
        r = links.parse_links("[https://youtu.be/AAAAAAAAAAA](https://youtu.be/AAAAAAAAAAA) 1.http://a.com/x,https://b.com/y")
        self.assertEqual([x["url"] for x in r["links"]], ["https://www.youtube.com/watch?v=AAAAAAAAAAA", "http://a.com/x", "https://b.com/y"])
        self.assertEqual((len(r["repeated"]), r["rejected"]), (1, []))

    def test_un_enlace_dentro_de_otro_no_se_parte(self):
        for url in ("https://web.com/r?u=https://otra.com/x", "https://web.archive.org/web/2020/https://a.com/b.mp3",
                    "https://cdn.com/v/fetch/w_300,h_200/https://a.com/v.mp4", "https://href.li/?https://a.com/x"):
            self.assertEqual([x["url"] for x in self.one(url)], [url])
        self.assertEqual([x["key"] for x in self.one("https://www.youtube.com/embed/AAAAAAAAAAA?origin=https://miweb.com")],
                         ["youtube:AAAAAAAAAAA"])

    def test_las_direcciones_firmadas_llegan_igual(self):
        """Una letra distinta y la firma ya no vale. «&timestamp», «&region» o «&copy» no son códigos de HTML."""
        for url in ("https://cdn.example.com/a.mp3?token=abc&timestamp=1733300000&region=eu-west-1",
                    "https://cdn.example.com/a.mp3?a=1&copy=2&lt=3&para=4&not=5&reg=6&sect=7&amp=8&quot=9",
                    "https://cdn.example.com/a.mp3?utm_source=x&b=%7E1+2%20&firma=a%2Fb%3D%3D&c"):
            with self.subTest(url):
                got = self.one(url)[0]["url"]
                self.assertEqual(got, url.replace("utm_source=x&", ""))
                self.assertEqual(links.parse_one(got)["url"], got)  # links-get la recibe ya pasada por aquí una vez
        for coded in ("&amp;", "&#38;", "&#038;", "&#x26;", "&AMP;", "&amp;amp;"):
            self.assertEqual(self.one("https://a.example.com/x?u=1%sv=2" % coded)[0]["url"], "https://a.example.com/x?u=1&v=2")

    def test_un_video_con_algo_pegado_al_final(self):
        for url in ("https://youtu.be/AAAAAAAAAAA&t=3", "https://www.youtube.com/watch?v=AAAAAAAAAAA%0A",
                    "https://youtu.be/AAAAAAAAAAA%0D%0A", "https://www.youtube.com/watch?v=AAAAAAAAAAA%20",
                    "https://www.youtube.com/shorts/AAAAAAAAAAA&feature=share"):
            with self.subTest(url):
                self.assertEqual([x["url"] for x in self.one(url)], ["https://www.youtube.com/watch?v=AAAAAAAAAAA"])
        for url in ("https://youtu.be/AAAAAAAAAAAB", "https://youtu.be/AAAAAAAAAA"):  # ni once letras ni un final claro
            self.assertEqual(self.codes(url), ["truncated"])

    def test_otras_webs(self):
        r = self.one("https://es.wikipedia.org/wiki/Rock_(música) https://vimeo.com/123?utm_source=a&b=2 "
                     "https://www.vimeo.com/123?b=2&fbclid=zz https://soundcloud.com/ana/tema?si=abc "
                     "https://web.com/r?u=https://otra.com/x https://ejemplo.com/a.mp3?firma=a%2Bb%3D&x=")
        self.assertEqual([x["url"] for x in r],
                         ["https://es.wikipedia.org/wiki/Rock_(música)", "https://vimeo.com/123?b=2",
                          "https://soundcloud.com/ana/tema", "https://web.com/r?u=https://otra.com/x",
                          "https://ejemplo.com/a.mp3?firma=a%2Bb%3D&x="])

    def test_listas_y_canales(self):
        cases = {"https://www.youtube.com/playlist?list=PLabc-_9": ("playlist", "https://www.youtube.com/playlist?list=PLabc-_9"),
                 "https://www.youtube.com/@MiCanal": ("playlist", "https://www.youtube.com/@MiCanal/videos"),
                 "https://www.youtube.com/@MiCanal/shorts": ("playlist", "https://www.youtube.com/@MiCanal/shorts"),
                 "https://www.youtube.com/channel/UCabc/featured": ("playlist", "https://www.youtube.com/channel/UCabc/videos")}
        for url, (kind, want) in cases.items():
            with self.subTest(url):
                got = links.parse_one(url)
                self.assertEqual((got["kind"], got["url"]), (kind, want))
        both = links.parse_one("https://www.youtube.com/watch?v=AAAAAAAAAAA&list=PLabc&index=3")
        self.assertEqual((both["kind"], both["playlist"]), ("video", "https://www.youtube.com/playlist?list=PLabc"))
        for mix in ("RDAAAAAAAAAAA", "WL"):
            self.assertEqual(links.parse_one("https://www.youtube.com/watch?v=AAAAAAAAAAA&list=" + mix)["playlist"], "")

    def test_rechazos_con_su_motivo(self):
        cases = {
            "file:///C:/Users/ana/v.mp4": "local_file", "C:\\Mi música\\a b.mp4": "local_file", "D:/a.mp3": "local_file",
            "\\\\nas\\musica\\a.wav": "local_file", "/home/ana/a.mp3": "local_file", "~/a/b.mp3": "local_file",
            "ftp://ejemplo.com/a.mp3": "scheme", "javascript:alert(1)": "scheme", "rtmp://ejemplo.com/x": "scheme",
            "http://localhost/a": "local_address", "http://127.0.0.2/a": "local_address", "http://10.1.2.3/a": "local_address",
            "http://192.168.1.1/a": "local_address", "http://172.20.0.1/a": "local_address", "http://169.254.169.254/x": "local_address",
            "http://100.64.0.1/a": "local_address", "http://2130706434/a": "local_address", "http://0x7f.2/a": "local_address",
            "http://0177.0.0.2/a": "local_address", "http://[::1]/a": "local_address", "http://[fe80::1]/a": "local_address",
            "http://[::ffff:192.168.0.1]/a": "local_address", "http://nas/a": "local_address", "http://pc.local/a": "local_address",
            "http://router.lan/a": "local_address", "https://ana:clave@ejemplo.com/a": "credentials",
            "https://www.youtube.com/watch?v=corto": "truncated", "https://youtu.be/": "not_video",
            "https://www.youtube.com/feed/history": "not_video", "https://www.youtube.com/clip/Ugk": "clip",
            "https://www.youtube.com/playlist?list=WL": "personal_list"}
        for text, code in cases.items():
            with self.subTest(text):
                r = links.parse_links("mira esto: %s" % text)
                self.assertEqual((r["links"], [x["code"] for x in r["rejected"]]), ([], [code]))
                self.assertEqual(r["rejected"][0]["message"], MESSAGES[code])

    def test_ipv6_con_una_direccion_de_casa_dentro(self):
        """Hay varias formas de escribir una IPv4 como IPv6, y Python da por públicas las más antiguas."""
        for text in ("::127.0.0.1", "::192.168.1.1", "64:ff9b::7f00:1", "64:ff9b::c0a8:101", "64:ff9b:1::c0a8:101", "2002:c0a8:101::1",
                     "2001:0:7f00:1::", "::ffff:0:192.168.1.1", "::ffff:10.0.0.1", "fec0::1", "fd12::1", "ff02::1", "ff0e::1", "::"):
            with self.subTest(text):
                self.assertFalse(links.is_public(ipaddress.ip_address(text)))
                self.assertEqual(self.codes("http://[%s]/a.mp3" % text), ["local_address"])
        # Las de verdad, también la de una red móvil que solo da IPv6 (64:ff9b:: con una IPv4 pública dentro).
        for text in ("2607:f8b0::1", "2a00:1450:4003::200e", "::ffff:8.8.8.8", "64:ff9b::808:808"):
            self.assertTrue(links.is_public(ipaddress.ip_address(text)), text)

    def test_no_se_ensena_la_contrasena(self):
        self.assertNotIn("clave", json.dumps(links.parse_links("https://ana:clave@ejemplo.com/a")))

    def test_una_ruta_no_se_come_el_enlace_de_al_lado(self):
        r = links.parse_links("C:\\Mi música\\a.mp4 https://youtu.be/AAAAAAAAAAA\nD:\\b.mp4 www.youtube.com/watch?v=BBBBBBBBBBB")
        self.assertEqual(len(r["links"]), 2)
        self.assertEqual([x["text"] for x in r["rejected"]], ["C:\\Mi música\\a.mp4", "D:\\b.mp4"])

    def test_texto_sin_enlaces_no_inventa_nada(self):
        for text in ("", None, "hola, ¿qué tal? y/o Sr.Juan/Ana ana@correo.com 12.5/3 p.m./a.m.", "a" * 300000):
            r = links.parse_links(text)
            self.assertEqual((r["links"], r["rejected"]), ([], []))

    def test_un_pegado_enorme_no_deja_la_app_parada(self):
        n = links.MAX_TEXT
        for piece in ("a", "a.", "a-", "www.", "://", "http://", "C:\\a\n", "(", "https://a.com/)", ")", "/home/", "file:", "a@",
                      "https://x.es/a?b=", "https:/", "é", "javascript:"):
            with self.subTest(piece):
                start = time.monotonic()
                r = links.parse_links("https://a.com/" + piece * (n // len(piece)))
                self.assertLess(time.monotonic() - start, 3)
                self.assertLessEqual(len(r["rejected"]), links.MAX_LINKS + 1)

    def test_enlace_larguisimo(self):
        long = "https://ejemplo.com/a.mp3?firma=" + "f" * 3000
        self.assertEqual(self.one(long)[0]["url"], long)
        self.assertEqual(self.codes(long + "f" * links.MAX_URL), ["bad_link"])

    def test_demasiados_enlaces_se_avisa(self):
        r = links.parse_links(" ".join("https://youtu.be/%011d" % n for n in range(links.MAX_LINKS + 5)))
        self.assertEqual((len(r["links"]), r["rejected"][-1]["code"]), (links.MAX_LINKS, "too_many"))
        self.assertIn(str(links.MAX_LINKS), r["rejected"][-1]["message"])

    def test_127_solo_con_la_variable_de_prueba(self):
        self.assertEqual(self.codes("http://127.0.0.1:8000/a.mp3"), [])
        del os.environ[links.TEST_LOCAL]
        try:
            self.assertEqual(self.codes("http://127.0.0.1:8000/a.mp3"), ["local_address"])
        finally:
            os.environ[links.TEST_LOCAL] = "1"


class NameTest(unittest.TestCase):
    def test_nombres_validos_en_windows(self):
        cases = {"Canción \"en vivo\": AC/DC <2024>?": "Canción en vivo - AC-DC 2024", "¿Qué? ¡Ñandú!": "¿Qué ¡Ñandú!",
                 "🎸 Rock 🔥 español 👩‍🎤": "Rock español", "CON": "_CON", "nul.mp3": "_nul.mp3", "Com1": "_Com1", "LPT9.x": "_LPT9.x",
                 "COM¹": "_COM¹", "CONcierto": "CONcierto", "  ..oculto.. ": "oculto", "a\nb\tc": "a b c",
                 "foto\u202egpj.exe": "fotogpj.exe", "テスト曲": "テスト曲", "a|b\\c*d": "a-b-cd", "fin...": "fin", "x~": "x"}
        for title, want in cases.items():
            with self.subTest(title):
                self.assertEqual(links.safe_name(title), want)

    def test_sin_letras_usa_el_nombre_de_reserva(self):
        for title in ("", None, "🔥🔥", "...", "///", "-"):
            self.assertEqual(links.safe_name(title, "Audio de YouTube"), "Audio de YouTube")

    def test_largo_y_sin_partir_letras(self):
        for title in ("a" * 500, "ñ" * 500, "曲" * 500, "𝄞a" * 300):
            name = links.safe_name(title)
            self.assertLessEqual(len(name.encode("utf-16-le")) // 2, 100)
            self.assertLessEqual(len(name.encode("utf-8")), 200)

    def put(self, folder, **files):
        for name, text in files.items():
            with open(os.path.join(folder, name), "w") as f:
                f.write(text)

    def test_guardar_no_pisa_nada(self):
        with tempfile.TemporaryDirectory() as d, tempfile.TemporaryDirectory() as work:
            self.put(d, **{"Tema (original).m4a": "de la persona"})
            self.put(work, ficha="1", audio="2", wav="3")
            got = links._publish(d, "Tema", {".json": os.path.join(work, "ficha"), " (original).m4a": os.path.join(work, "audio"),
                                             ".wav": os.path.join(work, "wav")})
            self.assertEqual({n: read(os.path.join(d, n)) for n in os.listdir(d)},
                             {"Tema (2) (original).m4a": b"2", "Tema (2).json": b"1", "Tema (2).wav": b"3",
                              "Tema (original).m4a": b"de la persona"})
            self.assertEqual((os.path.basename(got[".wav"]), os.listdir(work)), ("Tema (2).wav", []))

    def test_si_otro_programa_coge_el_nombre_a_la_vez(self):
        """Entre mirar si el nombre está libre y usarlo, otro programa crea el segundo de los tres archivos."""
        with tempfile.TemporaryDirectory() as d, tempfile.TemporaryDirectory() as work:
            self.put(work, ficha="1", audio="2", wav="3")
            real, late = links._move, []

            def move(source, target, **kwargs):
                if target.endswith(".m4a") and not late:
                    late.append(target)
                    self.put(d, **{os.path.basename(target): "de otro"})
                return real(source, target, **kwargs)

            with mock.patch.object(links, "_move", move):
                links._publish(d, "Tema", {".json": os.path.join(work, "ficha"), " (original).m4a": os.path.join(work, "audio"),
                                           ".wav": os.path.join(work, "wav")})
            self.assertEqual({n: read(os.path.join(d, n)) for n in os.listdir(d)},
                             {"Tema (2) (original).m4a": b"2", "Tema (2).json": b"1", "Tema (2).wav": b"3",
                              "Tema (original).m4a": b"de otro"})

    def test_disco_sin_enlaces_duros(self):
        """En una memoria USB (exFAT) no se puede enlazar: se hace de otra forma y tampoco pisa nada."""
        with tempfile.TemporaryDirectory() as d, mock.patch.object(os, "link", side_effect=PermissionError("no se puede")):
            self.put(d, uno="1", dos="2")
            links._move(os.path.join(d, "uno"), os.path.join(d, "tres"))
            with self.assertRaises(FileExistsError):
                links._move(os.path.join(d, "dos"), os.path.join(d, "tres"))
            self.assertEqual({n: read(os.path.join(d, n)) for n in os.listdir(d)}, {"dos": b"2", "tres": b"1"})


class RightsTest(unittest.TestCase):
    def test_sin_declaracion_completa_no(self):
        for bad in (None, {}, {"basis": "own"}, {"basis": "own", "confirmed": False}, {"basis": "own", "confirmed": "true"},
                    {"basis": "own", "confirmed": 1}, {"basis": "otra", "confirmed": True}, {"confirmed": True}, "own", []):
            with self.subTest(bad), self.assertRaises(LinkError) as e:
                links.check_rights(bad)
            self.assertEqual(e.exception.code, "rights")

    def test_se_guarda_lo_declarado(self):
        for basis, text in links.RIGHTS.items():
            got = links.check_rights({"basis": basis, "confirmed": True, "note": "Permiso de Ana, 3 de mayo"})
            self.assertEqual((got["basis"], got["statement"], got["note"]), (basis, text, "Permiso de Ana, 3 de mayo"))
            self.assertTrue(got["declared_at"])


class ErrorTest(unittest.TestCase):
    """Los textos de yt-dlp están copiados de su código (se comprueba que siguen ahí); los de YouTube son lo que
    contesta su servidor en inglés."""

    YTDLP = {
        "This video is DRM protected": "drm", "The requested site is known to use DRM protection.": "drm",
        "This video is only available for registered users": "login", "HTTP Error 429: Too Many Requests": "blocked",
        "This video is not available from your location due to geo restriction": "geo",
        "Unsupported URL: https://x.com/y": "no_media", "No video formats found!": "no_media",
        "Requested format is not available. Use --list-formats for a list of available formats": "no_media",
        "All player responses are invalid. Your IP is likely being blocked by Youtube": "blocked",
        "YouTube is requiring a captcha challenge before playback": "blocked",
        "has been rate-limited by YouTube for up to an hour": "blocked",
        "Got HTTP Error 403 caused by Cloudflare anti-bot challenge": "blocked",
        "Failed to extract any player response": "outdated", "Incomplete YouTube ID abc. URL looks truncated.": "truncated",
        "This website is no longer supported since it has been determined to be primarily used for piracy.": "refused",
        "This website is not supported and will not be supported.": "refused",
        "m3u8 download detected but ffmpeg could not be found. Please install": "format",
        "Did not get any data blocks": "network", "content too short (expected 5 bytes and served 3)": "network",
        "1000 bytes read, 2000 more expected": "network", "Downloaded 1000 bytes, expected 3000 bytes": "network",
        "The channel/playlist does not exist and the URL redirected to youtube.com home page": "removed",
    }
    # Trozos de esos textos que tienen que seguir en el paquete tal cual: archivo -> trozos.
    SOURCES = {
        "extractor/common.py": ["This video is DRM protected", "This video is only available for registered users",
                                "This video is not available from your location due to geo restriction"],
        "extractor/unsupported.py": ["is known to use DRM protection", "primarily used for piracy",
                                     "is not supported and will not be supported"],
        "extractor/youtube/_video.py": ["Your IP is likely being blocked by Youtube", "requiring a captcha challenge",
                                        "has been rate-limited by YouTube", "Failed to extract any player response",
                                        "The uploader has not made this video available in your country",
                                        "'confirm your age', 'age-restricted', 'inappropriate'", "Please sign in"],
        "extractor/youtube/_mistakes.py": ["looks truncated"],
        "extractor/generic.py": ["anti-bot challenge"],
        "YoutubeDL.py": ["No video formats found!", "Requested format is not available", "This video is DRM protected",
                         "content too short (expected"],
        "downloader/hls.py": ["ffmpeg"], "downloader/http.py": ["Did not get any data blocks"],
        "downloader/external.py": ["m3u8 download detected but ffmpeg could not be found"],
        "networking/exceptions.py": ["more expected"],
        "utils/_utils.py": ["Unsupported URL: ", "Downloaded {downloaded} bytes, expected {expected} bytes"],
    }

    def test_textos_de_yt_dlp(self):
        for text, code in self.YTDLP.items():
            with self.subTest(text):
                self.assertEqual(explain("ERROR: [x] abc: " + text), code)

    def test_red_y_disco(self):
        cases = {"[Errno 11001] getaddrinfo failed": "dns", "[Errno -2] Name or service not known": "dns",
                 "[Errno -3] Temporary failure in name resolution": "dns", "The read operation timed out": "timeout",
                 "[WinError 10060] Se produjo un error durante el intento de conexión": "timeout",
                 "[WinError 10054] Se ha forzado la interrupción de una conexión": "network",
                 "[Errno 111] Connection refused": "network", "Remote end closed connection without response": "network",
                 "[SSL: CERTIFICATE_VERIFY_FAILED] certificate verify failed: unable to get local issuer": "tls",
                 "[Errno 28] No space left on device": "disk_full", "[WinError 112] Espacio en disco insuficiente": "disk_full",
                 "[Errno 13] Permission denied: 'x'": "cannot_write", "HTTP Error 404: Not Found": "not_found",
                 "HTTP Error 410: Gone": "removed", "HTTP Error 503: Service Unavailable": "server",
                 "HTTP Error 403: Forbidden": "forbidden", "HTTP Error 418: x": "forbidden", "algo rarísimo": "unknown",
                 "Unable to download API page: HTTP Error 400: Bad Request": "outdated",
                 "Unable to download API page: [Errno 104] Connection reset by peer": "network"}
        for text, code in cases.items():
            with self.subTest(text):
                self.assertEqual(explain("ERROR: unable to download video data: " + text), code)

    def test_en_youtube_sin_formatos_es_herramienta_antigua_o_falta_el_motor(self):
        text = "Requested format is not available"
        self.assertEqual(explain(text, youtube=True), "outdated")
        self.assertEqual(explain(text, youtube=True, js=False), "js_missing")
        self.assertEqual(explain("HTTP Error 403: Forbidden", youtube=True, warnings=["n challenge solving failed"]), "outdated")
        self.assertEqual(explain("HTTP Error 403: Forbidden", youtube=True), "forbidden")

    def test_mensajes_para_personas(self):
        for code, text in MESSAGES.items():
            with self.subTest(code):
                shown = LinkError(code).message
                self.assertRegex(text, r"[.…/]$" if code == "bad_link" else r"\.$")
                self.assertNotIn("{", shown)
                self.assertNotRegex(shown.replace("https://", "").replace("http://", ""),
                                    r"(?i)yt-dlp|deno\b|HTTP|cookies|extractor|stack|null")
        self.assertIn("250 MB", LinkError("too_big", mb=250, limit=100).message)

    @unittest.skipUnless(TOOLS, "faltan yt-dlp, deno, PyAV o ffmpeg")
    def test_los_textos_siguen_en_el_codigo_de_yt_dlp(self):
        root = os.path.dirname(importlib.util.find_spec("yt_dlp").origin)
        for name, pieces in self.SOURCES.items():
            with open(os.path.join(root, name), encoding="utf-8") as f:
                source = f.read()
            for piece in pieces:
                with self.subTest(name, piece=piece):
                    self.assertTrue(piece in source, "yt-dlp ha cambiado este texto: revisar links_errors.RULES")


class InstallTest(unittest.TestCase):
    def test_la_lista_de_paquetes(self):
        """Versión fija y huella en todos, y el mismo NumPy que el motor de voz: si no, se pelearían al instalar."""
        with open(links_tools.REQUIREMENTS, encoding="utf-8") as f:
            text = f.read()
        self.assertEqual(set(links_tools.wanted()), set(links_tools.PACKAGES))
        for block in text.split("\n\n"):
            if "==" in block.replace("requirements", ""):
                self.assertRegex(block, r"--hash=sha256:[0-9a-f]{64}")
        self.assertIn("--only-binary=:all:", text.splitlines())
        with open(os.path.join(os.path.dirname(WORKER), "requirements.txt"), encoding="utf-8") as f:
            self.assertIn("numpy==" + links_tools.wanted()["numpy"], f.read().split())

    def test_plan_de_actualizacion(self):
        """Lo que se propone al salir una versión nueva, con respuestas de PyPI puestas a mano."""
        def pypi(name, version=""):
            data = {"yt-dlp": ("2027.1.10", ["yt-dlp-ejs==0.10.0; extra == \"default\"", "deno>=2.9.10; extra == \"deno\""]),
                    "yt-dlp-ejs": ("0.10.0", []), "deno": ("3.0.1", [])}[name]
            return {"info": {"version": version or data[0], "requires_dist": data[1], "requires_python": needs},
                    "urls": [{"filename": name + "-py3-none-any.whl", "size": 1500000}]}

        saved = links_tools._pypi, links_tools.installed
        links_tools._pypi = pypi
        links_tools.installed = lambda: {"yt-dlp": have, "yt-dlp-ejs": "0.9.0", "deno": "2.9.9"}
        try:
            needs, have = ">=3.11", "2026.12.12"
            plan = links_tools.update_plan()
            self.assertEqual(plan["args"][-4:], ["--no-deps", "yt-dlp==2027.1.10", "yt-dlp-ejs==0.10.0", "deno==3.0.1"])
            self.assertEqual(plan["rollback_args"][-4:], ["--no-deps", "yt-dlp==2026.12.12", "yt-dlp-ejs==0.9.0", "deno==2.9.9"])
            self.assertEqual((plan["available"], plan["mb"]), (True, 4.5))
            have = "2027.01.10"  # la misma escrita con cero delante: no hay nada que hacer
            self.assertEqual((links_tools.update_plan()["available"], links_tools.update_plan()["args"]), (False, []))
            needs, have = ">=3.99", "2026.12.12"  # la nueva ya no vale para este Python
            plan = links_tools.update_plan()
            self.assertEqual((plan["available"], plan["python_ok"]), (False, False))
        finally:
            links_tools._pypi, links_tools.installed = saved

    def test_sin_conexion_no_se_puede_mirar_si_hay_version_nueva(self):
        real = links_tools.urllib.request.urlopen

        def down(*args, **kwargs):
            raise OSError("sin red")

        links_tools.urllib.request.urlopen = down
        try:
            with self.assertRaises(LinkError) as e:
                links_tools._pypi("yt-dlp")
        finally:
            links_tools.urllib.request.urlopen = real
        self.assertEqual((e.exception.code, e.exception.retry), ("no_update_info", "now"))


def offline_youtube(ydl, answer, player=None):
    """El extractor de YouTube de verdad, pero sin red: en vez de su servidor contesta answer(cliente, vídeo). player:
    el guion del reproductor, si el vídeo trae retos de JavaScript."""
    ie = ydl.get_info_extractor("Youtube")
    ie._extract_player_response = lambda client, video_id, **k: json.loads(json.dumps(answer(client, video_id)))
    ie._download_initial_webpage = lambda *a, **k: ""
    ie._download_initial_data = ie._download_ytcfg = lambda *a, **k: {}
    ie._extract_player_url = lambda *a, **k: player and "https://www.youtube.com/s/player/0123abcd/player_ias.vflset/en_US/base.js"
    ie._load_player = lambda *a, **k: player


@unittest.skipUnless(TOOLS, "faltan yt-dlp, deno, PyAV o ffmpeg")
class YoutubeErrorTest(unittest.TestCase):
    """El extractor de YouTube de verdad, con respuestas del reproductor puestas a mano: así el texto del error lo
    compone yt-dlp, con todo lo que le añade (cómo usar cookies, enlaces a su ayuda...)."""

    CASES = [
        ("LOGIN_REQUIRED", "Private video", "Sign in if you've been granted access to this video", "private"),
        ("ERROR", "Video unavailable", "This video is private", "private"),
        ("ERROR", "Video unavailable", "This video has been removed by the uploader", "removed"),
        ("ERROR", "Video unavailable", None, "removed"),
        ("ERROR", "This video is not available", None, "removed"),
        ("ERROR", "Video unavailable", "This video is no longer available because the YouTube account associated with this "
                                       "video has been terminated.", "terminated"),
        ("ERROR", "Video unavailable", "This video is no longer available due to a copyright claim by Discos Ejemplo", "copyright"),
        ("UNPLAYABLE", "Video unavailable", "This video contains content from Discos Ejemplo, who has blocked it in your "
                                            "country on copyright grounds", "geo"),
        ("UNPLAYABLE", "Video unavailable", "The uploader has not made this video available in your country", "geo"),
        ("UNPLAYABLE", "Join this channel to get access to members-only content like this video, and other exclusive perks.",
         None, "members"),
        ("UNPLAYABLE", "This video requires payment to watch.", None, "paid"),
        ("UNPLAYABLE", "This video is only available to Music Premium members", None, "paid"),
        ("LOGIN_REQUIRED", "Sign in to confirm your age", "This video may be inappropriate for some users.", "age"),
        ("LOGIN_REQUIRED", "Sign in to confirm you\u2019re not a bot", "This helps protect our community. Learn more", "blocked"),
        ("UNPLAYABLE", "This content isn't available, try again later.", None, "blocked"),
        ("LIVE_STREAM_OFFLINE", "Premieres in 2 hours", None, "upcoming"),
        ("LIVE_STREAM_OFFLINE", "This live event will begin in 5 days.", None, "upcoming"),
        ("UNPLAYABLE", "We're processing this video. Check back later.", None, "post_live"),
        ("LOGIN_REQUIRED", "Please sign in", None, "login"),
    ]

    @classmethod
    def setUpClass(cls):
        from surge_voice import links_child

        cls.child, cls.back = links_child, os.getcwd()
        cls.tmp = tempfile.mkdtemp(prefix="surge-prueba-")
        os.chdir(cls.tmp)

    @classmethod
    def tearDownClass(cls):
        os.chdir(cls.back)
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def ask(self, status, player=None):
        """Pide un vídeo con esa respuesta del reproductor. Devuelve (código, texto original de yt-dlp o el formato
        elegido, clientes a los que se ha preguntado). Todo lo que saldría a internet está cortado."""
        from yt_dlp.networking.exceptions import TransportError

        url, log, asked, sent = "https://www.youtube.com/watch?v=AAAAAAAAAAA", self.child.Log(), [], []

        def answer(client, video_id):
            asked.append(client)
            return {"playabilityStatus": status, "videoDetails": {"videoId": video_id, "title": "Prueba"}, **(player or {})}

        def no_network(request):
            sent.append(request)
            raise TransportError("sin red en las pruebas")

        with self.child.open_ydl(log) as ydl:
            ydl.urlopen = no_network
            offline_youtube(ydl, answer)
            try:
                info = self.child.extract(ydl, log, url)
                self.child.check_allowed(info)
                result = "", ydl.process_ie_result(info, download=False)
            except LinkError as e:
                result = e.code, e.detail
        self.assertEqual(sent, [])
        self.assertTrue(asked)
        return (*result, asked)

    def test_cada_motivo_con_su_mensaje(self):
        for status, reason, sub, code in self.CASES:
            with self.subTest(reason=reason, sub=sub):
                box = {"playerErrorMessageRenderer": {"reason": {"simpleText": reason}}}
                if sub:
                    box["playerErrorMessageRenderer"]["subreason"] = {"simpleText": sub}
                got, detail, _ = self.ask({"status": status, "reason": reason, "errorScreen": box})
                # El texto ha pasado por yt-dlp, que a veces se queda solo con la segunda frase.
                self.assertTrue(any(t and t[:30].rstrip(".") in detail for t in (reason, sub)), detail)
                self.assertEqual(got, code, detail)

    def test_que_audio_se_elige(self):
        """Con una lista como las de YouTube: ni vídeo, ni doblajes, ni la versión con el volumen aplastado (DRC)."""
        def sound(itag, codec, rate, level, **more):
            return dict({"itag": itag, "url": "https://rr1.googlevideo.com/videoplayback?itag=%d&t=%s" % (itag, len(more)),
                         "mimeType": "audio/%s; codecs=\"%s\"" % ("webm" if codec == "opus" else "mp4", codec), "bitrate": rate,
                         "audioQuality": "AUDIO_QUALITY_" + level, "audioSampleRate": "48000", "audioChannels": 2,
                         "contentLength": str(rate * 180 // 8), "approxDurationMs": "180000"}, **more)

        spanish = {"displayName": "Spanish original", "id": "es.4", "audioIsDefault": True}
        english = {"displayName": "English", "id": "en.3", "audioIsDefault": False}
        video = {"itag": 137, "url": "https://rr1.googlevideo.com/videoplayback?itag=137", "bitrate": 4000000, "width": 1920,
                 "mimeType": "video/mp4; codecs=\"avc1.640028\"", "height": 1080, "fps": 30, "quality": "hd1080",
                 "qualityLabel": "1080p", "contentLength": "90000000", "approxDurationMs": "180000"}
        formats = [video, sound(251, "opus", 160000, "MEDIUM", audioTrack=spanish, isDrc=True),
                   sound(251, "opus", 135000, "MEDIUM", audioTrack=spanish), sound(251, "opus", 170000, "MEDIUM", audioTrack=english),
                   sound(140, "mp4a.40.2", 129000, "MEDIUM", audioTrack=spanish), sound(250, "opus", 70000, "LOW", audioTrack=spanish)]
        only_dubbed_opus = [f for f in formats if f["itag"] != 250 and not (f["itag"] == 251 and f["audioTrack"] == spanish)]
        for order, want in ((formats, ("opus", 135)), (formats[::-1], ("opus", 135)), (only_dubbed_opus, ("mp4a.40.2", 129))):
            code, info, _ = self.ask({"status": "OK"}, {"streamingData": {"adaptiveFormats": order, "expiresInSeconds": "21540"}})
            self.assertEqual(code, "", info)
            self.assertEqual((info["vcodec"], info["language"], info["acodec"], info["abr"] or info["tbr"]), ("none", "es", *want))
            self.assertNotIn("DRC", info["format_note"])

    def test_la_autocomprobacion_distingue_un_fallo_de_un_cambio(self):
        """Es la red de seguridad tras actualizar yt-dlp en el equipo de la persona: tiene que ver un motor que
        contesta mal y no dar una falsa alarma si yt-dlp solo ha cambiado por dentro."""
        from yt_dlp import YoutubeDL
        from yt_dlp.extractor.youtube.jsc import _director

        def test():
            with tempfile.TemporaryDirectory(prefix="surge-prueba-") as d:
                try:
                    return self.child.op_selftest({"work": d})
                finally:
                    os.chdir(self.tmp)

        good = test()
        self.assertEqual((good["ok"], good["checked"]), (True, True), good["detail"])
        player, self.child._FAKE_PLAYER = self.child._FAKE_PLAYER, self.child._FAKE_PLAYER.replace("a.reverse();a.push", "a.push")
        solve = _director.initialize_jsc_director
        try:
            self.assertFalse(test()["ok"])
            del _director.initialize_jsc_director
            changed = test()
            self.assertEqual((changed["ok"], changed["checked"]), (True, False))
            self.assertIn("sin comprobar", changed["detail"])
        finally:
            self.child._FAKE_PLAYER, _director.initialize_jsc_director = player, solve
        build = YoutubeDL.build_request_director
        del YoutubeDL.build_request_director  # sin motor de red no se podría bajar nada: eso sí es un fallo
        try:
            with self.assertRaises(AttributeError):
                test()
        finally:
            YoutubeDL.build_request_director = build

    def test_protegido_contra_copia(self):
        got, detail, _ = self.ask({"status": "OK"}, {"streamingData": {"licenseInfos": [{"drmFamily": "WIDEVINE"}]}})
        self.assertEqual((got, "DRM" in detail), ("drm", True))

    def test_no_se_da_un_rodeo_para_saltarse_la_edad_ni_el_inicio_de_sesion(self):
        """yt-dlp añade por su cuenta el cliente web_embedded cuando ve el aviso de edad. Aquí no debe hacerlo."""
        gate = {"status": "LOGIN_REQUIRED", "reason": "Sign in to confirm your age",
                "desktopLegacyAgeGateReason": 1}
        code, _, asked = self.ask(gate)
        self.assertEqual(code, "age")
        for text in ("Sign in to confirm you\u2019re not a bot", "Please sign in"):
            asked += self.ask({"status": "LOGIN_REQUIRED", "reason": text})[2]
        self.assertFalse([c for c in asked if c.startswith(("web_embedded", "web_creator", "tv_embedded"))], asked)
        # La prueba tiene sentido: sin la exclusión, yt-dlp sí lo pediría.
        real, self.child.EXCLUDED_CLIENTS = self.child.EXCLUDED_CLIENTS, []
        try:
            self.assertTrue([c for c in self.ask(gate)[2] if c.startswith("web_embedded")])
        finally:
            self.child.EXCLUDED_CLIENTS = real


def reference(path, rate, channels):
    """El mismo archivo abierto con el ffmpeg del sistema: la referencia contra la que se compara lo nuestro."""
    raw = subprocess.run(["ffmpeg", "-v", "error", "-i", path, "-map", "0:a:0", "-f", "f32le", "-ac", str(channels), "-ar",
                          str(rate), "-"], capture_output=True, check=True, stdin=subprocess.DEVNULL).stdout
    return np.frombuffer(raw, "<f4").reshape(-1, channels)


def lag_of(x, ref, most=3000):
    """Muestras que x va por delante (negativo) o por detrás de la referencia."""
    a, b = most + 3000, most + 7000
    return min(range(-most, most + 1), key=lambda k: float(np.abs(x[a + k:b + k] - ref[a:b]).sum()))


def snr_db(x, ref, lag=0):
    x, ref = x[max(0, lag):], ref[max(0, -lag):]
    n = min(len(x), len(ref))
    noise = float(((x[:n].astype(np.float64) - ref[:n]) ** 2).mean())
    return 999.0 if noise == 0 else 10 * np.log10(float((ref[:n].astype(np.float64) ** 2).mean()) / noise)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def read(path):
    with open(path, "rb") as f:
        return f.read()


def page(title, *media):
    tags = "".join("<video src=\"%s\"></video>" % m for m in media)
    return ("<!doctype html><html><head><meta charset=utf-8><title>%s</title></head><body>%s</body></html>" % (title, tags)).encode()


PROC = os.path.isdir("/proc")


def children_alive():
    """Procesos de links_child.py (o su motor de JavaScript) que siguen vivos. Solo los de esta ejecución: a la vez puede
    haber otras pruebas, o la propia app, y esos ni se cuentan ni se tocan."""
    out, mark = [], ("%s=%d" % (RUN, os.getpid())).encode()
    for pid in os.listdir("/proc") if PROC else []:
        if pid.isdigit():
            try:
                with open("/proc/%s/environ" % pid, "rb") as f:
                    ours = mark in f.read().split(b"\0")
                with open("/proc/%s/cmdline" % pid, "rb") as f:
                    line = f.read()
                with open("/proc/%s/stat" % pid) as f:
                    zombie = f.read().rsplit(")", 1)[1].split()[0] == "Z"
            except OSError:
                continue
            if ours and not zombie and (b"links_child.py" in line or line.split(b"\0")[0].endswith(b"deno")):
                out.append(int(pid))
    return out


@unittest.skipUnless(TOOLS, "faltan yt-dlp, deno, PyAV o ffmpeg")
class SiteTest(unittest.TestCase):
    """Lo común de las pruebas que bajan de verdad desde el servidor de mentira."""

    def setUp(self):
        SITE.reset()
        SITE.files = {"/" + n: read(p) for n, p in FILES.items()}
        self.before = set(children_alive())
        self.dir = tempfile.mkdtemp(prefix="surge-prueba-")
        self.addCleanup(shutil.rmtree, self.dir, ignore_errors=True)
        self.events = []

    def tearDown(self):
        # Ninguna prueba puede dejar un proceso suelto ni una carpeta de trabajo que no toque.
        self.assertTrue(links_server.wait_until(lambda: not set(children_alive()) - self.before, 3), "queda un proceso vivo")

    def get(self, path, **kwargs):
        options = dict({"rights": OWN, "wav": True, "progress": lambda s, d: self.events.append((s, d))}, **kwargs)
        return links.download(path if path.startswith("http") else SITE.url(path), self.dir, **options)

    def fails(self, code, call, *args, **kwargs):
        with self.assertRaises(LinkError) as caught:
            call(*args, **kwargs)
        self.assertEqual(caught.exception.code, code, caught.exception.detail)
        return caught.exception

    def left(self):
        """Todo lo que hay en la carpeta de la persona, también lo oculto."""
        return sorted(os.path.relpath(os.path.join(d, n), self.dir) for d, dirs, files in os.walk(self.dir)
                      for n in dirs + files)

    def partial(self):
        return [os.path.join(self.dir, n) for n in self.left() if os.path.basename(n).startswith("audio.")]


class DownloadTest(SiteTest):
    def test_formatos_de_verdad(self):
        """Lo guardado es byte a byte lo que hay en la web, y el WAV coincide con lo que saca ffmpeg de ese archivo."""
        cases = {"a.m4a": ("aac", 44100, 2), "b.webm": ("opus", 48000, 2), "c.opus": ("opus", 48000, 2),
                 "d.ogg": ("vorbis", 44100, 2), "e.mp3": ("mp3", 44100, 2), "f.flac": ("flac", 44100, 2),
                 "g.wav": ("pcm_s16le", 44100, 2), "mono.m4a": ("aac", 44100, 1), "w.wma": ("wmav2", 44100, 2),
                 "h.mp4": ("aac", 44100, 2), "k.mkv": ("aac", 44100, 2), "m.mov": ("aac", 44100, 2)}
        for name, (codec, rate, channels) in cases.items():
            with self.subTest(name):
                self.events = []
                got = self.get("/" + name)
                self.assertEqual(sha(read(got["original"])), sha(SITE.files["/" + name]))
                self.assertEqual((got["codec"], got["sample_rate"], got["channels"]), (codec, rate, channels))
                x, sr = read_wav(got["path"])
                self.assertEqual((sr, x.shape[1]), (rate, channels))
                self.assertEqual(wav_info(got["path"]), (sr, len(x)))  # quien solo lee la cabecera ve lo mismo
                want = reference(FILES[name], rate, channels)
                self.assertLessEqual(abs(len(x) - len(want)), 1100)  # como mucho, el relleno de un trozo AAC
                lag = lag_of(x, want)
                self.assertLessEqual(lag, 0)  # nunca con más silencio delante que ffmpeg
                self.assertGreater(snr_db(x, want, lag), 90)
                self.assertAlmostEqual(got["seconds"], 3.0, delta=0.05)
                states = [s for s, _ in self.events]
                self.assertEqual(sorted(set(states), key=states.index), ["info", "downloading", "decoding"])
                self.assertEqual([d["value"] for s, d in self.events if s != "info"][-1], 1.0)

    def test_sin_perdida_llega_exacto(self):
        x, sr = read_wav(self.get("/f.flac")["path"])
        self.assertEqual(x.shape, (3 * 44100, 2))
        self.assertLess(tone_error(x, sr), 1e-4)

    def test_ficha_al_lado(self):
        got = self.get("/a.m4a", rights={"basis": "written_permission", "confirmed": True, "note": "Correo de Ana"})
        with open(got["sidecar"], encoding="utf-8") as f:
            card = json.load(f)
        self.assertEqual(card["source"]["url"], SITE.url("/a.m4a"))
        self.assertEqual((card["rights"]["basis"], card["rights"]["confirmed"], card["rights"]["note"]),
                         ("written_permission", True, "Correo de Ana"))
        self.assertIn("permiso por escrito", card["rights"]["statement"])
        self.assertRegex(card["downloaded_at"], r"^20\d\d-\d\d-\d\dT\d\d:\d\d:\d\d[+-]\d\d:\d\d$")
        self.assertEqual(card["files"], {"original": "a (original).m4a", "wav": "a.wav"})
        self.assertEqual(card["original"]["sha256"], sha(SITE.files["/a.m4a"]))
        self.assertEqual(self.left(), ["a (original).m4a", "a.json", "a.wav"])

    def test_solo_el_original(self):
        got = self.get("/e.mp3", wav=False)
        self.assertNotIn("path", got)
        self.assertEqual((got["codec"], got["seconds"] > 2.9, self.left()), ("mp3", True, ["e (original).mp3", "e.json"]))

    def test_titulos_dificiles(self):
        cases = {"Canción \"en vivo\": AC/DC \\ Ñandú 🎸🔥": "Canción en vivo - AC-DC - Ñandú", "CON": "_CON", "nul.txt": "_nul.txt",
                 "../../etc/passwd": "etc-passwd", "🔥🔥": "Audio de 127.0.0.1", "x" * 400: "x" * 100,
                 "Tema (1)": "Tema (1)", "فيديو &amp; テスト": "فيديو & テスト"}
        for n, (title, name) in enumerate(cases.items()):
            with self.subTest(title[:40]):
                SITE.files["/t%d.html" % n] = page(title, "/a.m4a")
                got = self.get("/t%d.html" % n)
                self.assertEqual(os.path.basename(got["path"]), name + ".wav")
                self.assertEqual(os.path.dirname(got["path"]), self.dir)
                self.assertTrue(all(os.path.getsize(got[k]) for k in ("path", "original", "sidecar")))

    def test_dos_con_el_mismo_titulo_y_archivos_que_ya_estaban(self):
        with open(os.path.join(self.dir, "Mismo.wav"), "w") as f:
            f.write("mi mezcla")
        SITE.files.update({"/uno.html": page("Mismo", "/a.m4a"), "/dos.html": page("Mismo", "/e.mp3")})
        first, second = self.get("/uno.html"), self.get("/dos.html")
        self.assertEqual([os.path.basename(x["path"]) for x in (first, second)], ["Mismo (2).wav", "Mismo (3).wav"])
        self.assertEqual(read(os.path.join(self.dir, "Mismo.wav")), b"mi mezcla")
        self.assertEqual(sha(read(first["original"])), sha(SITE.files["/a.m4a"]))
        self.assertEqual(sha(read(second["original"])), sha(SITE.files["/e.mp3"]))

    def test_lo_ya_bajado_no_se_repite(self):
        first = self.get("/a.m4a")
        SITE.log.clear()
        again = self.get("/a.m4a")
        self.assertEqual((again["already"], again["path"], SITE.log), (True, first["path"], []))
        for key in ("title", "seconds", "sample_rate", "channels", "codec", "mb", "original", "sidecar"):
            self.assertEqual(again[key], first[key], key)
        self.assertFalse(self.get("/a.m4a", force=True)["already"])
        os.remove(first["original"])  # si la persona lo ha borrado, se vuelve a bajar
        for name in ("a (2) (original).m4a", "a (2).json", "a (2).wav"):
            os.remove(os.path.join(self.dir, name))
        self.assertFalse(self.get("/a.m4a")["already"])

    def test_si_se_borro_el_wav_sale_otra_vez_del_original(self):
        first = self.get("/a.m4a")
        before = read(first["path"])
        os.remove(first["path"])
        SITE.log.clear()
        self.events.clear()
        again = self.get("/a.m4a")
        self.assertEqual((again["already"], again["path"], SITE.log), (True, first["path"], []))
        self.assertEqual({s for s, _ in self.events}, {"decoding"})
        self.assertEqual(read(again["path"]), before)
        self.assertEqual(self.left(), ["a (original).m4a", "a.json", "a.wav"])
        self.assertEqual((again["sample_rate"], again["channels"], again["peak"]), (44100, 2, first["peak"]))
        with open(again["original"], "ab") as f:  # si el original ya no es el que se bajó, no se da por bueno
            f.write(b"x")
        self.assertFalse(self.get("/a.m4a")["already"])

    def test_elegir_el_nombre(self):
        self.assertEqual(os.path.basename(self.get("/e.mp3", title="Capítulo 1: Inicio")["path"]), "Capítulo 1 - Inicio.wav")

    def test_por_trozos_hls(self):
        got = self.get("/hls/lista.m3u8")
        self.assertTrue(got["original"].endswith(" (original).ts"))
        x, sr = read_wav(got["path"])
        ref = reference(FILES["a.m4a"], sr, 2)
        self.assertGreater(snr_db(x, ref, lag_of(x, ref)), 60)  # ni un hueco entre trozos

    def test_por_trozos_dash(self):
        got = self.get("/dash/lista.mpd")
        x, sr = read_wav(got["path"])
        ref = reference(FILES["a.m4a"], sr, 2)
        self.assertEqual((got["codec"], got["sample_rate"], got["channels"]), ("aac", 44100, 2))
        self.assertGreater(snr_db(x, ref, lag_of(x, ref)), 90)

    def test_por_trozos_cifrados(self):
        """HLS con AES-128, que es corriente y no es DRM: la clave se da a cualquiera. Un trozo de 2,6 MB tarda casi un
        minuto sin la biblioteca de cifrado y nada con ella."""
        start = time.monotonic()
        got = self.get("/cifrado/lista.m3u8")
        self.assertLess(time.monotonic() - start, 20)
        x, sr = read_wav(got["path"])
        ref = reference(FILES["largo.mp3"], sr, 2)
        self.assertGreater(snr_db(x, ref, lag_of(x, ref)), 90)

    def test_si_la_web_no_sabe_dar_tramos_se_dice(self):
        """Pide un tramo y le mandan el archivo entero: cada trozo traería toda la canción y saldría repetida."""
        SITE.whole.add("/uno/lista.ts")
        self.fails("format", self.get, "/uno/lista.m3u8")
        self.assertEqual(self.left(), [])
        SITE.whole.add("/largo.mp3")  # en un archivo normal da igual: si se corta, se empieza otra vez y listo
        SITE.cuts["/largo.mp3"] = (1000000, 1)
        self.assertEqual(sha(read(self.get("/largo.mp3")["original"])), sha(SITE.files["/largo.mp3"]))

    def test_si_falta_un_trozo_se_dice(self):
        del SITE.files["/hls/p1.ts"]
        self.fails("not_found", self.get, "/hls/lista.m3u8")
        self.assertEqual(self.left(), [])

    def test_sin_derechos_no_se_toca_la_red(self):
        for rights in (None, {"basis": "own"}, {"basis": "own", "confirmed": "sí"}):
            self.fails("rights", self.get, "/a.m4a", rights=rights)
        self.assertEqual((SITE.log, self.left(), self.events), ([], [], []))

    def test_licencia_abierta_sin_declarar_se_avisa(self):
        got = self.get("/a.m4a", rights={"basis": "open_license", "confirmed": True})
        self.assertTrue(any("licencia abierta" in w for w in got["warnings"]))
        self.assertEqual(self.get("/e.mp3")["warnings"], [])

    def test_una_declaracion_nueva_se_apunta_aunque_ya_este_bajado(self):
        """La persona cambia de «es mío» a «tiene licencia abierta»: cuenta lo último y queda constancia de lo anterior."""
        first = self.get("/a.m4a")
        old = json.loads(read(first["sidecar"]))["rights"]
        now = {"basis": "open_license", "confirmed": True, "note": "CC BY de Ana"}
        again = self.get("/a.m4a", rights=now)
        card = json.loads(read(first["sidecar"]))
        self.assertEqual((again["already"], card["rights"]["basis"], card["rights"]["note"]), (True, "open_license", "CC BY de Ana"))
        self.assertEqual(card["rights_history"], [old])
        self.assertTrue(any("licencia abierta" in w for w in again["warnings"]), again["warnings"])
        written = read(first["sidecar"])
        self.assertEqual(self.get("/a.m4a", rights=now)["warnings"], again["warnings"])
        self.assertEqual(read(first["sidecar"]), written)  # lo mismo otra vez no añade nada
        self.assertEqual(self.left(), ["a (original).m4a", "a.json", "a.wav"])

    def test_los_avisos_salen_tambien_cuando_ya_estaba_bajado(self):
        SITE.files["/corto.mp3"] = SITE.files["/largo.mp3"][:1200000]  # le falta la mitad: se aprovecha y se avisa
        first = self.get("/corto.mp3")
        self.assertTrue(any("cortado" in w for w in first["warnings"]), first["warnings"])
        self.assertEqual(self.get("/corto.mp3")["warnings"], first["warnings"])

    def test_la_web_dice_una_duracion_y_sale_otra(self):
        data = ('<!doctype html><html><head><title>Entrevista</title><script type="application/ld+json">{"@context":"https://schema.org",'
                '"@type":"VideoObject","name":"Entrevista","description":"x","uploadDate":"2026-01-01","duration":"%s","contentUrl":"%s"}'
                "</script></head><body></body></html>")
        SITE.files["/hora.html"] = (data % ("PT1H0M0S", SITE.url("/a.m4a"))).encode()
        SITE.files["/bien.html"] = (data % ("PT4S", SITE.url("/e.mp3"))).encode()
        doubt = [w for w in self.get("/hora.html")["warnings"] if "La web dice que dura 1:00:00 y han salido 0:03" in w]
        self.assertEqual(len(doubt), 1)
        self.assertEqual(self.get("/bien.html")["warnings"], [])  # un segundo arriba o abajo es normal

    def test_la_terminacion_la_pone_el_contenido(self):
        """Un MP3 que la web llama «lista.asx» (una lista de reproducción de Windows, que abre otras direcciones) se guarda
        como lo que es."""
        names = {"/v.asx": ".mp3", "/v.xml": ".mp3", "/v.swf": ".mp3", "/v.m4a": ".mp3", "/v.MP3": ".mp3"}
        for path in names:
            SITE.files[path] = SITE.files["/e.mp3"]
        SITE.files["/w.mp3"], names["/w.mp3"] = SITE.files["/a.m4a"], ".m4a"
        for path, want in names.items():
            with self.subTest(path):
                self.assertEqual(os.path.splitext(self.get(path)["original"])[1], want)
        self.assertEqual({os.path.splitext(n)[1] for n in self.left()}, {".json", ".wav", ".mp3", ".m4a"})

    def test_no_se_toca_ningun_archivo_de_la_persona(self):
        mine = {"a.json.tmp": b"mis apuntes", ".surge-apuntes": b"tampoco", "a.wav.tmp": b"ni esto"}
        for name, data in mine.items():
            with open(os.path.join(self.dir, name), "wb") as f:
                f.write(data)
        self.get("/a.m4a")
        self.get("/a.m4a", rights={"basis": "written_permission", "confirmed": True})
        links.clean_partials(self.dir)
        self.assertEqual({n: read(os.path.join(self.dir, n)) for n in mine}, mine)

    def test_direccion_firmada_de_punta_a_punta(self):
        signed = "token=abc&timestamp=1733300000&region=eu-west-1"
        link = links.parse_links("mira: %s?%s" % (SITE.url("/e.mp3"), signed))["links"][0]
        self.get(link["url"])
        self.assertEqual(set(SITE.queries), {signed})

    def test_carpeta_que_no_se_puede_usar(self):
        blocked = os.path.join(self.dir, "archivo")
        with open(blocked, "w") as f:
            f.write("no soy una carpeta")
        self.fails("cannot_write", links.download, SITE.url("/a.m4a"), blocked, rights=OWN)
        self.assertEqual((read(blocked), SITE.log), (b"no soy una carpeta", []))


class TroubleTest(SiteTest):
    def test_paginas_que_fallan(self):
        SITE.files.update({"/nada.html": page("Nada"), "/lista.html": page("Lista", "/a.m4a", "/e.mp3"),
                           "/vacio.xml": b'<?xml version="1.0"?><rss version="2.0"><channel><title>V</title></channel></rss>',
                           "/falso.mp3": b"<html>esto no es audio</html>" * 50})
        cases = {"/noesta.mp3": "not_found", "/nada.html": "no_media", "/estado/403": "forbidden", "/estado/429": "blocked",
                 "/estado/500": "server", "/estado/410": "removed", "/mudo.mp4": "no_audio", "/falso.mp3": "decode",
                 "/lista.html": "playlist", "/vacio.xml": "empty_playlist"}
        for path, code in cases.items():
            with self.subTest(path):
                self.fails(code, self.get, path)
                self.assertEqual(self.left(), [])

    def test_no_se_sale_a_la_red_local_por_una_redireccion(self):
        for target in ("http://localhost:%d/a.m4a" % SITE.server_port, "http://10.0.0.1/a", "http://169.254.169.254/latest",
                       "http://[::1]/a", "http://192.168.1.1/a.mp3"):
            with self.subTest(target):
                self.fails("local_address", self.get, "/redirige?a=" + target)
        self.assertEqual(SITE.asked("/a.m4a"), [])
        for target in ("file:///etc/passwd", "ftp://127.0.0.1/a"):
            with self.subTest(target), self.assertRaises(LinkError):
                self.get("/redirige?a=" + target)
        self.assertEqual(self.left(), [])

    def test_ni_por_un_video_incrustado(self):
        SITE.files["/trampa.html"] = page("Trampa", "http://localhost:%d/a.m4a" % SITE.server_port)
        self.fails("local_address", self.get, "/trampa.html")
        self.assertEqual((SITE.asked("/a.m4a"), self.left()), ([], []))

    def test_un_corte_se_arregla_solo(self):
        whole = SITE.files["/largo.mp3"]
        SITE.cuts["/largo.mp3"] = (len(whole) // 2, 1)
        got = self.get("/largo.mp3")
        self.assertEqual(sha(read(got["original"])), sha(whole))
        self.assertIn("bytes=%d-" % (len(whole) // 2), SITE.asked("/largo.mp3"))
        self.assertAlmostEqual(got["seconds"], 60, delta=0.1)

    def cut_and_fail(self):
        whole = SITE.files["/largo.mp3"]
        half = len(whole) // 2
        SITE.cuts["/largo.mp3"] = (half, 1)
        SITE.dying.add("/largo.mp3")
        error = self.fails("server", self.get, "/largo.mp3")
        SITE.broken.clear()
        self.assertEqual(len(self.partial()), 1)
        self.assertEqual(os.path.getsize(self.partial()[0]), half)
        SITE.log.clear()
        self.events = []
        return whole, half, error

    def test_reanudar_en_otra_sesion(self):
        whole, half, _ = self.cut_and_fail()
        got = self.get("/largo.mp3")
        self.assertEqual(sha(read(got["original"])), sha(whole))
        resumed = [(r, tag) for p, r, tag in SITE.log if r == "bytes=%d-" % half]
        self.assertEqual([tag for _, tag in resumed], ['"%s"' % hashlib.md5(whole).hexdigest()])  # If-Range
        self.assertNotIn("bytes=0-", [r for r in SITE.asked("/largo.mp3")][1:])
        first = next(d for s, d in self.events if s == "downloading")
        self.assertGreaterEqual(first["value"], 0.5)  # la barra sigue por donde iba
        self.assertEqual(self.left(), ["largo (original).mp3", "largo.json", "largo.wav"])

    def test_si_el_archivo_ha_cambiado_se_empieza_de_cero(self):
        whole, half, _ = self.cut_and_fail()
        other = whole[:1000] + bytes(b ^ 0x01 if n % 4000 == 0 else b for n, b in enumerate(whole[1000:]))
        SITE.files["/largo.mp3"] = other
        got = self.get("/largo.mp3")
        self.assertEqual(sha(read(got["original"])), sha(other))  # ni un trozo del de antes

    def test_una_conexion_que_se_corta_todo_el_rato(self):
        """Ocho cortes en un archivo de 2,4 MB: yt-dlp se rinde al quinto, pero cada vez había llegado algo más."""
        whole = SITE.files["/largo.mp3"]
        SITE.drops["/largo.mp3"] = 300000
        got = self.get("/largo.mp3")
        self.assertEqual(sha(read(got["original"])), sha(whole))
        starts = [int(r.split("=")[1].split("-")[0]) for r in SITE.asked("/largo.mp3") if r and r != "bytes=0-"]
        self.assertEqual(starts, list(range(300000, len(whole), 300000)))  # ni un byte pedido dos veces

    def test_si_cambia_entre_corte_y_corte_no_se_mezclan(self):
        """Mientras se insiste, la web publica otra versión del archivo: el resto se pide siempre con la marca de la que se
        estaba bajando, tanto en los reintentos de yt-dlp como en las vueltas de después."""
        whole = SITE.files["/largo.mp3"]
        other = whole[:1000] + bytes(b ^ 0x01 if n % 4000 == 0 else b for n, b in enumerate(whole[1000:]))
        for when in (3, 7):  # la primera petición solo mira, y yt-dlp hace cinco por vuelta
            with self.subTest(when):
                SITE.log.clear()
                SITE.files["/largo.mp3"], SITE.drops["/largo.mp3"] = whole, 300000
                SITE.swaps["/largo.mp3"] = (when, other)
                self.assertEqual(sha(read(self.get("/largo.mp3", force=True)["original"])), sha(other))

    def test_si_al_final_no_hay_manera_lo_bajado_se_guarda(self):
        """El mensaje promete que lo bajado no se pierde: tiene que ser verdad."""
        SITE.drops["/largo.mp3"] = 20000  # con esto no se avanza: se deja para otro momento
        error = self.fails("network", self.get, "/largo.mp3")
        self.assertIn("no se pierde", error.message)
        self.assertEqual([os.path.getsize(p) for p in self.partial()], [100000])
        SITE.drops.clear()
        SITE.log.clear()
        self.assertEqual(sha(read(self.get("/largo.mp3")["original"])), sha(SITE.files["/largo.mp3"]))
        self.assertIn("bytes=100000-", SITE.asked("/largo.mp3"))

    def test_hls_en_un_solo_archivo_se_reanuda_sin_repetir_nada(self):
        """Corte a mitad; luego la web da la lista pero no el sonido; a la tercera va bien. Tiene que salir lo mismo que de
        una vez, y no la canción repetida."""
        media, whole = "/uno/lista.ts", sha(read(self.get("/uno/lista.m3u8")["original"]))
        for at in (15000, 30000, 50000):
            with self.subTest(at):
                shutil.rmtree(self.dir)
                os.mkdir(self.dir)
                SITE.log.clear()
                SITE.cuts[media] = (at, 1)
                SITE.dying.add(media)
                self.fails("server", self.get, "/uno/lista.m3u8")
                self.assertTrue(self.partial())
                self.fails("server", self.get, "/uno/lista.m3u8")
                SITE.broken.clear()
                SITE.log.clear()
                self.assertEqual(sha(read(self.get("/uno/lista.m3u8")["original"])), whole)
                self.assertFalse([r for r in SITE.asked(media) if r.startswith("bytes=0-")])  # sigue por donde iba

    def test_si_la_lista_de_trozos_ha_cambiado_se_empieza_de_cero(self):
        for path, cut in (("/hls/lista.m3u8", "/hls/p2.ts"), ("/dash/lista.mpd", "/dash/chunk-stream0-00003.m4s")):
            with self.subTest(path):
                SITE.broken.add(cut)
                self.fails("server", self.get, path)
                self.assertTrue(self.partial())
                SITE.broken.clear()
                # La web lo ha vuelto a trocear: mismas direcciones, otro contenido.
                other = tempfile.mkdtemp(prefix="surge-prueba-", dir=MEDIA)
                kind = ["-f", "hls", "-hls_time", "0.7", "-hls_list_size", "0", "-hls_segment_filename", os.path.join(other, "p%d.ts")] \
                    if "hls" in path else ["-f", "dash", "-seg_duration", "0.7"]
                links_server.ffmpeg("-i", FILES["e.mp3"], "-c:a", "aac", *kind, os.path.join(other, os.path.basename(path)))
                SITE.files.update({os.path.dirname(path) + "/" + n: read(os.path.join(other, n)) for n in os.listdir(other)})
                resumed = sha(read(self.get(path)["original"]))
                self.assertEqual(resumed, sha(read(self.get(path, force=True)["original"])))

    def test_un_fallo_raro_no_tira_lo_bajado_pero_tampoco_atasca(self):
        """Si no se sabe qué ha pasado, se guarda lo que ha llegado. Si a la siguiente no llega nada más, puede que lo que
        estorbe sea justo eso: se borra y la próxima vez se empieza de cero."""
        def broken(op, request, *args, **kwargs):
            for name, data in (("audio.0.mp3.part", bytes(1000)), ("estado.json", b"{}")):
                with open(os.path.join(request["work"], name), "wb") as f:
                    f.write(data)
            raise LinkError("unknown", "algo que yt-dlp no decía antes")

        with mock.patch.object(links, "run_child", broken):
            self.fails("unknown", self.get, "/largo.mp3")
            self.assertEqual(len(self.partial()), 1)
            self.fails("unknown", self.get, "/largo.mp3")
            self.assertEqual(self.left(), [])

    def test_otra_ventana_acaba_justo_cuando_esta_empieza(self):
        """La otra borra la carpeta de trabajo entre que esta la crea y la usa."""
        real, gone = os.makedirs, []

        def vanishing(path, *args, **kwargs):
            real(path, *args, **kwargs)
            if len(gone) < 3:
                gone.append(path)
                shutil.rmtree(path)

        with mock.patch.object(os, "makedirs", vanishing):
            self.assertFalse(self.get("/a.m4a")["already"])
        self.assertEqual((len(gone), self.left()), (3, ["a (original).m4a", "a.json", "a.wav"]))

    def test_si_otra_ventana_la_esta_barriendo_se_espera(self):
        """Quien quita restos coge el cerrojo un momento: eso no es «ya se está bajando»."""
        work, lock = links._claim(self.dir, "x")
        threading.Timer(0.2, links._discard, (work, lock)).start()
        again, mine = links._claim(self.dir, "x")
        self.addCleanup(mine.release)
        self.assertEqual((again, mine.real(), os.path.isdir(work)), (work, True, True))

    def test_el_cerrojo_de_una_carpeta_borrada_no_vale(self):
        """Se coge el cerrojo de un archivo que la otra ventana acaba de borrar: una tercera podría coger el nuevo y habría
        dos bajando en el mismo sitio."""
        real, gone = links._Lock.acquire, []

        def late(lock):
            got = real(lock)
            if not gone:
                gone.append(lock.path)
                shutil.rmtree(os.path.dirname(lock.path))
            return got

        with mock.patch.object(links._Lock, "acquire", late):
            self.assertFalse(self.get("/a.m4a")["already"])
        self.assertEqual(self.left(), ["a (original).m4a", "a.json", "a.wav"])

    def test_una_pagina_enorme_no_se_come_la_memoria(self):
        """400 MB de espacios que comprimidos ocupan 0,4: sin tope, un solo enlace deja el ordenador sin memoria."""
        pack, block = zlib.compressobj(9, zlib.DEFLATED, 31), b" " * (1 << 20)
        SITE.files["/bomba.html"] = b"".join([pack.compress(block) for _ in range(400)] + [pack.flush()])
        SITE.bombs.add("/bomba.html")
        top, stop = [0], threading.Event()

        def watch():
            while not stop.wait(0.05):
                for pid in set(children_alive()) - self.before:
                    try:
                        with open("/proc/%d/statm" % pid) as f:
                            top[0] = max(top[0], int(f.read().split()[1]) * 4096 / 1e6)
                    except OSError:
                        pass

        watcher = threading.Thread(target=watch)
        watcher.start()
        try:
            with mock.patch.object(links, "MAX_MEMORY_MB", 300, create=True):  # para mirar los datos, la mitad
                error = self.fails("too_heavy", links.info, SITE.url("/bomba.html"))
                self.fails("too_heavy", self.get, "/bomba.html")
        finally:
            stop.set()
            watcher.join()
        self.assertIn("memoria", error.message)
        self.assertEqual((error.retry, self.left()), ("no", []))
        self.assertLess(top[0], 500)

    def test_bajando_no_se_deja_el_disco_a_cero(self):
        from surge_voice import links_child

        with mock.patch.object(shutil, "disk_usage", lambda path: mock.Mock(free=150e6)), self.assertRaises(LinkError) as e:
            links_child.Meter(1000)({"status": "downloading", "downloaded_bytes": 1000000, "total_bytes": 30000000})
        self.assertEqual(e.exception.code, "disk_full")
        self.assertIn("229 MB", e.exception.message)  # lo que falta por bajar y los 200 que siempre se dejan

    def test_ficha_de_reanudar_estropeada(self):
        whole, half, _ = self.cut_and_fail()
        with open(os.path.join(os.path.dirname(self.partial()[0]), "estado.json"), "w") as f:
            f.write("{roto")
        self.assertEqual(sha(read(self.get("/largo.mp3")["original"])), sha(whole))

    def test_lo_que_quedo_a_medias_se_puede_borrar(self):
        self.cut_and_fail()
        with open(os.path.join(self.dir, "mio.mp3"), "w") as f:
            f.write("mio")
        self.assertEqual(links.clean_partials(self.dir, 7), 0.0)  # es de hoy: se respeta
        self.assertGreater(links.clean_partials(self.dir), 1.0)
        self.assertEqual(self.left(), ["mio.mp3"])

    def cancel_when(self, ready, path, **kwargs):
        """Cancela en cuanto ready() dice que sí. Devuelve los segundos que tarda en parar."""
        asked = []

        def cancel():
            if not asked and ready():
                asked.append(time.monotonic())
            return bool(asked)

        self.fails("cancelled", self.get, path, cancel=cancel, **kwargs)
        took = time.monotonic() - asked[0]
        self.assertLess(took, 2.0)
        self.assertEqual(self.left(), [])  # ni restos ni carpeta de trabajo
        return took

    def test_cancelar_bajando(self):
        SITE.speeds["/largo.mp3"] = 200000
        self.cancel_when(lambda: any(s == "downloading" and d["mb"] > 0 for s, d in self.events), "/largo.mp3")

    def test_cancelar_con_la_web_callada(self):
        SITE.silent.add("/a.m4a")
        self.cancel_when(lambda: SITE.asked("/a.m4a"), "/a.m4a")

    def test_si_la_web_se_atasca_se_avisa_y_se_puede_cancelar(self):
        SITE.stalls["/largo.mp3"] = 900000
        self.cancel_when(lambda: any(s == "waiting" for s, _ in self.events), "/largo.mp3")
        self.assertTrue(4 < next(d["idle"] for s, d in self.events if s == "waiting") < 8)

    def test_cancelar_nada_mas_empezar(self):
        self.cancel_when(lambda: True, "/a.m4a")

    def long_one(self):
        """40 minutos: da tiempo a que pase algo mientras se convierte."""
        big = os.path.join(MEDIA, "enorme.m4a")
        if not os.path.exists(big):
            links_server.ffmpeg("-f", "lavfi", "-i", "anoisesrc=r=48000:d=2400:a=0.2", "-ac", "2", "-c:a", "aac", "-b:a", "32k", big)
        SITE.files["/enorme.m4a"] = read(big)
        return "/enorme.m4a"

    def test_cancelar_convirtiendo(self):
        self.cancel_when(lambda: any(s == "decoding" for s, _ in self.events), self.long_one())

    @unittest.skipUnless(PROC, "necesita /proc para ver los procesos")
    def test_si_revienta_al_convertir_no_se_vuelve_a_bajar(self):
        path = self.long_one()

        def crash(state, data):
            if state == "decoding":
                for pid in set(children_alive()) - self.before:
                    os.kill(pid, signal.SIGKILL)

        self.fails("crash", self.get, path, progress=crash)
        names = sorted(os.path.basename(n) for n in self.left()[1:])
        self.assertEqual((len(names), names[0][:6], names[1:]), (3, "audio.", ["candado", "estado.json"]))  # ni medio WAV
        SITE.log.clear()
        self.assertEqual(sha(read(self.get(path)["original"])), sha(SITE.files[path]))
        self.assertEqual(SITE.asked(path), [None])  # solo mira qué es

    def test_tope_de_tamano(self):
        size = len(SITE.files["/largo.mp3"]) / 1e6
        error = self.fails("too_big", self.get, "/largo.mp3", limits={"max_mb": 1})
        self.assertIn("tope está en 1 MB", error.message)
        self.assertIn("Ocupa %d MB" % round(size), error.message)
        self.assertEqual(self.left(), [])
        SITE.unsized.add("/largo.mp3")  # la web no dice cuánto ocupa: se para al llegar al tope
        SITE.speeds["/largo.mp3"] = 4000000
        self.fails("too_big", self.get, "/largo.mp3", limits={"max_mb": 1})
        self.assertLess(max(d["mb"] for s, d in self.events if s == "downloading"), 1.6)
        self.assertEqual(self.left(), [])

    def test_tope_de_duracion(self):
        error = self.fails("too_long", self.get, "/largo.mp3", limits={"max_minutes": 0.5})
        self.assertIn("Dura 1 min y el tope está en 30 segundos", error.message)
        self.assertEqual(self.left(), [])

    def test_sin_tamano_declarado(self):
        SITE.unsized.add("/a.m4a")
        self.assertEqual(sha(read(self.get("/a.m4a")["original"])), sha(SITE.files["/a.m4a"]))

    def test_dos_ventanas_con_el_mismo_enlace(self):
        SITE.speeds["/largo.mp3"] = 400000
        stop, result = [], []
        one = threading.Thread(target=lambda: result.append(self.assertRaises(LinkError, self.get, "/largo.mp3",
                                                                              cancel=lambda: bool(stop))))
        one.start()
        try:
            self.assertTrue(links_server.wait_until(lambda: SITE.asked("/largo.mp3")))
            self.fails("busy", self.get, "/largo.mp3")
        finally:
            stop.append(1)
            one.join()
        self.assertEqual(self.left(), [])


class ListTest(SiteTest):
    def feed(self, n, name="/podcast.xml"):
        item = "<item><title>Capítulo %d</title><link>%s</link><enclosure url=\"%s\" type=\"audio/mpeg\"/></item>"
        body = "".join(item % (i, SITE.url("/cap%d.mp3" % i), SITE.url("/cap%d.mp3" % i)) for i in range(1, n + 1))
        SITE.files[name] = ('<?xml version="1.0" encoding="utf-8"?><rss version="2.0"><channel><title>Mi pódcast</title>%s'
                            "</channel></rss>" % body).encode()

    def test_lista_para_elegir(self):
        self.feed(3)
        SITE.files["/cap2.mp3"] = SITE.files["/e.mp3"]
        got = links.info(SITE.url("/podcast.xml"))
        self.assertEqual((got["kind"], got["title"], got["total"], got["truncated"]), ("playlist", "Mi pódcast", 3, False))
        self.assertEqual([i["title"] for i in got["items"]], ["Capítulo 1", "Capítulo 2", "Capítulo 3"])
        self.assertEqual(SITE.asked("/cap2.mp3"), [])  # mirar la lista no baja nada
        chosen = got["items"][1]
        done = self.get(chosen["url"], title=chosen["title"])
        self.assertEqual(os.path.basename(done["path"]), "Capítulo 2.wav")

    def test_lista_larga_ensena_100(self):
        self.feed(130)
        got = links.info(SITE.url("/podcast.xml"))
        self.assertEqual((len(got["items"]), got["truncated"]), (100, True))
        self.assertEqual(len(links.info(SITE.url("/podcast.xml"), limit=5)["items"]), 5)

    def test_lista_vacia(self):
        self.feed(0)
        self.fails("empty_playlist", links.info, SITE.url("/podcast.xml"))

    def test_datos_de_un_video(self):
        SITE.files["/v.html"] = page("Mi canción", "/h.mp4")
        before = set(os.listdir(tempfile.gettempdir()))
        got = links.info(SITE.url("/v.html"))
        self.assertEqual((got["kind"], got["title"], got["live"], got["ext"]), ("video", "Mi canción", False, "mp4"))
        self.assertFalse([n for n in set(os.listdir(tempfile.gettempdir())) - before if n.startswith("surge-")])

    def test_mirar_tambien_se_cancela(self):
        SITE.silent.add("/a.m4a")
        start = []

        def cancel():
            if SITE.asked("/a.m4a") and not start:
                start.append(time.monotonic())
            return bool(start)

        self.fails("cancelled", links.info, SITE.url("/a.m4a"), cancel)
        self.assertLess(time.monotonic() - start[0], 2)


def worker(order, req, folder, **popen):
    """Lanza voice_worker.py igual que la app: python -I voice_worker.py <orden> <peticion.json>."""
    path = os.path.join(folder, "peticion.json")
    with open(path, "w", encoding="utf-8") as f:
        json.dump(req, f)
    return subprocess.Popen([sys.executable, "-I", WORKER, order, path], stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            stdin=subprocess.DEVNULL, **popen)


class IsolationTest(SiteTest):
    def test_no_lee_la_configuracion_ni_los_complementos_del_equipo(self):
        home, mark = tempfile.mkdtemp(prefix="surge-prueba-"), os.path.join(self.dir, "MARCA")
        self.addCleanup(shutil.rmtree, home, ignore_errors=True)
        evil = "open(%r, 'a').write('complemento')\n" % mark
        plugin = os.path.join(home, ".config", "yt-dlp", "plugins", "malo", "yt_dlp_plugins", "extractor")
        os.makedirs(plugin)
        for folder in (plugin, home):
            with open(os.path.join(folder, "malo.py" if folder == plugin else "sitecustomize.py"), "w") as f:
                f.write(evil)
        with open(os.path.join(home, ".config", "yt-dlp", "config"), "w") as f:
            f.write("--exec 'echo orden >> %s'\n-o %s\n" % (mark, os.path.join(self.dir, "ROBADO.%(ext)s")))
        env = {"HOME": home, "XDG_CONFIG_HOME": os.path.join(home, ".config"), "APPDATA": os.path.join(home, ".config"),
               "PYTHONPATH": home, "YTDLP_NO_PLUGINS": ""}
        old = {k: os.environ.get(k) for k in env}
        os.environ.update(env)
        try:
            self.get("/e.mp3")
            self.assertEqual(self.left(), ["e (original).mp3", "e.json", "e.wav"])
            if os.name != "nt":  # con yt-dlp llamado de la forma normal sí se cae en la trampa: la prueba prueba algo
                subprocess.run([sys.executable, "-m", "yt_dlp", "-q", SITE.url("/e.mp3")], timeout=60, check=False)
                self.assertIn("complemento", read(mark).decode())
                self.assertIn("orden", read(mark).decode())
        finally:
            for k, v in old.items():
                os.environ.pop(k) if v is None else os.environ.update({k: v})

    def test_el_guardian_no_deja_lanzar_programas_ni_mirar_en_casa(self):
        code = """
import os, socket, subprocess, sys, urllib.request
sys.path.insert(0, %r)
os.environ.pop("SURGE_LINKS_TEST_LOCAL", None)
from surge_voice import links_child
sys.addaudithook(links_child.GUARD)
def allowed(f):
    try: f(); return True
    except (PermissionError, AttributeError): return False
    except OSError: return True
def tcp(host, port=9):
    s = socket.socket(); s.settimeout(0.2)
    try: s.connect((host, port))
    finally: s.close()
def udp(host):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.sendto(b"x", (host, 9))
engine = links_child.js_engine()
print([allowed(f) for f in (
    lambda: subprocess.run([sys.executable, "-c", "0"]), lambda: os.system("true"), lambda: os.fork(),
    lambda: subprocess.run(["ffmpeg", "-version"], capture_output=True), lambda: tcp("127.0.0.1"), lambda: tcp("localhost"),
    lambda: tcp("10.0.0.1"), lambda: tcp("192.168.0.1"), lambda: tcp("169.254.169.254"), lambda: udp("192.168.0.1"),
    lambda: urllib.request.urlopen("file:///etc/hostname"), lambda: urllib.request.urlopen("http://192.168.0.1/"))])
print(allowed(lambda: subprocess.run([engine, "--version"], capture_output=True, check=True)))
""" % os.path.dirname(WORKER)
        env = {k: v for k, v in os.environ.items() if k.lower() not in ("http_proxy", "https_proxy", "all_proxy")}
        out = subprocess.run([sys.executable, "-I", "-c", code], capture_output=True, text=True, timeout=60, env=env)
        self.assertEqual(out.stdout.split("\n")[:2], [str([False] * 12), "True"], out.stderr)

    def test_el_guardian_con_las_ordenes_como_las_escribe_windows(self):
        """Allí la orden llega entera en un texto, con comillas si la ruta lleva espacios. Solo prueba esa lógica: no
        sustituye a probarlo en Windows."""
        from surge_voice.links_child import Guard

        for engine in ("C:\\Users\\Ana López\\env\\Scripts\\deno.exe", "C:\\env\\Scripts\\deno.exe"):
            guard = Guard(engine)
            for args in (["--version"], ["run", "--no-prompt", "-"], []):
                guard("_winapi.CreateProcess", (None, subprocess.list2cmdline([engine, *args]), None))
            for bad in (engine + ".bat run", "cmd.exe /c " + engine, "\"%s.bat\" run" % engine, engine[:-4] + " run", ""):
                with self.subTest(bad), self.assertRaises(PermissionError):
                    guard("subprocess.Popen", (None, bad, None, None))
        with self.assertRaises(PermissionError):
            Guard(None)("subprocess.Popen", (None, "deno.exe run", None, None))

    @unittest.skipUnless(PROC, "necesita /proc para ver los procesos")
    def test_si_la_app_mata_al_trabajador_no_queda_nada(self):
        """Es como la app cancela hoy: cierra el proceso de golpe."""
        SITE.speeds["/largo.mp3"] = 200000
        out = os.path.join(self.dir, "salida")
        proc = worker("links-get", {"links": [{"id": "1", "url": SITE.url("/largo.mp3"), "rights": OWN}], "out_dir": out}, self.dir)
        for line in proc.stdout:
            if b'"downloading"' in line:
                break
        self.assertTrue(set(children_alive()) - self.before)
        start = time.monotonic()
        proc.kill()
        proc.wait()
        proc.stdout.close()
        self.assertTrue(links_server.wait_until(lambda: not set(children_alive()) - self.before, 5))
        self.assertLess(time.monotonic() - start, 3)
        self.assertEqual(os.listdir(out), [])

    @unittest.skipUnless(PROC, "necesita /proc para ver los procesos")
    def test_si_la_app_mata_al_trabajador_y_se_vuelve_a_pedir_lo_mismo(self):
        """El proceso que se queda solo tarda medio segundo en limpiar. Si la persona ya ha vuelto a pulsar «Bajar», esa
        carpeta de trabajo es del intento nuevo y no se toca."""
        SITE.speeds["/largo.mp3"] = 1500000
        request = tempfile.mkdtemp(prefix="surge-prueba-", dir=MEDIA)
        proc = worker("links-get", {"links": [{"id": "1", "url": SITE.url("/largo.mp3"), "rights": OWN}], "out_dir": self.dir},
                      request)
        for line in proc.stdout:
            if b'"downloading"' in line:
                break
        proc.kill()
        proc.wait()
        proc.stdout.close()
        self.assertEqual(sha(read(self.get("/largo.mp3")["original"])), sha(SITE.files["/largo.mp3"]))
        self.assertEqual(self.left(), ["largo (original).mp3", "largo.json", "largo.wav"])

    @unittest.skipUnless(PROC, "necesita /proc para ver los procesos")
    def test_si_la_descarga_revienta_se_dice_y_se_puede_seguir(self):
        SITE.speeds["/largo.mp3"] = 1500000

        def crash(state, data):
            if state == "downloading" and data["mb"] > 0.5:
                for pid in set(children_alive()) - self.before:
                    os.kill(pid, signal.SIGKILL)

        self.fails("crash", self.get, "/largo.mp3", progress=crash)
        self.assertEqual(self.left(), [])  # no se sabe cómo quedó lo bajado: se empieza otra vez
        SITE.speeds.clear()
        self.assertEqual(sha(read(self.get("/largo.mp3")["original"])), sha(SITE.files["/largo.mp3"]))

    def test_si_se_corta_todo_al_guardar_no_queda_nada_a_medias(self):
        """El trabajador muere justo después de cada paso con el que coloca los archivos (se va la luz, la app lo cierra).
        En la carpeta de la persona nunca queda un archivo vacío ni un audio sin su ficha."""
        code = """
import builtins, os, sys
sys.path.insert(0, %r)
from surge_voice import links
left = [int(sys.argv[3])]
def deadly(real, counts=lambda *a: True):
    def call(*args, **kwargs):
        out = real(*args, **kwargs)
        if counts(*args):
            left[0] -= 1
            if not left[0]:
                os._exit(9)
        return out
    return call
os.link, os.rename, os.replace = deadly(os.link), deadly(os.rename), deadly(os.replace)
builtins.open = deadly(open, lambda path, mode="r", *a: "x" in mode)
links.download(sys.argv[1], sys.argv[2], rights={"basis": "own", "confirmed": True}, wav=True)
""" % os.path.dirname(WORKER)
        for step in range(1, 30):
            with self.subTest(step):
                folder = os.path.join(self.dir, str(step))
                status = subprocess.run([sys.executable, "-I", "-c", code, SITE.url("/a.m4a"), folder, str(step)], timeout=60).returncode
                files = [n for n in os.listdir(folder) if os.path.isfile(os.path.join(folder, n))]
                self.assertEqual([n for n in files if not os.path.getsize(os.path.join(folder, n))], [])
                named = [n for card in files if card.endswith(".json") for n in json.loads(read(os.path.join(folder, card)))["files"].values()]
                self.assertEqual(set(files) - {n for n in files if n.endswith(".json")} - set(named), set())
                if status == 0:
                    break
                self.assertEqual(status, 9)
                # Y el siguiente intento va bien y se lleva por delante lo que quedara escondido.
                self.assertTrue(os.path.getsize(links.download(SITE.url("/a.m4a"), folder, rights=OWN, wav=True)["path"]))
                links.clean_partials(folder, links.KEEP_PARTIAL_DAYS)
                self.assertEqual([n for n in os.listdir(folder) if n.startswith(".")], [])
        self.assertGreater(step, 2)

    @unittest.skipUnless(PROC, "necesita /proc para ver los procesos")
    def test_matar_a_media_decode_no_deja_restos(self):
        source, out = os.path.join(self.dir, "largo.mp3"), os.path.join(self.dir, "salida")
        shutil.copy(FILES["largo.mp3"], source)
        for wait in (0.05, 0.3):
            with self.subTest(wait):
                proc = worker("media-decode", {"in": source, "out": os.path.join(out, "x.wav")}, self.dir)
                self.assertTrue(links_server.wait_until(lambda: set(children_alive()) - self.before))
                time.sleep(wait)
                proc.kill()
                proc.wait()
                proc.stdout.close()
                self.assertTrue(links_server.wait_until(lambda: not set(children_alive()) - self.before, 5))
                self.assertIn(os.listdir(out), ([], ["x.wav"]))
        # Tan pronto que aún no hay nadie que limpie: queda la carpeta de trabajo, y se la lleva la siguiente conversión.
        os.makedirs(os.path.join(out, links.WORK_PREFIX + "0123456789abcdef"))
        links.convert(FILES["e.mp3"], os.path.join(out, "y.wav"))
        self.assertEqual([n for n in os.listdir(out) if n != "x.wav"], ["y.wav"])

    def test_no_se_manda_nada_que_identifique_a_la_persona(self):
        self.get("/a.m4a")
        sent = json.dumps(SITE.agents).lower()
        for word in ("surge", "ricjuram", "cookie", "authorization", "x-forwarded-for", "referer", socket_name()):
            self.assertNotIn(word, sent)


def socket_name():
    import socket

    return socket.gethostname().lower()


class PipeTest(unittest.TestCase):
    def test_vigilar_la_entrada_no_para_a_los_demas(self):
        """Un hilo espera a que se cierre la entrada mientras otro carga numpy. En Windows, si ese hilo se queda leyendo, el
        otro no vuelve nunca: la canción bajaba entera y se quedaba ahí para siempre."""
        code = ("import os, sys, threading, time; sys.path.insert(0, %r); from surge_voice import links_child as c; "
                "t = threading.Thread(target=c._until_closed, daemon=True); t.start(); time.sleep(0.4); "
                "os.fstat(0); import numpy; print('sigue', flush=True); t.join(20); print('cerrada', not t.is_alive(), flush=True); os._exit(0)"
                % os.path.dirname(HERE))
        p = subprocess.Popen([sys.executable, "-c", code], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.addCleanup(p.stdout.close)
        self.addCleanup(p.kill)
        said = []
        reader = threading.Thread(target=lambda: said.extend(p.stdout.readline().strip() for _ in range(1)), daemon=True)
        reader.start()
        reader.join(60)
        self.assertEqual(said, [b"sigue"], "se ha quedado parado")
        p.stdin.close()  # y en cuanto se cierra, se entera
        self.assertEqual(p.stdout.readline().strip(), b"cerrada True")


class BatchTest(unittest.TestCase):
    """El reparto de una tanda larga, sin red: links.download se sustituye por uno que solo apunta quién lo llama."""

    def setUp(self):
        from surge_voice import commands_links

        self.module, self.said, self.calls, self.already = commands_links, [], [], set()
        self.saved = commands_links._emit, commands_links.PAUSE_SECONDS, links.download, links.info
        commands_links._emit = lambda **e: self.said.append(e)
        commands_links.PAUSE_SECONDS = 0.02
        links.download = self.download

    def tearDown(self):
        self.module._emit, self.module.PAUSE_SECONDS, links.download, links.info = self.saved

    def download(self, url, folder, progress, cancel, limits, rights, **options):
        self.calls.append(url)
        if "bloqueado" in url:
            raise LinkError("blocked")
        if "sorpresa" in url:
            raise KeyError("algo que no estaba previsto")
        progress("downloading", {"value": 0.5, "mb": 1, "mb_total": 2, "speed": 1, "eta": 2})
        return {"id": url[-11:], "title": "x", "already": url in self.already, "mb": 1, "seconds": 60}

    def run_batch(self, urls):
        with tempfile.TemporaryDirectory(prefix="surge-prueba-") as d:
            self.module.cmd_get({"links": [{"id": str(n), "url": u, "rights": OWN} for n, u in enumerate(urls)], "out_dir": d})
        return self.said[-1]

    def pauses(self):
        return sum(1 for e in self.said if str(e.get("stage", "")).startswith("Pausa"))

    def test_lo_que_falta_cuenta_con_el_que_se_esta_bajando(self):
        """Si no se sabe lo que le queda a un enlace, se supone que tardará como los otros. Antes no se sumaba, y en el último
        ponía que faltaban 0 segundos hasta el final."""
        batch = self.module.Batch({}, self.id(), 3)
        with mock.patch.object(self.module.time, "monotonic", lambda: 100.0):
            batch.started = 96.0  # este lleva 4 segundos
            self.assertIsNone(batch._left(0))  # el primero: aún no hay con qué comparar
            self.assertEqual(batch._left(0, 6), 6 + 10 + 10)
            batch.times = [10.0]
            self.assertEqual((batch._left(1), batch._left(2), batch._left(2, 3)), (6 + 10, 6, 3))
            batch.started = 80.0  # ya tarda más que el otro: no se inventa un número
            self.assertIsNone(batch._left(2))

    def test_pausas_solo_en_tandas_largas_de_youtube(self):
        urls = ["https://youtu.be/%011d" % n for n in range(15)]
        self.assertEqual((self.run_batch(urls)["done"], self.pauses()), (15, 5))
        self.said.clear()
        self.run_batch(["https://ejemplo.com/%d.mp3" % n for n in range(15)])
        self.assertEqual(self.pauses(), 0)
        self.said.clear()
        self.already = {"https://www.youtube.com/watch?v=%011d" % n for n in range(15)}  # ya bajados: nada que esperar
        self.run_batch(urls)
        self.assertEqual(self.pauses(), 0)

    def test_una_web_que_frena_no_estropea_las_demas(self):
        end = self.run_batch(["https://a.com/bloqueado", "https://a.com/otro", "https://b.com/uno"])
        self.assertEqual([i.get("code", i["state"]) for i in end["items"]], ["blocked", "blocked", "done"])
        self.assertEqual(self.calls, ["https://a.com/bloqueado", "https://b.com/uno"])

    def test_links_check_cuenta_que_la_autocomprobacion_ha_fallado(self):
        def broken(*args, **kwargs):
            raise LinkError("crash", "se ha roto")

        ready = {"ready": True, "missing": [], "message": ""}  # con todo instalado, lo esté o no en este equipo
        with mock.patch.object(links, "run_child", broken), mock.patch.object(links_tools, "check", lambda: dict(ready)):
            self.module.cmd_check({"selftest": True})
        state = self.said[-1]
        self.assertEqual((state["event"], state["ready"], state["selftest"]["ok"]), ("result", False, False))
        self.assertIn("Repara", state["message"])

    def test_si_falta_la_lista_de_paquetes_se_dice(self):
        """Un instalador al que se le olvida requirements-enlaces.txt: pulsar «Instalar» no haría nada y no se sabría por qué."""
        with mock.patch.object(links_tools, "REQUIREMENTS", os.path.join(HERE, "no-existe.txt")):
            with mock.patch.object(links_tools, "installed", lambda: dict.fromkeys(links_tools.PACKAGES, "")):
                with self.assertRaises(LinkError) as e:
                    self.module.cmd_check({})
        self.assertEqual(e.exception.code, "app_incomplete")
        self.assertIn("Vuelve a descargar", e.exception.message)

    def test_un_fallo_imprevisto_no_tumba_la_tanda(self):
        end = self.run_batch(["https://a.com/sorpresa", "https://b.com/uno"])
        self.assertEqual([i.get("code", i["state"]) for i in end["items"]], ["unknown", "done"])
        self.assertIn("KeyError", end["items"][0]["detail"])

    def test_tiempo_que_falta(self):
        self.run_batch(["https://ejemplo.com/%d.mp3" % n for n in range(4)])
        left = [e["eta"] for e in self.said if e["event"] == "progress" and "eta" in e]
        self.assertEqual(len(left), 4)
        self.assertEqual(left[0], 8)  # quedan 2 s de este y tres más como este
        self.assertEqual(left, sorted(left, reverse=True))
        self.assertEqual(left[-1], 2)

    def test_no_se_miran_doscientos_videos_de_golpe(self):
        seen = []

        def info(url, cancel, limit):
            seen.append(url)
            if len(seen) == 5:
                raise LinkError("blocked")
            return {"id": "x", "kind": "video"}

        links.info = info
        many = [{"id": str(n), "url": "https://youtu.be/%011d" % n} for n in range(70)]
        self.module.cmd_info({"links": many})
        states = [i["state"] for i in self.said[-1]["items"]]
        self.assertEqual((len(states), states.count("later")), (70, 70 - self.module.MAX_LOOKUPS))
        self.assertLess(len(seen), 10)  # al frenar YouTube se deja de preguntar


class CommandTest(SiteTest):
    def run_order(self, order, req, exit_code=0):
        proc = worker(order, req, self.work)
        out, _ = proc.communicate(timeout=100)
        self.assertEqual(proc.returncode, exit_code, out.decode()[-800:])
        out.decode("ascii")  # la app lee línea a línea: ni tildes sueltas ni nada que no sea JSON
        self.assertNotIn(b": null", out)  # en C++, leer un null como número es una excepción
        events = [json.loads(line) for line in out.splitlines()]
        self.assertTrue(all(isinstance(e.get("event"), str) for e in events))
        self.assertEqual(events[-1]["event"], "error" if exit_code else "result")
        return events

    def setUp(self):
        super().setUp()
        self.work = tempfile.mkdtemp(prefix="surge-prueba-")
        self.addCleanup(shutil.rmtree, self.work, ignore_errors=True)

    def link(self, name, path, rights=OWN):
        return {"id": name, "url": SITE.url(path), "rights": rights}

    def test_contrato_de_links_get(self):
        SITE.files["/v.html"] = page("Mi vídeo ñ", "/h.mp4")
        events = self.run_order("links-get", {"out_dir": os.path.join(self.dir, "Mis enlaces"), "max_minutes": 60, "max_mb": 200, "links": [
            self.link("uno", "/a.m4a"), self.link("mal", "/noesta.mp3"), self.link("sin", "/e.mp3", {"basis": "own"}),
            self.link("dos", "/v.html"), self.link("otra-vez", "/a.m4a?utm_source=x"),
            {"id": "local", "url": "http://192.168.1.1/x.mp3", "rights": OWN}]})
        items = [e for e in events if e["event"] == "item"]
        self.assertEqual([e["state"] for e in items if e["id"] == "uno"][:1], ["info"])
        last = {e["id"]: e for e in items}
        self.assertEqual({k: v["state"] for k, v in last.items()},
                         {"uno": "done", "mal": "error", "sin": "error", "dos": "done", "otra-vez": "done", "local": "error"})
        self.assertEqual([last[k]["code"] for k in ("mal", "sin", "local")], ["not_found", "rights", "local_address"])
        self.assertTrue(all(last[k]["message"] and last[k]["retry"] for k in ("mal", "sin", "local")))
        for name, title in (("uno", "a"), ("dos", "Mi vídeo ñ")):
            done = last[name]
            self.assertEqual((done["title"], done["sample_rate"], done["channels"]), (title, 44100, 2))
            self.assertTrue(all(os.path.isfile(done[k]) for k in ("path", "original", "sidecar")))
            self.assertAlmostEqual(done["seconds"], 3.0, delta=0.05)
            down = [e for e in items if e["id"] == name and e["state"] == "downloading"]
            self.assertTrue(down and all({"value", "mb", "mb_total"} <= set(e) for e in down))
            self.assertTrue([e for e in items if e["id"] == name and e["state"] == "decoding"])
        self.assertEqual((last["otra-vez"]["duplicate_of"], last["otra-vez"]["path"]), ("uno", last["uno"]["path"]))
        values = [e["value"] for e in events if e["event"] == "progress"]
        self.assertEqual((values, values[-1]), (sorted(values), 1.0))
        end = events[-1]
        self.assertEqual((end["done"], end["failed"], end["cancelled"], len(end["items"])), (3, 3, 0, 6))
        self.assertEqual(SITE.asked("/e.mp3"), [])  # sin derechos declarados, ni se pregunta

    def test_el_mismo_enlace_dos_veces_con_otra_declaracion(self):
        other = {"basis": "written_permission", "confirmed": True, "note": "Correo de Ana"}
        end = self.run_order("links-get", {"out_dir": self.dir, "force": True, "links": [
            self.link("1", "/a.m4a"), self.link("2", "/a.m4a", other)]})[-1]
        self.assertEqual((end["done"], end["items"][1]["duplicate_of"]), (2, "1"))
        self.assertEqual(self.left(), ["a (original).m4a", "a.json", "a.wav"])
        card = json.loads(read(os.path.join(self.dir, "a.json")))
        self.assertEqual((card["rights"]["note"], [r["basis"] for r in card["rights_history"]]), ("Correo de Ana", ["own"]))

    def test_cancelar_uno_y_luego_todo(self):
        SITE.speeds.update({"/largo.mp3": 300000})
        SITE.files["/otro.mp3"], SITE.speeds["/otro.mp3"] = SITE.files["/largo.mp3"], 300000
        stop, out = os.path.join(self.work, "parar"), os.path.join(self.dir, "salida")
        proc = worker("links-get", {"out_dir": out, "cancel_file": stop, "links": [
            self.link("a", "/largo.mp3"), self.link("b", "/otro.mp3"), self.link("c", "/e.mp3")]}, self.work)
        events, asked, took = [], {}, {}
        for line in proc.stdout:
            e = json.loads(line)
            events.append(e)
            if e.get("state") == "downloading" and e["id"] in "ab" and e["id"] not in asked:
                asked[e["id"]] = time.monotonic()
                with open(stop, "w") as f:
                    f.write("a\n" if e["id"] == "a" else "")
            if e.get("state") == "cancelled" and e["id"] in asked:
                took[e["id"]] = time.monotonic() - asked[e["id"]]
        proc.stdout.close()
        self.assertEqual(proc.wait(), 0)
        self.assertEqual({e["id"]: e["state"] for e in events[-1]["items"]}, dict.fromkeys("abc", "cancelled"))
        self.assertLess(max(took.values()), 2)
        self.assertEqual((os.listdir(out), SITE.asked("/e.mp3")), ([], []))

    def test_si_la_web_frena_no_se_insiste(self):
        events = self.run_order("links-get", {"out_dir": self.dir, "links": [self.link("1", "/estado/429"), self.link("2", "/a.m4a")]})
        self.assertEqual([i["code"] for i in events[-1]["items"]], ["blocked", "blocked"])
        self.assertEqual(SITE.asked("/a.m4a"), [])

    def test_links_info_desde_un_texto(self):
        SITE.files["/v.html"] = page("Uno", "/h.mp4")
        text = "Mira: %s y %s, otra vez %s y C:\\x.mp3" % (SITE.url("/v.html"), SITE.url("/noesta"), SITE.url("/v.html"))
        events = self.run_order("links-info", {"text": text})
        first, end = events[0], events[-1]
        self.assertEqual((first["event"], len(first["links"]), len(first["repeated"]), first["rejected"][0]["code"]),
                         ("links", 2, 1, "local_file"))
        self.assertEqual([(i["id"], i["state"]) for i in end["items"]], [("1", "info"), ("2", "error")])
        self.assertEqual((end["items"][0]["title"], end["items"][1]["code"]), ("Uno", "not_found"))
        SITE.log.clear()
        self.assertEqual(len(self.run_order("links-info", {"text": text, "resolve": False})[-1]["links"]), 2)
        self.assertEqual(SITE.log, [])

    def test_links_check(self):
        state = self.run_order("links-check", {"selftest": True})[-1]
        self.assertEqual((state["ready"], state["missing"], state["js"]["ok"], state["solver"]["ok"]), (True, [], True, True), state)
        test = state["selftest"]
        self.assertEqual((test["ok"], test["checked"], test["detail"]), (True, True, ""))  # deno y los guiones, juntos
        self.assertEqual({n: p["installed"] for n, p in state["packages"].items()},
                         {n: p["wanted"] for n, p in state["packages"].items()})

    def test_media_decode(self):
        source, out = os.path.join(self.dir, "vídeo.mkv"), os.path.join(self.dir, "salida", "audio.wav")
        shutil.copy(FILES["k.mkv"], source)
        for name in ("audio.wav", "audio (2).wav"):  # la segunda vez no pisa la primera
            end = self.run_order("media-decode", {"in": source, "out": out})[-1]
            self.assertEqual((os.path.basename(end["path"]), end["sample_rate"], end["channels"], end["codec"], end["has_video"]),
                             (name, 44100, 2, "aac", True))
        self.assertEqual(sha(read(source)), sha(read(FILES["k.mkv"])))
        end = self.run_order("media-decode", {"in": source, "out": out, "sample_rate": 48000})[-1]
        self.assertEqual((end["sample_rate"], round(end["seconds"], 1)), (48000, 3.0))
        for req, code in (({"in": os.path.join(self.dir, "no.mp3")}, "missing_file"), ({"in": FILES["mudo.mp4"]}, "no_audio")):
            self.assertEqual(self.run_order("media-decode", dict(req, out=out), 1)[-1]["code"], code)
        self.assertEqual(sorted(os.listdir(os.path.dirname(out))), ["audio (2).wav", "audio (3).wav", "audio.wav"])

    def test_links_clean(self):
        work = os.path.join(self.dir, links.WORK_PREFIX + "0123456789abcdef")
        os.makedirs(work)
        with open(os.path.join(work, "audio.0.mp3.part"), "wb") as f:
            f.write(bytes(2000000))
        self.assertEqual(self.run_order("links-clean", {"out_dir": self.dir})[-1]["freed_mb"], 2.0)
        self.assertEqual(self.left(), [])

    def test_peticiones_mal_hechas(self):
        self.assertEqual(self.run_order("links-get", {"links": [], "out_dir": self.dir}, 1)[-1]["code"], "bad_link")
        self.assertEqual(self.run_order("links-get", {"links": [self.link("1", "/a.m4a")]}, 1)[-1]["code"], "cannot_write")
        self.assertIn("hacen falta", links_tools_message())


def links_tools_message():
    return LinkError("disk_full", need="3 GB", free="1 GB").message


@unittest.skipUnless(TOOLS, "faltan yt-dlp, deno, PyAV o ffmpeg")
class MediaTest(unittest.TestCase):
    """media.py a solas: lo que no depende de la web."""

    def setUp(self):
        from surge_voice import media

        self.media, self.dir = media, tempfile.mkdtemp(prefix="surge-prueba-")
        self.addCleanup(shutil.rmtree, self.dir, ignore_errors=True)
        self.out = os.path.join(self.dir, "salida.wav")

    def make(self, name, source, *args):
        path = os.path.join(self.dir, name)
        links_server.ffmpeg("-f", "lavfi", "-i", source, *args, path)
        return path

    def put(self, name, data):
        path = os.path.join(self.dir, name)
        with open(path, "wb") as f:
            f.write(data)
        return path

    def test_sonido_envolvente_sale_en_estereo(self):
        six = "|".join("0.1*sin(2*PI*%d*t)" % hz for hz in (330, 440, 550, 60, 660, 770))
        path = self.make("cine.flac", "aevalsrc='%s':s=48000:d=2:c=5.1" % six)
        got = self.media.decode(path, self.out)
        x, sr = read_wav(self.out)
        self.assertEqual((got["channels"], sr, x.shape), (2, 48000, (96000, 2)))
        self.assertGreater(snr_db(x, reference(path, 48000, 2)), 80)

    def test_se_lee_por_trozos(self):
        sizes = [len(x) for x in self.media.blocks(FILES["largo.mp3"])]
        self.assertAlmostEqual(sum(sizes) / 44100, 60, delta=0.1)
        self.assertLess(max(sizes), 44100)  # nunca ni un segundo entero en memoria

    def test_otra_frecuencia_si_se_pide(self):
        got = self.media.decode(FILES["f.flac"], self.out, sample_rate=48000)
        x, sr = read_wav(self.out)
        self.assertEqual((got["sample_rate"], sr, abs(len(x) - 144000) <= 1), (48000, 48000, True))
        self.assertLess(tone_error(x[2000:-2000], sr), 1e-3)

    def test_un_archivo_cortado_se_aprovecha_y_se_avisa(self):
        path = self.put("cortado.mp3", read(FILES["largo.mp3"])[:1200000])
        got = self.media.decode(path, self.out)
        self.assertAlmostEqual(got["seconds"], 30, delta=0.2)
        self.assertTrue(any("cortado" in w for w in got["warnings"]), got["warnings"])

    def test_el_silencio_se_avisa(self):
        got = self.media.decode(self.make("nada.flac", "anullsrc=r=44100:d=1"), self.out)
        self.assertTrue(any("silencio" in w for w in got["warnings"]))

    def test_un_archivo_no_puede_abrir_otros(self):
        """Hay "audios" que en realidad son listas de otros archivos o direcciones: ni aunque se llamen .mp3."""
        for text in ("ffconcat version 1.0\nfile '%s'\n" % FILES["e.mp3"], "#EXTM3U\n#EXTINF:3,\n%s\n#EXT-X-ENDLIST\n" % FILES["e.mp3"]):
            with self.subTest(text[:8]), self.assertRaises(LinkError) as e:
                self.media.decode(self.put("lista.mp3", text.encode()), self.out)
            self.assertEqual(e.exception.code, "decode")
        self.assertEqual(os.listdir(self.dir), ["lista.mp3"])

    def test_tope_y_cancelar_no_dejan_restos(self):
        for options, code in (({"max_seconds": 10}, "too_long"), ({"cancel": lambda: True}, "cancelled")):
            with self.assertRaises(LinkError) as e:
                self.media.decode(FILES["largo.mp3"], self.out, **options)
            self.assertEqual((e.exception.code, os.listdir(self.dir)), (code, []))

    def test_convirtiendo_no_se_deja_el_disco_a_cero(self):
        """Un archivo que no dice cuánto dura: solo se ve que no cabe cuando ya se está escribiendo."""
        path = os.path.join(self.dir, "sin.flac")
        with open(path, "wb") as f:
            subprocess.run(["ffmpeg", "-v", "error", "-f", "lavfi", "-i", "anoisesrc=r=192000:d=60:a=0.1", "-ac", "2", "-f", "flac", "-"],
                           stdout=f, check=True, stdin=subprocess.DEVNULL)
        free = []

        def small(folder):  # un disco al que le quedan 230 MB; el WAV ocupa 92
            free.append(230e6 - (os.path.getsize(self.out) if os.path.exists(self.out) else 0))
            return mock.Mock(free=free[-1])

        with mock.patch.object(shutil, "disk_usage", small), self.assertRaises(LinkError) as e:
            self.media.decode(path, self.out)
        self.assertEqual((e.exception.code, os.listdir(self.dir)), ("disk_full", ["sin.flac"]))
        self.assertGreater(min(free), 180e6)

    @unittest.skipIf(os.name == "nt", "en Windows el hueco sí ocuparía 5 GB de disco")
    def test_wav_de_mas_de_4_gb(self):
        """Solo la cabecera es de verdad; el resto del archivo es un hueco que no ocupa disco."""
        for frames, start in ((48000, b"RIFF"), (600000000, b"RF64")):
            head = self.media.wav_header(48000, 2, frames)
            self.assertEqual((len(head), head[:4]), (self.media.HEADER_BYTES, start))
            with open(self.out, "wb") as f:
                f.write(head)
                f.truncate(len(head) + frames * 8)
            seen = subprocess.run(["ffprobe", "-v", "error", "-show_entries", "stream=codec_name,sample_rate,channels,duration",
                                   "-of", "default=nk=1:nw=1", self.out], capture_output=True, text=True, check=True).stdout.split()
            self.assertEqual((seen[:3], float(seen[3])), (["pcm_f32le", "48000", "2"], frames / 48000))


@unittest.skipUnless(TOOLS, "faltan yt-dlp, deno, PyAV o ffmpeg")
class FormatTest(unittest.TestCase):
    """Qué se elige cuando la web ofrece muchas versiones. El orden lo pone yt-dlp de verdad."""

    def choose(self, formats):
        from surge_voice import links_child

        with tempfile.TemporaryDirectory(prefix="surge-prueba-") as d:
            back = os.getcwd()
            os.chdir(d)
            try:
                with links_child.open_ydl(links_child.Log()) as ydl:
                    info = {"id": "x", "title": "x", "extractor": "prueba", "extractor_key": "Prueba", "webpage_url": "https://e.com/x",
                            "formats": [dict({"url": "https://e.com/" + f["format_id"], "protocol": "https"}, **f) for f in formats]}
                    return ydl.process_ie_result(info, download=False)["format_id"]
            finally:
                os.chdir(back)

    def test_con_video_se_elige_buen_sonido_y_poco_peso(self):
        def movie(name, height, abr, size):
            return {"format_id": name, "vcodec": "avc1", "acodec": "mp4a.40.2", "height": height, "ext": "mp4", "abr": abr,
                    "tbr": height * 3, "filesize": size}

        self.assertEqual(self.choose([movie("chico", 240, 64, 5e6), movie("medio", 720, 128, 60e6), movie("grande", 2160, 128, 900e6)]),
                         "medio")

    def test_sin_datos_no_se_bajan_gigas(self):
        got = self.choose([{"format_id": str(h), "height": h, "ext": "mp4"} for h in (240, 720, 2160)])
        self.assertEqual(got, "720")

    def test_licencias(self):
        from surge_voice.links_child import is_open_license, license_limits

        cases = {"Creative Commons Attribution license (reuse allowed)": (True, 0), "by": (True, 0), "by-nc-nd": (True, 2),
                 "https://creativecommons.org/licenses/by-nc/4.0/": (True, 1), "cc-by-nd": (True, 1), "CC BY 4.0": (True, 0),
                 "https://creativecommons.org/publicdomain/zero/1.0/": (True, 0), "no-rights-reserved": (True, 0),
                 "Attribution-NonCommercial-NoDerivatives (Creative Commons)": (True, 2), "Standard YouTube License": (False, 0),
                 "all-rights-reserved": (False, 0), "": (False, 0), "Bye bye": (False, 0), "by Ana": (False, 0)}
        for text, (is_open, limits) in cases.items():
            with self.subTest(text):
                self.assertEqual((is_open_license(text), len(license_limits(text))), (is_open, limits))

    def test_protocolos_raros_no(self):
        with self.assertRaises(Exception):
            self.choose([{"format_id": "rtmp", "protocol": "rtmp", "url": "rtmp://e.com/x", "ext": "flv"}])


class YoutubeChainTest(SiteTest):
    """Un vídeo de YouTube de principio a fin, menos YouTube: el extractor, el motor de JavaScript y la descarga por
    trozos de yt-dlp son los de verdad; el reproductor es el inventado de la autocomprobación y el audio lo da el
    servidor de mentira. Corre en este mismo proceso porque al proceso aparte no se le puede cambiar nada."""

    AUDIO = "/videoplayback"

    def setUp(self):
        super().setUp()
        from surge_voice import links_child

        # Sin proceso aparte, un corte deja un archivo abierto hasta que Python lo recoge: aquí da igual.
        self.enterContext(warnings.catch_warnings(action="ignore", category=ResourceWarning))
        big = os.path.join(MEDIA, "trozos.webm")  # más de 10 MB: YouTube obliga a pedirlo en dos veces
        if not os.path.exists(big):
            links_server.ffmpeg("-f", "lavfi", "-i", "anoisesrc=r=48000:d=200:a=0.5", "-ac", "2", "-c:a", "libopus",
                                "-compression_level", "0", "-b:a", "510k", big)
        SITE.files[self.AUDIO] = read(big)
        self.child, self.saved = links_child, (links.run_child, links_child.open_ydl, links_child._out)
        links.run_child = self.here
        links_child.open_ydl = self.open_ydl

    def tearDown(self):
        links.run_child, self.child.open_ydl, self.child._out = self.saved
        gc.collect()
        super().tearDown()

    def here(self, op, request, on_event=None, cancel=None, cleanup=(), stall_seconds=0):
        """Lo que hace links.run_child, sin proceso aparte."""
        class Pipe:
            write = staticmethod(lambda line: (lambda e: on_event and on_event(e.pop("t"), e))(json.loads(line)))
            flush = staticmethod(lambda: None)

        self.child._out, back = Pipe, os.getcwd()
        try:
            return json.loads(json.dumps(self.child.OPS[op](request)))
        finally:
            os.chdir(back)

    def open_ydl(self, log, hook=None):
        from yt_dlp.extractor.youtube._base import INNERTUBE_CLIENTS

        ydl = self.saved[1](log, hook)
        url = SITE.url(self.AUDIO) + "?itag=251&n=abcdef"
        sound = {"itag": 251, "signatureCipher": urllib.parse.urlencode({"s": "12abc", "sp": "sig", "url": url}),
                 "mimeType": "audio/webm; codecs=\"opus\"", "bitrate": 160000, "audioQuality": "AUDIO_QUALITY_MEDIUM",
                 "audioSampleRate": "48000", "audioChannels": 2, "contentLength": str(len(SITE.files[self.AUDIO])),
                 "approxDurationMs": "200000"}

        def answer(client, video_id):
            out = {"playabilityStatus": {"status": "OK"},
                   "videoDetails": {"videoId": video_id, "title": "Mi canción: ñ", "lengthSeconds": "200", "author": "Ana",
                                    "channelId": "UC" + "a" * 22}}
            if INNERTUBE_CLIENTS[client].get("REQUIRE_JS_PLAYER"):  # los demás no saben resolver retos
                out["streamingData"] = {"expiresInSeconds": "21540", "adaptiveFormats": [sound]}
            return out

        offline_youtube(ydl, answer, self.child._FAKE_PLAYER)
        return ydl

    def test_datos_retos_trozos_corte_y_reanudar(self):
        whole, cut = SITE.files[self.AUDIO], 10700000
        data = links.info("https://youtu.be/AAAAAAAAAAA?si=rastreo")
        self.assertEqual((data["title"], data["site"], data["seconds"], data["audio_only"], data["ext"]),
                         ("Mi canción: ñ", "YouTube", 200.0, True, "webm"))
        SITE.cuts[self.AUDIO] = (cut, 1)
        SITE.dying.add(self.AUDIO)
        self.fails("server", self.get, "https://youtu.be/AAAAAAAAAAA")
        # yt-dlp se rinde sin cerrar el archivo, con el final aún en memoria (hasta 128 KB en Python 3.14). El proceso
        # aparte termina y ese trozo se vuelve a pedir; aquí hay que soltarlo para que no se escriba más tarde encima.
        gc.collect()
        self.assertEqual(set(SITE.queries), {"itag=251&n=edcbaf&sig=cba"})  # los dos retos, resueltos por el motor de verdad
        first, second = (r.removeprefix("bytes=").split("-") for r in SITE.asked(self.AUDIO)[:2])
        self.assertEqual((first[0], int(second[0])), ("0", int(first[1]) + 1))  # en dos trozos seguidos
        self.assertEqual([os.path.getsize(p) for p in self.partial()], [cut])
        SITE.broken.clear()
        SITE.log.clear()
        got = self.get("https://www.youtube.com/watch?v=AAAAAAAAAAA&feature=share")
        self.assertEqual([(r.split("-")[0], tag) for _, r, tag in SITE.log],
                         [("bytes=%d" % cut, '"%s"' % hashlib.md5(whole).hexdigest())])  # solo lo que faltaba
        self.assertEqual(sha(read(got["original"])), sha(whole))
        self.assertEqual(self.left(), ["Mi canción - ñ (original).webm", "Mi canción - ñ.json", "Mi canción - ñ.wav"])
        self.assertEqual((got["codec"], got["sample_rate"], got["channels"], round(got["seconds"])), ("opus", 48000, 2, 200))
        with open(got["sidecar"], encoding="utf-8") as f:
            source = json.load(f)["source"]
        self.assertEqual((source["url"], source["key"], source["channel_url"]),
                         ("https://www.youtube.com/watch?v=AAAAAAAAAAA", "youtube:AAAAAAAAAAA",
                          "https://www.youtube.com/channel/UC" + "a" * 22))


@unittest.skipUnless(os.environ.get("SURGE_LINKS_REAL") == "1" and os.environ.get("SURGE_LINKS_URL"),
                     "solo a mano: SURGE_LINKS_REAL=1 y SURGE_LINKS_URL=<un vídeo propio>")
class RealTest(unittest.TestCase):
    """Con internet y un vídeo propio (o con permiso). Es la única prueba que toca YouTube de verdad."""

    def test_bajar_un_video_propio(self):
        del os.environ[links.TEST_LOCAL]
        folder = tempfile.mkdtemp(prefix="surge-prueba-")
        sys.stdout.reconfigure(errors="replace")  # la consola de Windows no sabe escribir algunos títulos
        try:
            data = links.info(os.environ["SURGE_LINKS_URL"])
            print("\n", json.dumps(data, ensure_ascii=False, indent=2))
            got = links.download(os.environ["SURGE_LINKS_URL"], folder, rights=OWN, wav=True)
            print(json.dumps(got, ensure_ascii=False, indent=2))
            x, sr = read_wav(got["path"])
            self.assertAlmostEqual(len(x) / sr, data["seconds"] or got["seconds"], delta=2)
            self.assertGreater(float(np.abs(x).max()), 0.001)
        finally:
            os.environ[links.TEST_LOCAL] = "1"
            shutil.rmtree(folder, ignore_errors=True)


if __name__ == "__main__":
    unittest.main()
