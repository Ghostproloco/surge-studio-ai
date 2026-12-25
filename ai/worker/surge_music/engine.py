"""Hace musica con ACE-Step 1.5 (RICJURAM STUDIOS).

Trabaja por etapas y con una sola red cargada cada vez: las palabras, el audio de partida, la musica y el sonido. Asi cabe en
una tarjeta de 6 GB y, sin tarjeta, en un ordenador con 16 GB de memoria.

Cuatro maneras de pedirla:
- con palabras, desde cero;
- desde cero, pero con la forma de una canción: se parte de ruido y solo en los primeros pasos se le da la partitura de un esqueleto (el pulso y
  los acordes). Con eso basta para que vaya a tempo, en su tono y entre cada parte donde toca; la melodía, el bajo y el sonido son suyos;
- sobre una base (la que hace SURGE con sus notas): se le echa ruido encima y la red la vuelve a tocar. 'strength' dice cuanto:
  con 0,6 se parece mucho; con 0,9 solo quedan el ritmo y los acordes;
- rehacer un trozo de un audio y dejar lo demas como esta."""
import contextlib
import ctypes
import gc
import math
import os
import sys

RATE = 48000
HOP = 1920  # muestras por paso de la red: 25 pasos por segundo
STEPS, SHIFT = 8, 3.0
LOOK = 3  # pasos que da antes de mirar a que tempo va lo que ha compuesto
FRESH = 7919  # lo que se le suma a la semilla para probar con otro ruido
WINDOW, EDGE = 256, 24  # trozos de unos 10 segundos con uno de margen a cada lado
LONG_TEXT, LONG_LYRICS = 256, 2048  # fichas que lee: lo que pase de ahi se corta, y los datos (tempo, tono) van al final de la peticion
# Las cabezas de la red que, mientras toca, miran la palabra que se canta en ese momento (del programa oficial de ACE-Step; en la grande son otras).
HEEDS = {2: (6,), 3: (10, 11), 4: (3,), 5: (8, 9), 6: (8,)}
SHORTEST, LONGEST = 5.0, 600.0

# Asi son las piezas (los config.json oficiales, sin tener que bajarlos).
_LAYER = {"attention_bias": False, "attention_dropout": 0.0, "head_dim": 128, "hidden_size": 2048, "intermediate_size": 6144,
          "num_attention_heads": 16, "num_key_value_heads": 8, "rms_norm_eps": 1e-6, "rope_theta": 1000000, "sliding_window": 128}
WORDS = dict(_LAYER, num_lyric_encoder_hidden_layers=8, num_timbre_encoder_hidden_layers=4, text_hidden_dim=1024, timbre_hidden_dim=64)
MUSIC = dict(_LAYER, audio_acoustic_hidden_dim=64, encoder_hidden_size=2048, in_channels=192, is_turbo=True, model_version="turbo",
             num_hidden_layers=24, patch_size=2)
LARGE = dict(MUSIC, hidden_size=2560, intermediate_size=9728, num_attention_heads=32, num_hidden_layers=32)
TOKENS = dict(_LAYER, audio_acoustic_hidden_dim=64, num_attention_pooler_hidden_layers=2, pool_window_size=5)
SOUND = {"audio_channels": 2, "channel_multiples": [1, 2, 4, 8, 16], "decoder_channels": 128, "decoder_input_channels": 64,
         "downsampling_ratios": [2, 4, 4, 6, 10], "encoder_hidden_size": 128, "sampling_rate": RATE}
TEXT = {"hidden_size": 1024, "intermediate_size": 3072, "num_hidden_layers": 28, "num_attention_heads": 16, "num_key_value_heads": 8, "head_dim": 128,
        "vocab_size": 151669, "max_position_embeddings": 32768, "rms_norm_eps": 1e-6, "tie_word_embeddings": True, "attention_bias": False,
        "bos_token_id": 151643, "eos_token_id": 151643}

