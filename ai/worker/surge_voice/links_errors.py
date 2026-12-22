"""Motivos claros cuando un enlace no se puede bajar.

yt-dlp avisa en inglés y para gente técnica. Aquí cada aviso se convierte en un código fijo (para la app) y en
una frase que dice qué ha pasado y qué hacer (para la persona). Las cadenas que se buscan salen del código de
yt-dlp y de lo que contesta YouTube en inglés (yt-dlp siempre le pregunta en inglés, esté el equipo en el idioma
que esté). tests/test_links.py comprueba que las de yt-dlp siguen en su código: si una actualización las cambia,
la prueba falla y se corrige aquí.

Solo biblioteca estándar: lo usan tanto el trabajador como el proceso aparte."""
import re
import shutil

# Cada texto dice qué pasa y qué hacer. Los huecos {así} se rellenan al crear el error.
MESSAGES = {
    # Al pegar el enlace
    "bad_link": "Eso no parece un enlace de internet. Copia la dirección completa del vídeo, la que empieza por https://",
    "truncated": "A ese enlace le falta un trozo. Vuelve a copiarlo entero desde la web.",
    "local_file": "Eso es un archivo de tu ordenador, no un enlace. Añádelo como archivo, sin pasar por los enlaces.",
    "scheme": "Solo valen enlaces de internet que empiecen por https:// o por http://.",
    "local_address": "Ese enlace apunta a tu propio equipo o a tu red de casa, no a internet. Por seguridad no se abre.",
    "credentials": "El enlace lleva dentro un usuario y una contraseña. Quítalos y pega solo la dirección.",
    "not_video": "Ese enlace lleva a una página de YouTube, no a un vídeo. Abre el vídeo y copia su enlace.",
    "clip": "Eso es un clip, un trozo de un vídeo. Pega el enlace del vídeo entero.",
    "personal_list": "Esa lista es personal (Ver más tarde o Me gusta) y solo la ves tú. Pega los vídeos sueltos o "
                     "crea una lista pública u oculta.",
    "too_many": "Has pegado más de {limit} enlaces. Se han cogido los {limit} primeros; pega el resto después.",
    # Permisos
    "rights": "Falta confirmar que el vídeo es tuyo, que tienes permiso por escrito o que su licencia lo permite. "
              "Márcalo y vuelve a intentarlo.",
    # Lo que dice la web
    "private": "Es privado: solo lo ve quien lo subió. Si es tuyo, bájalo desde la web donde lo subiste (en YouTube, "
               "desde YouTube Studio) o ponlo como «Oculto» y vuelve a intentarlo.",
    "removed": "Ya no está disponible: lo han borrado o el enlace está mal copiado. Revísalo.",
    "terminated": "Ya no está disponible: la cuenta que lo subió se ha cerrado.",
    "copyright": "La web lo ha retirado o bloqueado por una reclamación de derechos de autor. No se puede bajar.",
    "members": "Es solo para miembros del canal y el estudio no entra en contenido de socios. Si es tuyo, bájalo "
               "desde YouTube Studio.",
    "paid": "Es de pago o solo para suscriptores y el estudio no se salta los pagos. Si es tuyo, usa tu archivo "
            "original.",
    "age": "Está restringido por edad y el estudio no se salta ese aviso. Si es tuyo, usa tu archivo original o "
           "bájalo desde la web donde lo subiste.",
    "geo": "No se puede ver desde tu país y el estudio no se salta ese bloqueo. Si es tuyo, usa tu archivo original.",
    "live": "Es un directo que todavía se está emitiendo. Espera a que termine y vuelve a intentarlo.",
    "upcoming": "Todavía no ha empezado: es un estreno o un directo programado. Vuelve a intentarlo cuando se "
                "publique.",
    "post_live": "El directo acaba de terminar y la web lo está preparando. Vuelve a intentarlo dentro de unas horas.",
    "drm": "Está protegido contra copia (DRM) y no se puede bajar.",
    "blocked": "La web está frenando las descargas desde tu conexión: han sido muchas seguidas o cree que eres un "
               "robot. Espera una hora y vuelve a intentarlo con menos enlaces.",
    "login": "La web pide iniciar sesión y el estudio no usa cuentas ni contraseñas. Si es tuyo, usa tu archivo "
             "original.",
    "not_found": "Esa dirección no existe (error 404). Revisa que el enlace esté bien copiado.",
    "forbidden": "La web ha rechazado la descarga. Vuelve a intentarlo; si sigue igual, actualiza la "
                 "herramienta de descarga.",
    "server": "La web está fallando en este momento. Vuelve a intentarlo dentro de unos minutos.",
    "no_media": "En esa página no se ha encontrado ningún vídeo ni audio que se pueda bajar. Abre el vídeo y copia "
                "su enlace.",
    "refused": "Esa web no se admite: la herramienta de descarga la tiene descartada. Usa tu archivo original.",
    "playlist": "Ese enlace es una lista con varios vídeos. Elige cuáles quieres y vuelve a intentarlo.",
    "empty_playlist": "La lista está vacía o sus vídeos no son públicos. Revisa el enlace.",
    "no_audio": "Ese vídeo no tiene sonido.",
    "format": "Ese vídeo viene en un formato que el estudio no sabe bajar. Si es tuyo, usa tu archivo original.",
    # Topes y equipo
    "too_long": "Dura {minutes} y el tope está en {limit}. Sube el tope o recorta el vídeo antes.",
    "too_big": "Ocupa {mb} MB y el tope está en {limit} MB. Sube el tope si quieres bajarlo.",
    "disk_full": "No queda sitio en el disco (hacen falta unos {need} y quedan {free}). Libera espacio y vuelve a "
                 "intentarlo.",
    "too_heavy": "Necesita demasiada memoria y se ha parado para que tu ordenador no se bloquee. Prueba con otro enlace o "
                 "usa tu archivo original.",
    "cannot_write": "No se puede guardar en esa carpeta. Elige otra o revisa que no sea de solo lectura.",
    "path_too_long": "La ruta de la carpeta es demasiado larga para Windows. Elige una carpeta con una ruta más corta.",
    "busy": "Ese enlace ya se está bajando en otra ventana del estudio. Espera a que termine.",
    # Conexión
    "dns": "No se encuentra esa web. Revisa tu conexión y que el enlace esté bien escrito.",
    "network": "Se ha cortado la conexión. Vuelve a intentarlo: lo que ya estaba bajado no se pierde.",
    "timeout": "La web tarda demasiado en contestar. Vuelve a intentarlo: lo que ya estaba bajado no se pierde.",
    "tls": "No se ha podido comprobar que la web sea de verdad (certificado de seguridad). Revisa la fecha y la hora "
           "del equipo y el antivirus.",
    # Herramientas
    "outdated": "La web ha cambiado y la herramienta de descarga se ha quedado antigua. Actualízala y vuelve a "
                "intentarlo.",
    "js_missing": "Falta el motor de JavaScript que YouTube necesita. Instala o repara «Audio desde enlaces».",
    "tool_missing": "Falta una herramienta ({name}). Instala o repara «Audio desde enlaces» y vuelve a intentarlo.",
    "app_incomplete": "A esta copia del estudio le falta un archivo y no se puede instalar «Audio desde enlaces». Vuelve a "
                      "descargar el estudio e instálalo encima: tus proyectos no se tocan.",
    "no_update_info": "No se ha podido mirar si hay una versión nueva. Revisa tu conexión y vuelve a intentarlo.",
    "decode": "El archivo está dañado o no es de audio ni de vídeo. Prueba con otra copia.",
    "cannot_read": "No se puede leer el archivo {name}. Puede que otro programa lo esté usando: ciérralo y vuelve a "
                   "intentarlo.",
    "missing_file": "No se encuentra el archivo {name}. Puede que se haya movido o borrado.",
    "crash": "Algo se ha cerrado de golpe a mitad. Vuelve a intentarlo.",
    "cancelled": "Cancelado.",
    "unknown": "No se ha podido bajar. Vuelve a intentarlo; si sigue igual, actualiza la herramienta de descarga.",
}

