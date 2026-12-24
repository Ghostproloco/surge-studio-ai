"""El planificador: escribe la cancion antes de que nadie la toque.

Es la red de lenguaje de ACE-Step 1.5 (1.700 millones de parametros). Lee la peticion y escribe cinco codigos por segundo; cada uno dice
que pasa en ese momento: la nota, el golpe, quien toca. Despues la otra red los convierte en sonido. Solo hace falta para crear desde
cero: sobre una base de SURGE, la base ya dice todo eso."""
import math

from .engine import ORDER, memory

CODES = 64000  # cuantos codigos distintos hay (8·8·8·5·5·5)
FIRST = 151669  # el numero de «<|audio_code_0|>»; van seguidos
RATE = 5  # codigos por segundo
TOGETHER = 2  # versiones que escribe a la vez: lo que recuerda de una cancion larga ocupa unos 200 MB por version
START, END = "<|im_start|>", "<|im_end|>"

CONFIG = {"hidden_size": 2048, "intermediate_size": 6144, "num_hidden_layers": 28, "num_attention_heads": 16, "num_key_value_heads": 8, "head_dim": 128,
          "vocab_size": 217204, "max_position_embeddings": 40960, "rms_norm_eps": 1e-6, "tie_word_embeddings": True, "attention_bias": False,
          "bos_token_id": 151643, "eos_token_id": 151645}


def fold(key, text, width=80):
    """'clave: texto' partido en lineas como YAML, que es como estaban escritos los datos con los que aprendio."""
    out, col = key + ":", len(key) + 1
    for i, w in enumerate(text.split(" ")):
        if i and col > width:
            out, col = out + "\n  " + w, 2 + len(w)
        else:
            out, col = out + " " + w, col + 1 + len(w)
    return out


def talk(asked, thought):
    return "%ssystem\n# Instruction\n%s\n\n%s\n%suser\n%s%s\n%sassistant\n<think>\n%s\n</think>\n\n" % (START, ORDER["score"], END, START, asked, END, START, thought)


def script(caption, tags, seconds, bpm=0, key="", meter="4", language=""):
    """La conversacion tal como la aprendio: la orden, la peticion y los datos de la cancion ya decididos."""
    facts = (["bpm: %d" % round(bpm)] if bpm else []) + [fold("caption", caption), "duration: %d" % int(seconds)]
    facts += (["keyscale: " + key] if key else []) + ["language: " + (language or "unknown"), "timesignature: %s" % (meter or "4")]
    return talk("# Caption\n%s\n\n# Lyric\n%s\n" % (caption, tags or "[Instrumental]"), "\n".join(facts))


NOTHING = talk("NO USER INPUT", "")  # la misma conversacion sin pedir nada, como la vio una de cada tantas veces al aprender


def pick(logits, generator, temperature=0.85, top=0.9):
    """Un codigo al azar entre los que suman casi toda la probabilidad."""
    import torch

    p, order = torch.softmax(logits.float() / temperature, -1).sort(descending=True)
    p = p * ((p.cumsum(0) - p) < top)
    return int(order[torch.multinomial(p / p.sum(), 1, generator=generator)])


class Writer:
    """La red que compone, ya cargada y con lo que se le pide leido. 'box': el Engine, que sabe donde estan los archivos y en que se calcula."""

    def __init__(self, box, caption, tags, seconds, bpm=0, key="", meter="4", guide=2.0, language=""):
        torch, self.box, self.guide = box.torch, box, guide
        from transformers import PreTrainedTokenizerFast, Qwen3Config, Qwen3ForCausalLM

        # Escribe de paso en paso: aqui 'lazy' pasaria la red entera por cada uno. Sin tarjeta, a 32 bits si cabe (7 GB) y si no, a 16, que es mas lento.
        small = box.device.type == "cuda" or 0 < memory() < 12
        self.net = box.fill(lambda: Qwen3ForCausalLM(Qwen3Config(rope_theta=1000000, **CONFIG)), "planner/model.safetensors", into="model.", dtype=torch.bfloat16 if small else torch.float32)
        tok = PreTrainedTokenizerFast(tokenizer_file=box.path("planner/tokenizer.json"))
        if tok.convert_tokens_to_ids("<|audio_code_0|>") != FIRST:
            raise ValueError("El planificador no es el que se esperaba. Repáralo desde «IA de música».")
        whole = math.ceil(seconds)  # segundos enteros, y de mas: si faltan, el final se queda sin escribir
        self.codes = whole * RATE
        # Dos lecturas de cada version a la vez: con la peticion y sin nada. Lo que cambia entre las dos es lo que se ha pedido (la letra tambien), y se exagera un poco.
        self.asked, self.nothing = (tok(t, add_special_tokens=False).input_ids for t in (script(caption, tags, whole, bpm, key, meter, language), NOTHING))

    def write(self, seeds, starts=None, until=None, told=None):
        """Los codigos de una cancion por semilla, cinco por segundo. starts: lo que ya lleva escrito cada una, y sigue desde ahi. until: hasta que codigo (toda la cancion)."""
        torch, dev = self.box.torch, self.box.device
        starts, until, out, r = starts or [[] for _ in seeds], min(until or self.codes, self.codes), [], None
        for first in range(0, len(seeds), TOGETHER):
            now, codes = seeds[first:first + TOGETHER], [list(c) for c in starts[first:first + TOGETHER]]
            k, n = len(now), max(0, until - min(map(len, codes)))
            ids = [who + [FIRST + c for c in x] for who in (self.asked, self.nothing) for x in codes]
            long = max(map(len, ids))
            mask = torch.tensor([[0] * (long - len(x)) + [1] * len(x) for x in ids], device=dev)  # las cortas, rellenas por delante
            where = (mask.cumsum(-1) - 1).clamp_min(0)
            r = self.net(torch.tensor([[0] * (long - len(x)) + x for x in ids], device=dev), attention_mask=mask, position_ids=where, use_cache=True, logits_to_keep=1) if n else None
            where, dice = where[:, -1:], [torch.Generator().manual_seed((int(s) + len(c)) & 0x7FFFFFFF) for s, c in zip(now, codes)]
            for i in range(n):
                last = r.logits[:, -1, FIRST:FIRST + CODES].float()
                lean = (last[k:] + self.guide * (last[:k] - last[k:])).cpu()
                new = [pick(lean[j], dice[j]) for j in range(k)]
                for c, x in zip(codes, new):
                    c.append(x)
                if told and i % 5 == 0:
                    told((first + k * (i + 1) / n) / len(seeds))
                if i + 1 == n:
                    break
                where, mask = where + 1, torch.cat([mask, mask.new_ones(2 * k, 1)], 1)
                r = self.net(torch.tensor([[FIRST + x] for x in new * 2], device=dev), attention_mask=mask, position_ids=where, past_key_values=r.past_key_values, use_cache=True)
            out += [c[:until] for c in codes]
        del r
        return out

    def close(self):
        self.net = None
        self.box.free()


def write(box, caption, tags, seconds, seeds, bpm=0, key="", meter="4", guide=2.0, told=None, language=""):
    """Las canciones enteras, una por semilla."""
    w = Writer(box, caption, tags, seconds, bpm, key, meter, guide, language)
    try:
        return w.write(seeds, told=told)
    finally:
        w.close()
