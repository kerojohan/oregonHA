#!/usr/bin/env bash

set -euo pipefail

CHANNEL=1
DEVICE_ID=144
FREQ=433920000
GAIN="auto"
PPM=0
DURATION=""
DEVICE_INDEX=""
SUMMARY_EVERY=30
EXPECTED_PERIOD=43
LATE_GRACE=8
DUPLICATE_WITHIN=15
TEMP_GRACE_C="0.2"
HA_URL=""
HA_TOKEN=""
HA_ENTITY=""
LOG_FILE=""
ANALYZE=0

usage() {
  cat <<'EOF'
Uso:
  scripts/rtl433_oregon_probe.sh [opciones]

Busca tramas Oregon en rtl_433 y resalta las que coinciden con nuestro emisor.

Opciones:
  -c, --channel N         Canal esperado Oregon (por defecto: 1)
  -i, --id N              Device/house id esperado (por defecto: 144)
  -f, --freq HZ           Frecuencia SDR (por defecto: 433920000)
  -g, --gain VAL          Ganancia rtl_433 (por defecto: auto)
  -p, --ppm N             Correccion PPM (por defecto: 0)
  -d, --device IDX        Indice/dispositivo rtl_433
  -T, --time SPEC         Duracion rtl_433, por ejemplo 90s o 5m
  -s, --summary SEC       Resumen cada N segundos (por defecto: 30)
  --period SEC            Periodo esperado entre matches (por defecto: 43)
  --late-grace SEC        Margen para descuadre de tiempo (por defecto: 8)
  --duplicate-within SEC  Ignora rafagas duplicadas para auditoria (por defecto: 15)
  --temp-grace C          Margen temperatura RF vs HA (por defecto: 0.2)
  --ha-url URL            URL Home Assistant
  --ha-token TOKEN        Token Home Assistant
  --ha-entity ENTITY      Entidad temperatura Home Assistant
  -o, --output FILE       Guarda tambien el log en un fichero
  -A, --analyze           Activa analisis Oregon bruto (-A -N) ademas del decode
  -h, --help              Muestra esta ayuda

Ejemplos:
  scripts/rtl433_oregon_probe.sh
  scripts/rtl433_oregon_probe.sh -c 1 -i 144 -g 28 -T 2m
  scripts/rtl433_oregon_probe.sh -A -g 35
EOF
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    -c|--channel)
      CHANNEL="$2"
      shift 2
      ;;
    -i|--id)
      DEVICE_ID="$2"
      shift 2
      ;;
    -f|--freq)
      FREQ="$2"
      shift 2
      ;;
    -g|--gain)
      GAIN="$2"
      shift 2
      ;;
    -p|--ppm)
      PPM="$2"
      shift 2
      ;;
    -d|--device)
      DEVICE_INDEX="$2"
      shift 2
      ;;
    -T|--time)
      DURATION="$2"
      shift 2
      ;;
    -s|--summary)
      SUMMARY_EVERY="$2"
      shift 2
      ;;
    --period)
      EXPECTED_PERIOD="$2"
      shift 2
      ;;
    --late-grace)
      LATE_GRACE="$2"
      shift 2
      ;;
    --duplicate-within)
      DUPLICATE_WITHIN="$2"
      shift 2
      ;;
    --temp-grace)
      TEMP_GRACE_C="$2"
      shift 2
      ;;
    --ha-url)
      HA_URL="$2"
      shift 2
      ;;
    --ha-token)
      HA_TOKEN="$2"
      shift 2
      ;;
    --ha-entity)
      HA_ENTITY="$2"
      shift 2
      ;;
    -o|--output)
      LOG_FILE="$2"
      shift 2
      ;;
    -A|--analyze)
      ANALYZE=1
      shift
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    *)
      echo "Argumento no reconocido: $1" >&2
      usage >&2
      exit 2
      ;;
  esac
done

if ! command -v rtl_433 >/dev/null 2>&1; then
  echo "No encuentro rtl_433 en PATH" >&2
  exit 1
fi

if ! command -v jq >/dev/null 2>&1; then
  echo "No encuentro jq en PATH" >&2
  exit 1
fi

