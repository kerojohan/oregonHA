# cc1101_beacon_test

Sketch de prueba para verificar solo el camino RF:

- `ESP32-C3 GPIO -> GDO0 del CC1101`
- `SPI -> CC1101`
- `CC1101 -> aire`

No usa WiFi, Home Assistant ni protocolo Oregon. Emite una baliza OOK muy simple:

- `200 ms ON`
- `800 ms OFF`

repetida cada segundo, para que no se confunda con el sensor original y sea muy
facil de ver en el SDR.

## Cableado esperado

- `TX_GPIO` -> `GDO0`
- `CC1101_SCK_GPIO` -> `SCK`
- `CC1101_MISO_GPIO` -> `MISO`
- `CC1101_MOSI_GPIO` -> `MOSI`
- `CC1101_CSN_GPIO` -> `CSN`
- `3V3` y `GND`

## Lo que deberias ver

Por serie:

```text
CC1101 Beacon Test
CC1101: target drate=4000 bps ...
TX beacon #1
```

Con `rtl_433 -A` deberias ver una rafaga OOK repetitiva de aproximadamente:

- `200000 us` de portadora
- `800000 us` de silencio

No debe salir como sensor Oregon valido. Solo buscamos confirmar que el modulo
transmite una rafaga estable y repetible.

## Comando util

```bash
rtl_433 -R 0 -A -f 433920000 -g 28
```
