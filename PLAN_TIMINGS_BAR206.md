# Perfil final Oregon THN132N con timings internos

## Objetivo

Mantener el perfil final ESP32-WROOM + CC1101 compatible con el sensor original THN132N y con el monitor BAR206. La validación combina la forma temporal medida, la decodificación `rtl_433` y la observación del patrón de ráfagas.

El perfil final reproduce dos tramas idénticas en una única ráfaga y no realiza una segunda ráfaga separada 9 s.

## Referencia original medida

Captura de referencia: `original_live_20260823_raw_250k_300s.cu8`.

Timings físicos objetivo:

- `HIGH short`: `496 us`
- `LOW short`: `480 us`
- `HIGH long`: `984 us`
- `LOW long`: `968 us`
- Gap entre repeticiones internas: `9290–9516 us`
- Repeticiones internas por ráfaga: `2`
- Periodo externo entre emisiones: `39 s`

## Estado actual del firmware

Archivo principal: `derivados/oregonHA/oregonHA.ino`.

Configuración actual: `derivados/oregonHA/config.h`.

Valores actuales:

- `OREGON_CHANNEL = 1`
- `OREGON_DEVICE_ID = 247`
- `OREGON_Q_STATE = 0x8`
- `OREGON_HIGH_US = 496`
- `OREGON_LOW_US = 480`
- `OREGON_GAP_US = 8714`
- `OREGON_FRAME_REPEATS = 2`
- `OREGON_SEND_BURSTS = 1`
- `OREGON_BURST_GAP_MS = 0`
- `OREGON_CONTINUOUS_PERIOD_SEC = 39`

El emisor actual genera cada bit como un símbolo RMT simple:

- bit `1`: HIGH `high_us`, LOW `low_us`
- bit `0`: LOW `low_us`, HIGH `high_us`

Eso fuerza una única duración high y low para todos los elementos. No permite modelar explícitamente high/low cortos y largos separados.

## Estado de validación

El perfil final ya está aplicado en `config.h` y desplegado por OTA. No modificar los timings sin una nueva captura comparativa del sensor original.

- `OREGON_HIGH_US = 496`
- `OREGON_LOW_US = 480`
- `OREGON_GAP_US = 8714`
- `OREGON_FRAME_REPEATS = 2`
- `OREGON_SEND_BURSTS = 1`
- `OREGON_CONTINUOUS_PERIOD_SEC = 39`

Las alternativas de gap 9290–9516 us quedan documentadas como valores medidos en capturas históricas, no como cambios pendientes.

### Verificación SDR realizada

La captura final se verificó con `rtl_433` a 433,92 MHz, 250 kS/s y ganancia fija. El clon fue observado como `id=247`, canal 1, con dos decodificaciones consecutivas por emisión y periodos de 39 s.

Para repetir la comprobación:

```bash
rtl_433 -R 12 -M time:iso -M level \
  -f 433920000 -s 250k -g 19.2 -F json -T 180s
```

Comparar con original:

- Duración total de ráfaga
- Número de pulsos por ráfaga
- Repeticiones internas: `2`
- Gap interno: `9290–9516 us`
- Medianas high/low short/long
- Periodo entre emisiones: `39 s`

Criterio de aceptación:

- `rtl_433` decodifica `ch=1 id=247`
- Dos decodificaciones consecutivas por emisión
- Delta entre emisiones auditadas: `39 s`
- Temperatura RF coincide con el endpoint HTTP dentro de `0.2 C`
- Medianas físicas dentro de ±`20 us` del original
- BAR206 deja de mostrar `--` durante una prueba continua mínima de `2 h`

## Estado de producto

El perfil está cerrado para el despliegue actual. Cualquier modificación posterior requiere una nueva captura del sensor original, compilación, OTA y verificación SDR de tres emisiones.