# ¿Tiene sentido volver a probar? "now": ya mismo. "later": dentro de un rato. "update": después de instalar, reparar
# o actualizar las herramientas. "no": no va a cambiar solo.
RETRY = dict.fromkeys(("forbidden", "network", "timeout", "dns", "crash", "unknown", "cancelled", "disk_full",
                       "cannot_write", "cannot_read", "busy", "tls", "no_update_info"), "now")
RETRY.update(dict.fromkeys(("blocked", "server", "live", "upcoming", "post_live"), "later"))
RETRY.update(dict.fromkeys(("outdated", "js_missing", "tool_missing"), "update"))


class LinkError(Exception):
    """Un enlace (o un archivo) no se puede usar. code: fijo, para la app. message: para la persona.
    detail: el texto técnico original, para el registro; nunca se enseña como mensaje."""

    def __init__(self, code, detail="", **fields):
        self.code = code if code in MESSAGES else "unknown"
        self.fields = {k: str(v) for k, v in fields.items()}
        self.detail = str(detail or "")[-1500:]
        text = MESSAGES[self.code]
        for key, value in self.fields.items():
            text = text.replace("{%s}" % key, value)
        # Ningún hueco sin rellenar llega a la pantalla: se quita el paréntesis entero o, si va suelto, solo el hueco.
        self.message = re.sub(r"\s*\{\w+\}", "", re.sub(r"\s*\([^()]*\{\w+\}[^()]*\)", "", text))
        self.retry = RETRY.get(self.code, "no")
        super().__init__(self.message)