# Los nombres de los pesos oficiales no son los de la biblioteca.
RENAMES = [(".self_attn.k_norm.", ".self_attn.norm_k."), (".self_attn.q_norm.", ".self_attn.norm_q."), (".cross_attn.k_norm.", ".cross_attn.norm_k."),
           (".cross_attn.q_norm.", ".cross_attn.norm_q."), (".k_proj.", ".to_k."), (".q_proj.", ".to_q."), (".v_proj.", ".to_v."),
           (".o_proj.", ".to_out.0."), ("proj_in.1.", "proj_in_conv."), ("proj_out.1.", "proj_out_conv.")]

# Lo primero que lee la red: que tiene que hacer.
ORDER = {"make": "Fill the audio semantic mask based on the given conditions:", "part": "Repaint the mask area based on the given conditions:",
         "score": "Generate audio semantic tokens based on the given conditions:"}


def rename(key):
    for a, b in RENAMES:
        key = key.replace(a, b)
    return key


def steps_from(strength, steps=STEPS, shift=SHIFT):
    """Los pasos que quedan por dar cuando se parte de un audio con esa cantidad de ruido (1 = desde cero)."""
    grid = [1 - i / steps for i in range(steps)]
    grid = [shift * t / (1 + (shift - 1) * t) for t in grid]
    if strength >= 1:
        return grid
    s = max(0.05, float(strength))
    return [s] + [t for t in grid if t < s - 0.04]  # un paso diminuto no aporta nada y tarda como los demas


LOW, HIGH = 0.05, 0.02  # cuanto se corrige cada banda en cada paso, como en el programa oficial


def correct(x, clean, t):
    """La correccion del programa oficial (DCW): con pocos pasos, la red se queda corta en lo que cambia despacio y en el detalle. x: el paso siguiente;
    clean: como acabaria desde aqui. Los dos (1, pasos, 64). Se separan en dos bandas (Haar) y las de x se alejan un poco de las de clean."""
    import torch

    n, half = x.shape[1], math.sqrt(0.5)
    if n % 2:
        x, clean = (torch.cat([k, torch.zeros_like(k[:, -1:])], 1) for k in (x, clean))
    slow, quick = lambda k: (k[:, ::2] + k[:, 1::2]) * half, lambda k: (k[:, ::2] - k[:, 1::2]) * half
    a, b = slow(x), quick(x)
    a, b = a + LOW * t * (a - slow(clean)), b + HIGH * (1 - t) * (b - quick(clean))
    return torch.stack([(a + b) * half, (a - b) * half], 2).flatten(1, 2)[:, :n]


def memory():
    """GB de memoria del ordenador (0: no se sabe)."""
    with contextlib.suppress(OSError, AttributeError, ValueError):
        if os.name != "nt":
            return os.sysconf("SC_PHYS_PAGES") * os.sysconf("SC_PAGE_SIZE") / 2**30

        class Status(ctypes.Structure):
            _fields_ = [("size", ctypes.c_ulong), ("load", ctypes.c_ulong)] + [(n, ctypes.c_ulonglong) for n in ("total", "free", "page", "page_free", "virtual", "virtual_free", "extended")]

        s = Status(size=ctypes.sizeof(Status))
        if ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(s)):
            return s.total / 2**30
    return 0


def lazy(net):
    """Para el procesador: los pesos se quedan a 16 bits en el archivo (el sistema los trae y los suelta solo) y cada capa los pasa a 32 justo al usarlos.
    Las cuentas son exactamente las de 32 bits, pero la red grande pide menos de 1 GB en vez de 7."""
    import torch
    from torch import nn
    from torch.nn import functional as F

    plain = (nn.Linear, nn.Embedding)
    for m in net.modules():
        if type(m) is nn.Linear:
            m.forward = (lambda m: lambda x: F.linear(x.float(), m.weight.float(), None if m.bias is None else m.bias.float()))(m)
        elif type(m) is nn.Embedding:
            m.forward = (lambda m: lambda x: F.embedding(x, m.weight).float())(m)
        for store in (m._parameters, m._buffers) if type(m) not in plain else ():
            for k, v in store.items():
                if v is not None and v.is_floating_point():
                    store[k] = nn.Parameter(v.detach().float(), requires_grad=False) if store is m._parameters else v.float()
    return net


