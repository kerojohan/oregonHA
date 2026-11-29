# Plan deep sleep Oregon HA

## Objetivo

Reducir bloqueos entre emisiones usando deep sleep sin perder el slot Oregon de 39 s del perfil final.

## Plan

1. Medir tiempos reales por serie:
   - boot
   - init RF
   - WiFi
   - NTP
   - consulta HTTP de temperatura
   - transmisión RF completa
2. Activar `USE_DEEP_SLEEP=true`.
3. Mantener `nextTempEpoch` en RTC y alinear los envíos a `OREGON_CONTINUOUS_PERIOD_SEC = 39`.
4. Despertar antes del slot con `TEMP_PREP_SEC`; empezar con 25-30 s, no 20 s.
5. Emitir siempre:
   - si el endpoint HTTP responde, usar temperatura nueva
   - si el endpoint HTTP falla, usar última temperatura válida persistida
   - si no hay histórico, usar `OREGON_BOOT_TEMP_C`
6. Si el arranque llega tarde más de `OREGON_LATE_SEND_GRACE_SEC`, saltar al siguiente slot en vez de emitir fuera de ventana.
7. Después de emitir:
    - `nextTempEpoch += 39`
   - dormir hasta `nextTempEpoch - TEMP_PREP_SEC`
8. Añadir logs de diagnóstico:
   - `now`
   - `nextTempEpoch`
   - retraso respecto al slot
   - `sleepSec`
   - duración de cada fase
9. Validar con SDR durante 5-10 min:
    - canal `1`
    - id `247`
    - dos tramas por ráfaga y una ráfaga cada 39 s
   - SNR estable
10. Validar en BAR206:
    - no debe aparecer `--`
    - la temperatura debe mantenerse estable varios ciclos
11. Ajustar `TEMP_PREP_SEC`:
    - bajar solo cuando los tiempos reales sean estables
    - dejar margen mínimo de seguridad de 5-10 s

## Criterio de éxito

- El SDR decodifica dos tramas por emisión, con ID 247/canal 1 y periodo de 39 s.
- BAR206 no muestra `--` durante una prueba larga.
- El ESP32 se recupera solo ante fallo de WiFi, endpoint HTTP o CC1101.
