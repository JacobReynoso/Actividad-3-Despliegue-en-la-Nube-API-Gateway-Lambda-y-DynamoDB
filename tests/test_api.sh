#!/usr/bin/env bash
# Pruebas de la API con curl: válida, duplicada, mal formada, token incorrecto y sin token.
source $HOME/agrotrack-act3-api.env
source $HOME/agrotrack-act3-tokens.env
TS=$(date -u +%Y-%m-%dT%H:%M:%SZ)
MSG="{\"device_id\":\"AGT-ESP32-001\",\"shipment_id\":\"ENV-2026-001\",\"message_id\":\"AGT-ESP32-001-curl-1\",\"timestamp\":\"$TS\",\"temperature_c\":28.5,\"humidity_pct\":65.4,\"gps_valid\":true,\"latitude\":19.4836,\"longitude\":-104.6432,\"speed_kmh\":45.2}"

post () { curl -s -o /dev/stdout -w "  -> HTTP %{http_code}\n" -X POST "$API_URL" -H "Content-Type: application/json" "$@"; }

echo "1) Mensaje válido";            post -H "X-Device-Token: $TOKEN_001" -d "$MSG"
echo "2) Mismo mensaje (reintento)"; post -H "X-Device-Token: $TOKEN_001" -d "$MSG"
echo "3) JSON mal formado";          post -H "X-Device-Token: $TOKEN_001" -d '{"device_id":"AGT-ESP32-001",'
echo "4) Humedad fuera de rango";    post -H "X-Device-Token: $TOKEN_001" -d "${MSG/65.4/150}"
echo "5) Token incorrecto";          post -H "X-Device-Token: token-falso" -d "$MSG"
echo "6) Sin token";                 post -d "$MSG"
echo "7) Token de otro dispositivo"; post -H "X-Device-Token: $TOKEN_002" -d "$MSG"