def frames_of(seconds):
    return int(math.ceil(min(LONGEST, max(SHORTEST, float(seconds))) * RATE / HOP))


def asked(order, caption, seconds, bpm=0, key="", meter=""):
    """La peticion escrita como la aprendio la red."""
    data = "- bpm: %s\n- timesignature: %s\n- keyscale: %s\n- duration: %d seconds\n" % (int(round(bpm)) if bpm else "N/A", meter or "N/A", key or "N/A", int(seconds))
    return "# Instruction\n%s\n\n# Caption\n%s\n\n# Metas\n%s<|endoftext|>\n" % (order, caption, data)


def sung(tags, language=""):
    """Las partes de la cancion y, si se canta, su letra con el idioma en que esta ("es")."""
    return "# Languages\n%s\n\n# Lyric\n%s<|endoftext|>" % (language or "unknown", tags or "[Instrumental]")


def windows(n):
    """Los trozos en que se pasa de sonido a red y al reves: (desde, hasta) que se queda y (desde, hasta) que se calcula. Entero, medio
    minuto pide mas de 13 GB. Lo de fuera del borde no se nota: es mas de lo que cada muestra tiene en cuenta."""
    step, at = WINDOW - 2 * EDGE, 0
    while at < n:
        end = n if at + step + EDGE >= n else at + step
        yield at, end, max(0, at - EDGE), min(n, end + EDGE)
        at = end


