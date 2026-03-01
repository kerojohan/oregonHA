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
