"""El planificador: escribe la cancion antes de que nadie la toque.

Es la red de lenguaje de ACE-Step 1.5 (1.700 millones de parametros). Lee la peticion y escribe cinco codigos por segundo; cada uno dice
que pasa en ese momento: la nota, el golpe, quien toca. Despues la otra red los convierte en sonido. Solo hace falta para crear desde
cero: sobre una base de SURGE, la base ya dice todo eso."""
from .engine import ORDER, memory

CODES = 64000  # cuantos codigos distintos hay (8·8·8·5·5·5)
FIRST = 151669  # el numero de «<|audio_code_0|>»; van seguidos
RATE = 5  # codigos por segundo
START, END = "<|im_start|>", "<|im_end|>"

CONFIG = {"hidden_size": 2048, "intermediate_size": 6144, "num_hidden_layers": 28, "num_attention_heads": 16, "num_key_value_heads": 8, "head_dim": 128,
          "vocab_size": 217204, "max_position_embeddings": 40960, "rms_norm_eps": 1e-6, "tie_word_embeddings": True, "attention_bias": False,
          "bos_token_id": 151643, "eos_token_id": 151645}


def script(caption, tags, seconds, bpm=0, key="", meter="4"):
    """La conversacion tal como la aprendio: la orden, la peticion y los datos de la cancion ya decididos."""
    facts = (["bpm: %d" % round(bpm)] if bpm else []) + ["caption: " + caption, "duration: %d" % int(seconds)]
    facts += (["keyscale: " + key] if key else []) + ["language: unknown", "timesignature: '%s'" % (meter or "4")]
    return ("%ssystem\n# Instruction\n%s\n\n%s\n%suser\n# Caption\n%s\n\n# Lyric\n%s\n%s\n%sassistant\n<think>\n%s\n</think>\n\n"
            % (START, ORDER["score"], END, START, caption, tags or "[Instrumental]", END, START, "\n".join(facts)))


def pick(logits, generator, temperature=0.85, top=0.9):
    """Un codigo al azar entre los que suman casi toda la probabilidad."""
    import torch

    p, order = torch.softmax(logits.float() / temperature, -1).sort(descending=True)
    p = p * ((p.cumsum(0) - p) < top)
    return int(order[torch.multinomial(p / p.sum(), 1, generator=generator)])


def write(box, caption, tags, seconds, seed, bpm=0, key="", meter="4", guide=2.0, told=None):
    """Los codigos de una cancion: una lista de seconds * 5 numeros. 'box': el Engine, que sabe donde estan los archivos y en que se calcula."""
    torch = box.torch
    from transformers import PreTrainedTokenizerFast, Qwen3Config, Qwen3ForCausalLM

    # Escribe de paso en paso: aqui 'lazy' pasaria la red entera por cada uno. Sin tarjeta, a 32 bits si cabe (7 GB) y si no, a 16, que es mas lento.
    small = box.device.type == "cuda" or 0 < memory() < 12
    net = box.fill(lambda: Qwen3ForCausalLM(Qwen3Config(rope_theta=1000000, **CONFIG)), "planner/model.safetensors", into="model.", dtype=torch.bfloat16 if small else torch.float32)
    tok = PreTrainedTokenizerFast(tokenizer_file=box.path("planner/tokenizer.json"))
    if tok.convert_tokens_to_ids("<|audio_code_0|>") != FIRST:
        raise ValueError("El planificador no es el que se esperaba. Repáralo desde «IA de música».")
    # Dos lecturas a la vez: con la peticion y sin ella. Lo que cambia entre las dos es lo que se ha pedido, y se exagera un poco.
    texts = [script(c, tags, seconds, bpm, key, meter) for c in (caption, "NO USER INPUT")]
    runs = [net(torch.tensor([tok(t, add_special_tokens=False).input_ids], device=box.device), use_cache=True) for t in texts]
    past, last = [r.past_key_values for r in runs], [r.logits[0, -1, FIRST:FIRST + CODES].float() for r in runs]
    dice, out, n = torch.Generator().manual_seed(int(seed)), [], int(seconds) * RATE
    for i in range(n):
        code = pick((last[1] + guide * (last[0] - last[1])).cpu(), dice)
        out.append(code)
        if told and i % 5 == 0:
            told((i + 1) / n)
        if i + 1 == n:
            break
        word = torch.tensor([[FIRST + code]], device=box.device)
        for k in (0, 1):
            r = net(word, past_key_values=past[k], use_cache=True)
            past[k], last[k] = r.past_key_values, r.logits[0, -1, FIRST:FIRST + CODES].float()
    del net, runs, past, last
    box.free()
    return out
