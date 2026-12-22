# Aviso de versiones nuevas (1.9)

SURGE STUDIO AI puede avisar de que hay una version nueva. Es **opcional y esta desactivado por defecto**.

## Que hace y que no hace

- Se activa en el menu principal (icono de engranaje) > **Actualizaciones** > *Avisar de versiones nuevas*.
  Tambien hay *Comprobar ahora* (una consulta en ese momento, aunque el aviso este desactivado).
- Con el aviso activado, al abrir el programa se consulta **como mucho una vez cada 24 horas**.
- Consulta un unico archivo pequeno: `https://legendcourt.com/surge/version.json` (fijo, no configurable).
  - Solo HTTPS y solo el dominio `legendcourt.com` / `www.legendcourt.com`. Sin redirecciones.
  - Peticion GET sin datos de la persona: el unico dato es el agente `SURGE-STUDIO-AI/<version>`.
  - Respuesta de como mucho 64 KB; si no es valida, se ignora.
- **Nunca descarga ni instala nada.** Si hay una version nueva lo dice y ofrece *Abrir la pagina de descarga*
  en el navegador (y solo si esa pagina es de `legendcourt.com`). Instalar es siempre decision de la persona.
- Solo en la version de Windows (WinHTTP, con el proxy del sistema). En Linux dice que no esta disponible y en
  la version web no aparece.
- *Incluir versiones de prueba (beta)*: tambien avisa de alpha/beta/rc. Quien ya usa una version de prueba ve
  tambien las siguientes de prueba.

## Formato de version.json

```json
{
  "latest": "1.9.0",
  "latestBeta": "2.0.0-beta.1",
  "page": "https://legendcourt.com/surge",
  "notes": "Texto corto opcional (max. 400 caracteres)"
}
```

- `latest` (obligatorio): ultima version estable, `X.Y.Z`.
- `latestBeta` (opcional): ultima de prueba, `X.Y.Z-alpha.N`, `-beta.N` o `-rc.N`.
- `page` (opcional): pagina de descarga en `https://legendcourt.com/...`; si falta, `https://legendcourt.com/surge`.
- Orden: `alpha < beta < rc < estable` con el mismo numero; `1.10.0 > 1.9.0`.

## Pendiente del propietario

**`version.json` no esta publicado.** Publicarlo en legendcourt.com es publicar una version y requiere la
autorizacion del propietario. Mientras no exista, *Comprobar ahora* dira "La web respondio 404" (o que no hay
conexion) y no pasara nada mas.

## Pruebas

- `tests/unit/test_update.cpp`: comparacion de versiones, URLs aceptadas y rechazadas (http, otros dominios,
  usuario en la URL, otro puerto), validacion del manifiesto (pagina de otro dominio = manifiesto rechazado),
  decision con y sin betas, desactivado por defecto, una vez al dia.
- En la app (Linux): menu y *Comprobar ahora* probados; responde que solo esta disponible en Windows.
- **No probado:** la peticion real por WinHTTP en Windows (no hay Windows aqui y el manifiesto no existe).
