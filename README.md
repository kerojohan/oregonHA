# oregonHA

Proyecto derivado de `hx711-2` para leer temperatura desde Home Assistant y emitirla por RF (Oregon) con FS1000A.

## Archivos
- `oregonHA.ino`
- `config.h`
- `secrets.h`
- `secrets.h.example`

## Notas
- Define `SECRET_HA_TOKEN` en `secrets.h`.
- Ajusta `HA_TEMP_ENTITY_ID` en `config.h`.
- La cadencia se alinea al canal Oregon (39/41/43 s).
- Para la posición física 3 del THN132N/BAR206 usa `OREGON_CHANNEL = 4`.
- La emulación validada en pantalla usa `OREGON_DEVICE_ID = 255` y corrección R12 `0x9E1` para `channel=4`.
- El envío RF se refuerza con una segunda ráfaga separada dentro del slot para evitar pérdidas sin saturar la BAR206.
- Al arrancar emite una trama inicial para fijar `id/channel`; si HA no responde a tiempo reutiliza la última temperatura válida persistida.
