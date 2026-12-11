// Copiar como secrets.h y completar. secrets.h está en .gitignore y no se sube al repositorio.
#pragma once

#define WIFI_SSID    "Wokwi-GUEST"      // en el simulador Wokwi; en hardware, la red real
#define WIFI_PASS    ""
#define API_URL      "https://API_ID.execute-api.us-east-2.amazonaws.com/prod/telemetry"

// Identidad del nodo (una por dispositivo)
#define DEVICE_ID    "AGT-ESP32-001"
#define SHIPMENT_ID  "ENV-2026-001"
#define DEVICE_TOKEN "TOKEN_DEL_DISPOSITIVO"
#define SIM_ROUTE    1                  // ruta simulada: 1 o 2