MIN_FREE = 200e6  # lo que siempre se deja libre en el disco: con cero, Windows y el propio estudio empiezan a fallar


def check_room(folder, need=None):
    """Lanza disk_full si en ese disco no caben need bytes más dejando MIN_FREE libres. need=None: no se sabe cuánto
    falta por escribir; solo se mira que quede el mínimo."""
    free = shutil.disk_usage(folder).free
    if free < (need or 0) + MIN_FREE:
        known = {} if need is None else {"need": size_text(need + MIN_FREE), "free": size_text(free)}
        raise LinkError("disk_full", "quedan %d bytes" % free, **known)


def size_text(size):
    return ("%.1f GB" % (size / 1e9)).replace(".", ",") if size >= 1e9 else "%d MB" % round(size / 1e6)


def time_text(seconds):
    minutes = round(seconds / 60)
    if minutes < 1:
        return "%d segundos" % round(seconds)
    if minutes < 60:
        return "%d min" % minutes
    return "%d h %d min" % divmod(minutes, 60) if minutes % 60 else "%d h" % (minutes // 60)


# El orden importa: YouTube junta varias frases en una y la primera regla que encaja gana. Por ejemplo, un vídeo
# privado dice "Private video. Sign in if..." y no debe acabar en "inicia sesión".
RULES = [
    ("drm", r"DRM protected|known to use DRM"),
    ("blocked", r"not a bot|captcha challenge|rate-limited|content isn.t available, try again later|"
                r"HTTP Error 429|Too Many Requests|IP is likely being blocked|anti-bot challenge|unusual traffic"),
    ("age", r"confirm your age|age.restricted|inappropriate for some"),
    ("members", r"members-only|members on level|Join this channel|channel's members"),
    ("paid", r"requires payment|Premium members|requires? (?:a )?(?:paid )?(?:subscription|purchase)|"
             r"only available (?:to|for) (?:paying|paid|premium|subscribed)"),
    ("private", r"Private video|(?:video|playlist|list) is private"),
    ("geo", r"in your (?:country|region)|due to geo restriction|from your location"),
    ("terminated", r"account associated with this video has been terminated|closed (?:their|his|her) YouTube account|"
                   r"account has been (?:terminated|suspended)"),
    ("copyright", r"copyright (?:claim|grounds|infringement)"),
    ("upcoming", r"Premieres in|Premiere will begin|(?:live )?event will begin|will begin (?:in|shortly)|"
                 r"channel is not currently live|is not currently live|has not started"),
    ("post_live", r"processing this video|live stream recording is not available|live event has ended"),
    ("personal_list", r"playlist type is unviewable"),
    ("empty_playlist", r"does not have a .+ tab|no longer has any|has no videos"),
    ("refused", r"determined to be primarily used for piracy|is not supported and will not be supported"),
    ("dns", r"getaddrinfo failed|Name or service not known|name resolution|nodename nor servname|"
            r"No address associated|No such host|Errno (?:-[235]|11001|11002|11004)\b"),
    ("tls", r"CERTIFICATE_VERIFY_FAILED|certificate verify failed|\[SSL|SSLError|SSL: |EOF occurred in violation"),
    ("timeout", r"timed out|TimeoutError|timeout|WinError 10060"),
    ("removed", r"removed by the uploader|has been removed|no longer available|does not exist|"
                r"Video unavailable|video is (?:un|not )available|HTTP Error 410|home page"),
    ("not_found", r"HTTP Error 404"),
    ("login", r"HTTP Error 401|registered users|Sign in|sign in|log ?in|Login|--cookies|authentication"),
    ("server", r"HTTP Error 5\d\d"),
    ("disk_full", r"No space left|Errno 28\b|WinError 112\b"),
    ("cannot_write", r"unable to open for writing|Permission denied|Read-only file system|Errno (?:13|30)\b|"
                     r"WinError (?:5|19)\b"),
    ("format", r"ffmpeg could not be found|ffmpeg is not installed|not partially downloadable|"
               r"unusual and will be skipped"),
    ("truncated", r"looks truncated|Incomplete YouTube ID|without video ID"),
    ("js_missing", r"No supported JavaScript runtime"),
    ("outdated", r"Signature (?:solving|extraction) failed|n challenge solving failed|nsig extraction failed|"
                 r"player response|Unable to extract|Unable to recognize|please report this issue|"
                 r"confirm you are on the latest version|Failed to parse JSON|"
                 r"Unable to download API page: HTTP Error 4"),
    ("forbidden", r"HTTP Error 4\d\d"),
    ("no_media", r"HTTP Error 3\d\d|Unsupported URL|No video formats found|Requested format is not available|"
                 r"is not a valid URL|only images are available"),
    ("network", r"Connection (?:refused|reset|aborted|broken)|Remote end closed|RemoteDisconnected|IncompleteRead|"
                r"more expected|Downloaded \d+ bytes, expected \d+|content too short|Did not get any data|unreachable|Broken pipe|"
                r"WinError 100(?:5[0-9]|6[0-9])|Errno (?:101|104|110|111|113)\b|"
                r"Unable to connect to proxy|TransportError|ConnectionError"),
]
RULES = [(code, re.compile(pattern, re.I)) for code, pattern in RULES]

# En YouTube, "no hay formatos" no quiere decir que la página no tenga vídeo: es que la herramienta ya no lo entiende.
_YOUTUBE_STALE = {"no_media", "forbidden"}


def explain(text, youtube=False, js=True, warnings=()):
    """Código que corresponde a un aviso de yt-dlp. youtube: si el enlace es de YouTube. js: si está el motor de
    JavaScript. warnings: avisos previos de yt-dlp, que a veces explican mejor el fallo que el propio error."""
    text = re.sub(r"\x1b\[[0-9;]*m", "", str(text or ""))
    code = next((c for c, rule in RULES if rule.search(text)), "unknown")
    if youtube and code in _YOUTUBE_STALE | {"unknown"}:
        before = "\n".join(str(w) for w in warnings)
        if not js:
            return "js_missing"
        if code == "no_media" or re.search(r"solving failed|nsig|Signature|challenge", before, re.I):
            return "outdated"
    return code
