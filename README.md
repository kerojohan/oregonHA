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
- Para la posición física 3 del THN132N/BAR206 usa `OREGON_CHANNEL = 4`.
- El firmware estable usa `OREGON_Q_STATE = 0x8` y calcula `byte6`/`byte7` con checksum Oregon y CRC8 EC40.
- La aceptación en BAR206 debe comprobarse físicamente para cada perfil de canal/House/q.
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
| `OREGON_HIGH_US` | 471 µs | Duración alta Manchester medida/ajustada contra capturas BAR206. |
| `OREGON_LOW_US` | 506 µs | Duración baja Manchester medida/ajustada contra capturas BAR206. |
| `OREGON_GAP_US` | 8714 µs | Separación entre frames dentro de la ráfaga. |
| `OREGON_BURST_GAP_MS` | 9000 ms | Separación entre ráfagas dentro del slot. |
| `OREGON_CONTINUOUS_PERIOD_MS` | 43011 ms | Cadencia observada como 43.0 s en rtl_433. |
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

No usar `-g auto` para validar esta variante: puede dar falsos negativos. Criterio esperado: `Oregon-THN132N id=255 ch=4`, temperatura del endpoint HTTP, frecuencia medida ~433.971-433.978 MHz, SNR > 9 dB y deltas de 43 s.

## Pruebas realizadas

- FS1000A en ESP32-WROOM funcionó con compensación `OREGON_HIGH_US=476`, `OREGON_LOW_US=504`, `OREGON_GAP_US=9290`; desvío medido aproximado `+4/-8/-4/+12 µs`, pero se descartó por deriva y estabilidad inferior.
- CC1101 falló inicialmente con `invert=false`; emitía señal pero sin decode THN132N.
- Barrido CC1101 encontró primer decode funcional con `invert=true`, `PKTCTRL0=0x32`, `drate=2000`, frecuencia nominal 433.920 MHz.
- Validación CC1101 5 min: decodes `Oregon-THN132N id=255 ch=4`, cadencia ~43 s, RSSI ~+1.6 dB, SNR ~8.7-10.2 dB.
- Tras falsos negativos de SDR, se confirmó que `-g 0` decodifica correctamente: `30.7-30.9 °C`, frecuencia medida `433.971-433.977 MHz`, SNR hasta 33 dB.
- Autorestart cada 12 h provocó `--`/no fue fiable para BAR206; se desactivó.
- Recuperación suave del CC1101 se probó forzada cada envío: 6 ventanas seguidas OK, cadencia 43.0 s.
- Recuperación normal cada 500 envíos se flasheó y validó: decodes `30.6 °C`, `id=255 ch=4`, cadencia 43.0 s.
