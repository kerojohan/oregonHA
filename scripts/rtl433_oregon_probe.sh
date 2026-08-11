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

tmp_json="$(mktemp)"
cleanup() {
  rm -f "$tmp_json"
}
trap cleanup EXIT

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

Comando:
  ${rtl_cmd[*]}
EOF

total=0
matches=0
last_match_time=""
best_snr=""
last_summary_epoch="$(date +%s)"

print_summary() {
  local now
  now="$(date +%s)"
  local elapsed=$((now - last_summary_epoch))
  printf '\n[SUMMARY] ultimos %+ds, decodes Oregon=%d, matches=%d' "$elapsed" "$total" "$matches"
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
  if [[ "$channel" == "$CHANNEL" && "$sensor_id" == "$DEVICE_ID" ]]; then
    prefix="MATCH"
    matches=$((matches + 1))
    last_match_time="$time_s"
    if [[ -n "$snr" ]]; then
      if [[ -z "$best_snr" ]] || awk -v a="$snr" -v b="$best_snr" 'BEGIN { exit (a > b) ? 0 : 1 }'; then
        best_snr="$snr"
      fi
    fi
  fi

  printf '[%s] t=%s ch=%s id=%s temp=%sC mic=%s level=%s noise=%s snr=%s\n' \
    "$prefix" "${time_s:-?}" "${channel:-?}" "${sensor_id:-?}" "${temp_c:-?}" "${mic:-?}" "${level:-?}" "${noise:-?}" "${snr:-?}"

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