class Engine:
    def __init__(self, folder, model="normal", device="cpu"):
        import torch

        self.torch, self.folder, self.model, self.device = torch, folder, model, torch.device(device)
        # Los pesos vienen a 16 bits. Sin tarjeta las cuentas van a 32, que es mucho mas rapido (ver 'lazy').
        self.light = self.device.type == "cpu"
        self.dtype = torch.float32 if self.light else torch.bfloat16

    # ------------------------------------------------------------ cargar
    def path(self, name):
        return os.path.join(self.folder, *name.split("/"))

    def free(self):
        """Lo que ocupaba la red que se acaba de soltar, de vuelta al sistema antes de cargar la siguiente."""
        gc.collect()
        if self.device.type == "cuda":
            self.torch.cuda.empty_cache()
        if sys.platform.startswith("linux"):
            with contextlib.suppress(OSError, AttributeError):
                ctypes.CDLL(None).malloc_trim(0)

    def fill(self, make, files, prefix="", into="", skip=(), dtype=None):
        """Crea una pieza y le pone sus pesos. Si falta algo, no es el modelo que se espera y no se usa. Se crea vacia: inventarse primero unos pesos
        al azar, para tirarlos despues, tarda mas que todo lo demas."""
        from safetensors import safe_open
        from transformers.initialization import no_init_weights

        with no_init_weights():
            net = make()
        want, state = {k: v.shape for k, v in net.state_dict().items()}, {}
        for file in [files] if isinstance(files, str) else files:
            with safe_open(self.path(file), framework="pt", device="cpu") as f:
                for k in f.keys():
                    if not k.startswith(prefix):
                        continue
                    n = into + k[len(prefix):]
                    n = n if n in want else into + rename(k[len(prefix):])
                    if n in want:
                        state[n] = f.get_tensor(k).to(self.device, dtype or (self.torch.bfloat16 if self.light else self.dtype))
        lost = sorted(k for k in want if k not in skip and (k not in state or state[k].shape != want[k]))
        if lost and not (len(lost) == 1 and lost[0] == "lm_head.weight"):  # esa es la misma que la de entrada
            raise ValueError("Al modelo de música le faltan piezas (%s...). Repáralo desde «IA de música»." % lost[0])
        net.load_state_dict(state, strict=False, assign=True)
        if lost:
            net.tie_weights()
        net = net.to(self.device).eval()
        return lazy(net) if self.light and dtype is None else net

    def _silence(self):
        z = self.torch.load(self.path("silence.pt"), map_location="cpu", weights_only=True)
        return z.transpose(1, 2) if z.shape[1] == 64 else z

    def _words_net(self):
        from diffusers.pipelines.ace_step.modeling_ace_step import AceStepConditionEncoder

        files, prefix = ("large-words.safetensors", "") if self.model == "large" else ("normal.safetensors", "encoder.")
        return self.fill(lambda: AceStepConditionEncoder(**WORDS), files, prefix, skip=("silence_latent", "null_condition_emb"))

    def _music_net(self):
        from diffusers import AceStepTransformer1DModel

        if self.model == "large":
            return self.fill(lambda: AceStepTransformer1DModel(**LARGE), ["large-1.safetensors", "large-2.safetensors"])
        return self.fill(lambda: AceStepTransformer1DModel(**MUSIC), "normal.safetensors", "decoder.")

    def _sound_net(self):
        from diffusers import AutoencoderOobleck

        return self.fill(lambda: AutoencoderOobleck(**SOUND), "sound.safetensors", dtype=self.torch.float32)

    def _score_net(self, kind):
        """Lo que lee y escribe la partitura (cinco codigos por segundo). Es la misma en los dos modelos."""
        from diffusers.pipelines.ace_step import modeling_ace_step as m

        files, prefix = ("large-%s.safetensors" % kind, "") if self.model == "large" else ("normal.safetensors", kind + ".")
        if kind == "tokenizer":
            return self.fill(lambda: m.AceStepAudioTokenizer(fsq_dim=TOKENS["hidden_size"], fsq_input_levels=[8, 8, 8, 5, 5, 5], fsq_input_num_quantizers=1, **TOKENS), files, prefix)
        return self.fill(lambda: m.AceStepAudioTokenDetokenizer(**TOKENS), files, prefix)

    # ------------------------------------------------------------ etapas
    def read(self, prompts, tags, language=""):
        """Lee la peticion y las partes de la cancion, con su letra si se canta. prompts: una o varias peticiones para las mismas partes. Devuelve una lectura de cada una
        y la de las partes."""
        torch = self.torch
        from transformers import PreTrainedTokenizerFast, Qwen3Config, Qwen3Model

        net = self.fill(lambda: Qwen3Model(Qwen3Config(rope_theta=1000000, **TEXT)), "text/model.safetensors")
        tok = PreTrainedTokenizerFast(tokenizer_file=self.path("text/tokenizer.json"))
        ids = [tok(p, truncation=True, max_length=LONG_TEXT, return_tensors="pt").input_ids.to(self.device) for p in prompts]
        b = tok(sung(tags, language), return_tensors="pt").input_ids.to(self.device)
        if b.shape[1] > LONG_LYRICS:
            raise ValueError("La letra es demasiado larga para cantarla de una vez. Divídela en dos canciones.")
        size = lambda text: len(tok(text, add_special_tokens=False).input_ids)
        head, end = size(sung(" ", language).split(" <|")[0]), size(sung(tags, language).split("<|endoftext|>")[0])
        self.lyrics = {"ids": b[0, head:end].tolist(), "span": (head, end), "tok": tok}  # que fichas son la letra, para saber despues donde cae
        texts, words = [net(input_ids=a).last_hidden_state.cpu() for a in ids], net.get_input_embeddings()(b).cpu()
        del net
        self.free()
        return texts, words

    def listen(self, audio, told=None):
        """Un audio (canales, muestras) como lo entiende la red: (1, pasos, 64)."""
        torch, net, out = self.torch, self._sound_net(), []
        n = audio.shape[1] // HOP
        for a, b, lo, hi in windows(n):
            h = net.encoder(torch.from_numpy(audio[:, lo * HOP:hi * HOP].copy()).unsqueeze(0).to(self.device))
            out.append(h.chunk(2, dim=1)[0][:, :, a - lo:b - lo].float().cpu())
            if told:
                told(b / n)
        del net
        self.free()
        return torch.cat(out, 2).transpose(1, 2)

    def score(self, z=None, codes=None):
        """La partitura que sigue la red: la de un audio (z, lo que devuelve 'listen') o la que ha escrito el planificador (codes)."""
        torch, net = self.torch, self._score_net("tokenizer")
        if codes is not None:
            got = net.quantizer.get_output_from_indices(torch.tensor([codes], device=self.device).unsqueeze(-1))
        else:
            got = net.tokenize(z.to(self.device, self.dtype), self._silence())[0]
        del net
        self.free()
        net = self._score_net("detokenizer")
        out = net(got.to(self.device, self.dtype)).float().cpu()
        del net
        self.free()
        return out

    def _heed(self, net, z, known, context):
        """Con la pieza ya hecha, a que ficha de la letra mira la red en cada momento: (cabezas, fichas, trozos de 80 ms). Un cuarto de paso."""
        torch, seen, hooks, layers = self.torch, [], [], net.layers

        def look(heads):
            def hook(m, args, kw):
                q = m.norm_q(m.to_q(kw["hidden_states"]).unflatten(-1, (m.heads, m.head_dim)))[0]
                k = m.norm_k(m.to_k(kw["encoder_hidden_states"]).unflatten(-1, (m.kv_heads, m.head_dim)))[0]
                a, b = self.lyrics["span"]
                for h in heads:
                    seen.append(torch.softmax((q[:, h] @ k[:, h * m.kv_heads // m.heads].T) * m.scaling, -1)[:, a:b].T.float().cpu())
            return hook

        try:
            for i, heads in HEEDS.items():
                hooks.append(layers[i].cross_attn.register_forward_pre_hook(look(heads), with_kwargs=True))
            net.layers = layers[:max(HEEDS) + 1]  # las demas capas no hacen falta
            t = 1 / STEPS
            noise = torch.randn(z.shape, generator=torch.Generator().manual_seed(42))
            when = torch.full((1,), t, device=self.device, dtype=self.dtype)
            net(hidden_states=(t * noise + (1 - t) * z).to(self.device, self.dtype), timestep=when, timestep_r=when, encoder_hidden_states=known, context_latents=context,
                return_dict=False)
        finally:
            net.layers = layers
            for h in hooks:
                h.remove()
        return torch.stack(seen).numpy()

    def compose(self, texts, words, length, seeds, start=None, strength=1.0, part=None, old=None, like=None, scores=(), lead=0, told=None, fix=False, heed=None, look=None):
        """Los pasos de ruido a musica. Devuelve una pieza por semilla.
        start: el audio de partida; like: un audio al que parecerse en el timbre; scores: la partitura que tiene que seguir (de 'score'), una para
        todas o una por semilla; lead: en cuantos pasos la sigue (0: en todos; en los demas va suelta, con la ultima de 'texts'); part: (desde, hasta)
        en pasos, si solo se rehace ese trozo de 'old'. Lo de alrededor lo oye, para enlazar; fix: con la correccion del programa oficial;
        heed: una lista donde dejar, por pieza, a que palabra atiende en cada momento (ver verses.py); look: a los tres pasos se le ensena cada pieza y su
        partitura, y puede devolver (partitura, ruido): la pieza empieza de nuevo con ella, y con otro ruido si no es 0 (ver rhythm.py)."""
        torch, dev, dt = self.torch, self.device, self.dtype
        quiet, net = self._silence(), self._words_net()
        timbre = (like if like is not None else quiet)[:, :750].to(dev, dt)
        yes = lambda x: torch.ones(x.shape[:2], dtype=torch.bool, device=dev)
        words, known = words.to(dev, dt), []
        for text in (x.to(dev, dt) for x in texts):
            known.append(net(text_hidden_states=text, text_attention_mask=yes(text), lyric_hidden_states=words, lyric_attention_mask=yes(words),
                             refer_audio_acoustic_hidden_states_packed=timbre, refer_audio_order_mask=torch.zeros(1, dtype=torch.long, device=dev))[0])
        del net
        self.free()
        ground = quiet.repeat(1, length // quiet.shape[1] + 1, 1)[:, :length]
        make = torch.ones(1, length, 1)
        if part:
            make[:] = 0
            make[:, part[0]:part[1]] = 1
            start = start if start is None else torch.where(make > 0.5, start[:, :length], old[:, :length])
        net, grid, out = self._music_net(), steps_from(1.0 if start is None else strength), []
        around = lambda g: torch.cat([torch.where(make > 0.5, g, old[:, :length]) if part else g, make.expand(-1, -1, 64)], -1).to(dev, dt)
        alone = around(ground)
        whole, done = len(grid) + (2 * LOOK if look and scores else 0), 0
        for n, seed in enumerate(seeds):
            noise = torch.randn((1, length, 64), generator=torch.Generator().manual_seed(int(seed)))
            score, again = scores[min(n, len(scores) - 1)] if scores else None, True
            while again:
                guided, again = None, False
                if score is not None:
                    follow, g = score[:, :length], ground.clone()
                    g[:, :follow.shape[1]] = follow
                    guided = around(g)
                x = noise if grid[0] >= 1 else grid[0] * noise + (1 - grid[0]) * start[:, :length]
                x = x.to(dev, dt)
                for i, t in enumerate(grid):
                    when, led = torch.full((1,), t, device=dev, dtype=dt), guided is not None and (not lead or i < lead)
                    v = net(hidden_states=x, timestep=when, timestep_r=when, encoder_hidden_states=known[0 if led or guided is None else -1],
                            context_latents=guided if led else alone, return_dict=False)[0].float()
                    x = x.float()
                    y, clean = x + ((grid[i + 1] if i + 1 < len(grid) else 0.0) - t) * v, x - t * v
                    x = (correct(y, clean, t) if fix else y).to(dt)
                    done += 1
                    if told:
                        told(min(done / whole, n + 1) / len(seeds))
                    if look and guided is not None and i + 1 == LOOK and (other := look(n, clean[0].cpu().numpy(), score)) is not None:
                        (score, fresh), again = other, True
                        if fresh:
                            noise = torch.randn((1, length, 64), generator=torch.Generator().manual_seed((int(seed) + fresh * FRESH) & 0x7FFFFFFF))
                        break
            done = whole * (n + 1)
            if not torch.isfinite(x).all():
                raise ValueError("La tarjeta ha dado números que no valen. Prueba otra vez o elige «Procesador».")
            out.append(x.float().cpu())
            if heed is not None:
                last = guided is not None and (not lead or lead >= len(grid))  # como en el ultimo paso
                heed.append(self._heed(net, out[-1], known[0 if last or guided is None else -1], guided if last else alone))
        del net
        self.free()
        return out

    def play(self, pieces, told=None):
        """De la red al sonido: un audio (canales, muestras) por pieza."""
        torch, net, out = self.torch, self._sound_net(), []
        for i, z in enumerate(pieces):
            n, parts = z.shape[1], []
            for a, b, lo, hi in windows(n):
                x = net.decoder(z[:, lo:hi].to(self.device).transpose(1, 2))
                parts.append(x[0, :, (a - lo) * HOP:(b - lo) * HOP].float().cpu())
                if told:
                    told((i + b / n) / len(pieces))
            out.append(torch.cat(parts, 1).numpy())
        del net
        self.free()
        return out


@contextlib.contextmanager
def quietly():
    """Las bibliotecas escriben barras y avisos por la salida que lee el programa: fuera. Y ninguna se conecta a nada."""
    import logging
    import warnings

    for k in ("HF_HUB_OFFLINE", "TRANSFORMERS_OFFLINE", "HF_HUB_DISABLE_TELEMETRY", "DO_NOT_TRACK"):
        os.environ[k] = "1"
    logging.disable(logging.WARNING)
    with warnings.catch_warnings():
        warnings.simplefilter("ignore")
        yield