if [[ -z "$HA_URL" && -f "config.h" ]]; then
  HA_URL="$(grep -E '^const char\* HA_URL = ' config.h | sed -E 's/.*"([^"]+)".*/\1/' || true)"
fi
if [[ -z "$HA_ENTITY" && -f "config.h" ]]; then
  HA_ENTITY="$(grep -E '^const char\* HA_TEMP_ENTITY_ID = ' config.h | sed -E 's/.*"([^"]+)".*/\1/' || true)"
fi
if [[ -z "$HA_TOKEN" && -f "secrets.h" ]]; then
  HA_TOKEN="$(grep -E '^#define SECRET_HA_TOKEN ' secrets.h | sed -E 's/.*"([^"]*)".*/\1/' || true)"
fi

tmp_json="$(mktemp)"
tmp_log="$(mktemp)"
cleanup() {
  rm -f "$tmp_json" "$tmp_log"
}
trap cleanup EXIT

log_line() {
  printf '%s\n' "$*" | tee -a "$tmp_log"
}

fetch_ha_temp() {
  if [[ -z "$HA_URL" || -z "$HA_TOKEN" || -z "$HA_ENTITY" ]]; then
    printf ''
    return 0
  fi
  curl -fsS -H "Authorization: Bearer $HA_TOKEN" -H "Content-Type: application/json" "$HA_URL/api/states/$HA_ENTITY" 2>/dev/null \
    | jq -r '.state // empty' 2>/dev/null || true
}

if [[ -n "$LOG_FILE" ]]; then
  : > "$LOG_FILE"
  exec > >(tee -a "$LOG_FILE") 2>&1
fi

rtl_cmd=(rtl_433 -R 12 -M time:iso -M level -M noise -F json)
rtl_cmd+=(-f "$FREQ" -g "$GAIN" -p "$PPM")

if [[ -n "$DEVICE_INDEX" ]]; then
  rtl_cmd+=(-d "$DEVICE_INDEX")
fi

if [[ -n "$DURATION" ]]; then
  rtl_cmd+=(-T "$DURATION")
fi

if [[ "$ANALYZE" -eq 1 ]]; then
  rtl_cmd+=(-A -N)
fi

cat <<EOF
Capturando Oregon con rtl_433
  Canal esperado : $CHANNEL
  Device ID      : $DEVICE_ID
  Frecuencia     : $FREQ Hz
  Ganancia       : $GAIN
  PPM            : $PPM
  Analisis bruto : $ANALYZE
  Resumen cada   : $SUMMARY_EVERY s
  Periodo esperado: $EXPECTED_PERIOD s
  Margen tiempo  : $LATE_GRACE s
  Margen temp HA : $TEMP_GRACE_C C
  HA entity      : ${HA_ENTITY:-no configurada}
  Log fichero    : ${LOG_FILE:-no}

Comando:
  ${rtl_cmd[*]}
EOF

total=0
matches=0
missing=0
time_bad=0
temp_bad=0
last_match_time=""
last_match_epoch=""
best_snr=""
last_summary_epoch="$(date +%s)"

print_summary() {
  local now
  now="$(date +%s)"
  local elapsed=$((now - last_summary_epoch))
  printf '\n[SUMMARY] ultimos %+ds, decodes Oregon=%d, matches=%d, perdidos=%d, descuadres=%d, temp_bad=%d' "$elapsed" "$total" "$matches" "$missing" "$time_bad" "$temp_bad"
  if [[ -n "$best_snr" ]]; then
    printf ', mejor_snr=%s dB' "$best_snr"
  fi
  if [[ -n "$last_match_time" ]]; then
    printf ', ultimo_match=%s' "$last_match_time"
  fi
  printf '\n\n'
  last_summary_epoch="$now"
}

set +e
stdbuf -oL -eL "${rtl_cmd[@]}" 2>&1 | tee "$tmp_json" | while IFS= read -r line; do
  if [[ "$line" != \{* ]]; then
    if [[ "$ANALYZE" -eq 1 && ( "$line" == *"Oregon"* || "$line" == *"pulse"* || "$line" == *"bitbuffer"* ) ]]; then
      printf '[ANALYZE] %s\n' "$line"
    fi
    continue
  fi

  model="$(jq -r '.model // empty' <<<"$line")"
  if [[ "$model" != *"Oregon"* ]]; then
    continue
  fi

  total=$((total + 1))

  channel="$(jq -r '.channel // empty' <<<"$line")"
  sensor_id="$(jq -r '.id // empty' <<<"$line")"
  temp_c="$(jq -r '.temperature_C // .temperature_C? // .temperature // empty' <<<"$line")"
  mic="$(jq -r '.mic // empty' <<<"$line")"
  time_s="$(jq -r '.time // empty' <<<"$line")"
  level="$(jq -r '.level // empty' <<<"$line")"
  noise="$(jq -r '.noise // empty' <<<"$line")"
  snr="$(jq -r '.snr // empty' <<<"$line")"

  if [[ -z "$snr" && -n "$level" && -n "$noise" ]]; then
    snr="$(awk -v a="$level" -v b="$noise" 'BEGIN { printf "%.1f", a - b }')"
  fi

  prefix="OTHER"
  audit=""
  ha_temp=""
  delta_s=""
  temp_delta=""
  event_epoch="$(date -d "$time_s" +%s 2>/dev/null || date +%s)"
  if [[ "$channel" == "$CHANNEL" && "$sensor_id" == "$DEVICE_ID" ]]; then
    last_match_time="$time_s"
    if [[ -n "$last_match_epoch" ]]; then
      delta_s=$((event_epoch - last_match_epoch))
      if (( delta_s > DUPLICATE_WITHIN )); then
        expected_slots=$(((delta_s + EXPECTED_PERIOD / 2) / EXPECTED_PERIOD))
        if (( expected_slots < 1 )); then expected_slots=1; fi
        expected_delta=$((expected_slots * EXPECTED_PERIOD))
        diff=$((delta_s - expected_delta))
        if (( diff < 0 )); then diff=$((-diff)); fi
        if (( expected_slots > 1 )); then
          lost=$((expected_slots - 1))
          missing=$((missing + lost))
          audit="${audit} lost=${lost}"
        fi
        if (( diff > LATE_GRACE )); then
          time_bad=$((time_bad + 1))
          audit="${audit} time_bad delta=${delta_s}s expected=${expected_delta}s"
        else
          audit="${audit} delta=${delta_s}s"
        fi
      else
        prefix="DUP"
        audit="${audit} duplicate_delta=${delta_s}s"
      fi
    fi
    if [[ "$prefix" != "DUP" ]]; then
      prefix="MATCH"
      matches=$((matches + 1))
      last_match_epoch="$event_epoch"
    fi
    ha_temp="$(fetch_ha_temp)"
    if [[ -n "$ha_temp" && -n "$temp_c" ]]; then
      temp_delta="$(awk -v a="$temp_c" -v b="$ha_temp" 'BEGIN { d=a-b; if (d < 0) d=-d; printf "%.2f", d }')"
      if ! awk -v d="$temp_delta" -v g="$TEMP_GRACE_C" 'BEGIN { exit (d <= g) ? 0 : 1 }'; then
        temp_bad=$((temp_bad + 1))
        audit="${audit} temp_bad ha=${ha_temp}C diff=${temp_delta}C"
      else
        audit="${audit} ha=${ha_temp}C diff=${temp_delta}C"
      fi
    fi
    if [[ -n "$snr" ]]; then
      if [[ -z "$best_snr" ]] || awk -v a="$snr" -v b="$best_snr" 'BEGIN { exit (a > b) ? 0 : 1 }'; then
        best_snr="$snr"
      fi
    fi
  fi

  printf '[%s] t=%s ch=%s id=%s temp=%sC mic=%s level=%s noise=%s snr=%s%s\n' \
    "$prefix" "${time_s:-?}" "${channel:-?}" "${sensor_id:-?}" "${temp_c:-?}" "${mic:-?}" "${level:-?}" "${noise:-?}" "${snr:-?}" "$audit"

  now_epoch="$(date +%s)"
  if (( now_epoch - last_summary_epoch >= SUMMARY_EVERY )); then
    print_summary
  fi
done
rtl_status=${PIPESTATUS[0]}
set -e

print_summary

if [[ "$matches" -eq 0 ]]; then
  echo "Sin matches validos para channel=$CHANNEL id=$DEVICE_ID"
  echo "Si ves [OTHER], estas decodificando Oregon pero no nuestro emisor."
  echo "Si no ves nada, sube ganancia, revisa frecuencia/ppm o usa -A para analisis bruto."
fi

exit "$rtl_status"
