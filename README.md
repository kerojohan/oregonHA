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
- Para la posición física 3 del THN132N/BAR206 usa `OREGON_CHANNEL = 4`.
- La emulación validada en pantalla usa `OREGON_DEVICE_ID = 255` y corrección R12 `0x9E1` para `channel=4`.
- Si HA no responde a tiempo reutiliza la última temperatura válida persistida.

## Timings validados en monitor BAR206

Valores activos en `config.h`:

| Parámetro | Valor | Motivo |
| --- | ---: | --- |
| `OREGON_CONTINUOUS_PERIOD_SEC` | 43 s | Cadencia estable para canal físico 3 (`OREGON_CHANNEL = 4`). |
| `TEMP_PREP_SEC` | 35 s | Despierta con margen suficiente para WiFi, HA y preparación RF antes del slot. |
| `OREGON_HIGH_US` | 471 µs | Duración alta Manchester medida/ajustada contra capturas BAR206. |
| `OREGON_LOW_US` | 506 µs | Duración baja Manchester medida/ajustada contra capturas BAR206. |
| `OREGON_GAP_US` | 8714 µs | Separación entre frames dentro de la ráfaga. |
| `OREGON_FRAME_REPEATS` | 2 | Dos frames Oregon por ráfaga; rtl_433 los ve como `MATCH` + `DUP`. |
| `OREGON_SEND_BURSTS` | 2 | Segunda ráfaga para reducir pérdidas que acababan en `--` en pantalla. |
| `OREGON_BURST_GAP_MS` | 9000 ms | Separa las ráfagas dentro del slot sin llenar todo el periodo de 43 s. |
| `OREGON_LATE_SEND_GRACE_SEC` | 6 s | Si el boot llega más tarde, salta al siguiente slot en vez de emitir descuadrado. |

Comprobación recomendada tras flashear:

```sh
scripts/rtl433_oregon_probe.sh -c 4 -i 255 -T 7200 -s 300 --period 43 -o rtl433_bursts2_2h.log
```

Criterio esperado: deltas de 43 s, pocos o ningún `lost=`, temperatura RF dentro de `0.2 C` respecto a HA y sin `--` en la BAR206 durante 2 h.
