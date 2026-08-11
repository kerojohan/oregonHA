# cc1101_spi_diag

Sketch de diagnostico SPI puro para el modulo `CC1101`.

No transmite RF. Solo hace esto:

1. Inicializa SPI
2. Resetea el `CC1101`
3. Lee varios registros
4. Escribe y relee un registro configurable
5. Imprime bytes de estado y valores por serie

Sirve para validar:

- alimentacion
- masa comun
- `CSN`
- `SCK`
- `MOSI`
- `MISO`

## Cableado esperado

- `ESP32 3V3` -> `CC1101 VCC`
- `ESP32 GND` -> `CC1101 GND`
- `ESP32 GPIO10` -> `CC1101 CSN`
- `ESP32 GPIO6` -> `CC1101 SCK`
- `ESP32 GPIO7` -> `CC1101 MOSI`
- `ESP32 GPIO5` -> `CC1101 MISO/GDO1`

`GDO0` no hace falta conectarlo para este test.

## Resultado esperado

Deberias ver algo parecido a:

```text
CC1101 SPI DIAG
reset: OK
PARTNUM: 0x00
VERSION: 0x14
MARCSTATE: 0x01
IOCFG0: 0x2E
```

`VERSION` puede variar segun modulo/lote, pero no deberia salir todo `0x00` ni todo `0xFF`.

Este diagnostico usa SPI lento (`100 kHz`) para descartar problemas de timing.
