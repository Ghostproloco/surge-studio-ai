# VST3 SDK (solo `pluginterfaces`)

Copia sin cambios de la carpeta `pluginterfaces` del VST 3 SDK de Steinberg (licencia MIT, ver `LICENSE.txt`), sin la subcarpeta `test/`.

- Repositorio: https://github.com/steinbergmedia/vst3sdk
- Commit del SDK: `3cdf9ca5d1f5b1b21e0a86832aa4abe55607bd96` (serie 3.8)
- Commit de `pluginterfaces`: `4f547e8e102b47de4a8b8aaf343c73b700786372`

SURGE STUDIO AI solo usa las interfaces. No incluye `public.sdk`, VSTGUI ni ejemplos de Steinberg: la carga de módulos, los objetos del anfitrión y el editor genérico son código propio (`services/plugins/`).

"VST" es una marca registrada de Steinberg Media Technologies GmbH.
