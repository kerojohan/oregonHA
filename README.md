# oregonHA

Proyecto derivado de `hx711-2` para leer temperatura desde un endpoint HTTP y emitirla por RF (Oregon) con ESP32-WROOM + CC1101 o FS1000A.

## Archivos
- `oregonHA.ino`
- `config.h`
- `secrets.h`
- `secrets.h.example`

## Identidad de red
- El emisor Oregon anuncia OTA/mDNS como `oregon-http.local`; el 24/09/2026 se resolvió en `192.168.1.52` (MAC `a0:b7:65:2c:06:28`).
- `192.168.1.73` / `esp32-traster-lora-receiver` es el receptor de alarma LoRa, no este emisor. No usarlo para OTA ni pruebas del Oregon.

## Notas
- Configura `TEMPERATURE_URL` en `config.h`; el endpoint debe devolver únicamente un número, por ejemplo `23.4`.
- Ajusta `TEMPERATURE_HTTP_TIMEOUT_MS` si el servidor necesita más tiempo.
- El perfil final desplegado usa `OREGON_CHANNEL = 1` y `OREGON_DEVICE_ID = 247`.
- Las cadencias objetivo por canal son: canal 1 = 39 s, canal 2 = 41 s y canal 4 = 43 s.
- El firmware estable usa `OREGON_Q_STATE = 0x8` y calcula `byte6`/`byte7` con checksum Oregon y CRC8 EC40.
- Cada ciclo emite una sola ráfaga con `OREGON_FRAME_REPEATS = 2`, separadas por `OREGON_GAP_US`, cada 39 s en el perfil final.
- La fase se conserva con `OREGON_PERSIST_TX_PHASE = true`; no borrar NVS durante una OTA.
- Si el endpoint HTTP no responde a tiempo reutiliza la última temperatura válida persistida.

## Perfil ESP32-WROOM + CC1101 validado

Valores activos en `config.h`:

| Parámetro | Valor | Motivo |
| --- | ---: | --- |
| `RF_BACKEND` | `RF_BACKEND_CC1101` | Usa CC1101 en OOK asíncrono por SPI. |
| `TX_GPIO` | GPIO4 | Entrada de datos asíncrona al `GDO0` del CC1101. |
| `CC1101_SCK_GPIO` | GPIO18 | SPI SCK seguro en ESP32-WROOM. |
| `CC1101_MISO_GPIO` | GPIO19 | SPI MISO seguro en ESP32-WROOM. |
| `CC1101_MOSI_GPIO` | GPIO23 | SPI MOSI seguro en ESP32-WROOM. |
| `CC1101_CSN_GPIO` | GPIO5 | SPI CSN seguro en ESP32-WROOM. |
| `CC1101_INVERT_DATA` | `true` | Variante que produjo decodes `Oregon-THN132N`. |
| `CC1101_PKTCTRL0_VALUE` | `0x32` | Modo TX asíncrono validado. |
| `CC1101_ASYNC_DATA_RATE_BPS` | 2000 | Perfil ganador del barrido. |
| `CC1101_FREQ*` | `0x10B071` | Frecuencia nominal 433.920 MHz; rtl_433 mide ~433.971-433.978 MHz. |
| `OREGON_DEVICE_ID` | 247 | Identidad del clon final. |
| `OREGON_CHANNEL` | 1 | Canal del sensor original. |
| `OREGON_Q_STATE` | `0x8` | Estado EC40 del perfil final. |
| `OREGON_HIGH_US` | 496 µs | Duración alta Manchester medida en el original. |
| `OREGON_LOW_US` | 480 µs | Duración baja Manchester medida en el original. |
| `OREGON_GAP_US` | 8714 µs | Separación entre las dos tramas de la única ráfaga. |
| `OREGON_FRAME_REPEATS` | 2 | Dos tramas idénticas por ráfaga. |
| `OREGON_SEND_BURSTS` | 1 | Sin segunda ráfaga a +9 s. |
| `OREGON_CONTINUOUS_PERIOD_MS` | 39000 ms | Cadencia del perfil final canal 1. |
| `CC1101_RECOVER_EVERY_SENDS` | 0 | Recuperación suave del CC1101 desactivada. |
| `AUTO_RESTART_HOURS` | 0 | Reinicio ESP desactivado; no fue buena estrategia para BAR206. |

Cableado:

```text
CC1101 VCC  -> ESP32 3V3
CC1101 GND  -> ESP32 GND
CC1101 SCK  -> ESP32 GPIO18
CC1101 MISO -> ESP32 GPIO19
CC1101 MOSI -> ESP32 GPIO23
CC1101 CSN  -> ESP32 GPIO5
CC1101 GDO0 -> ESP32 GPIO4
CC1101 GDO2 -> sin conectar
```

Comprobación recomendada tras flashear:

```sh
rtl_433 -R 12 -M level -M time:iso -f 433920000 -s 250k -g 0 -F json -T 300s
```

No usar `-g auto` para validar esta variante: puede dar falsos negativos. Criterio esperado: `Oregon-THN132N id=247 ch=1`, temperatura del endpoint HTTP, frecuencia medida ~433.971-433.978 MHz y deltas de 39 s.

## Pruebas realizadas

- FS1000A en ESP32-WROOM funcionó con compensación `OREGON_HIGH_US=476`, `OREGON_LOW_US=504`, `OREGON_GAP_US=9290`; desvío medido aproximado `+4/-8/-4/+12 µs`, pero se descartó por deriva y estabilidad inferior.
- CC1101 falló inicialmente con `invert=false`; emitía señal pero sin decode THN132N.
- Barrido CC1101 encontró primer decode funcional con `invert=true`, `PKTCTRL0=0x32`, `drate=2000`, frecuencia nominal 433.920 MHz.
- El emisor original observado con SDR es `id=64`, canal 1, con dos decodificaciones por emisión y periodo aproximado de 39 s.
- El clon final observado con SDR es `id=247`, canal 1, con dos decodificaciones por emisión y periodo de 39 s.
- La segunda ráfaga a +9 s era un error de implementación y fue eliminada en `8b1f6d3`; el estado documental posterior está en `e5de801`.
- La OTA final se realizó en `192.168.1.52` y la fase de emisión se mantuvo persistida.
- La captura final del clon mostró `id=247 ch=1`, dos decodificaciones por emisión y deltas de 39 s.
