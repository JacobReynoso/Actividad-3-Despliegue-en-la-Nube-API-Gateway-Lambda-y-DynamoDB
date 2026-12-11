# Actividad 3 Despliegue en la Nube: API Gateway, Lambda y DynamoDB

MVP de ingesta de telemetría de **AgroTrack**: nodos ESP32 (Arduino) envían temperatura, humedad y posición GPS por HTTPS a **Amazon API Gateway**, una **AWS Lambda** en Python valida cada mensaje y lo guarda en **Amazon DynamoDB**.

> Sin hardware físico: el firmware se ejecutó en el simulador **Wokwi** (ESP32 DevKit) con `SIMULATION = 1`, que genera los valores del SHT31 y del GPS. La conexión Wi-Fi, la hora NTP, el JSON y el POST HTTPS con validación del certificado son reales.

## Arquitectura

```
ESP32 (Wokwi) --HTTPS/JSON + X-Device-Token--> API Gateway (HTTP API, POST /telemetry, stage prod)
                                                    |
                                                    v
                                     Lambda agrotrack-act3-ingest (Python 3.13)
                                      | valida token, campos, rangos y envío
                                      v
                     DynamoDB: Devices (GetItem) · Shipments (GetItem) · Telemetry (PutItem)
```

## Estructura

```
firmware/agrotrack_node/   agrotrack_node.ino, config.h, root_ca.h, secrets.example.h
firmware/wokwi/            diagram.json y libraries.txt para el simulador
lambda/ingest_telemetry/   lambda_function.py
infra/deploy.sh            creación de tablas, rol IAM, Lambda y HTTP API (AWS CLI)
tests/test_api.sh          pruebas con curl
```

## Tablas de DynamoDB (us-east-2, bajo demanda)

| Tabla | Clave de partición | Clave de ordenación | Uso |
|---|---|---|---|
| `Devices` | `device_id` | — | Dispositivo, estado (`ACTIVE`) y hash SHA-256 de su token |
| `Shipments` | `shipment_id` | — | Producto, origen, destino, dispositivo asignado y estado |
| `Telemetry` | `shipment_id` | `timestamp` | Historial de mediciones por envío |

Atributos de `Telemetry`: `device_id`, `message_id`, `timestamp`, `temperature_c`, `humidity_pct`, `gps_valid`, `latitude`, `longitude`, `speed_kmh`, `received_at`.

## Mensaje JSON

```json
{
  "device_id": "AGT-ESP32-002",
  "shipment_id": "ENV-2026-002",
  "message_id": "AGT-ESP32-002-1797009995",
  "timestamp": "2026-12-11T17:26:35Z",
  "temperature_c": 24.9,
  "humidity_pct": 71.5,
  "gps_valid": true,
  "latitude": 19.22088,
  "longitude": -104.54376,
  "speed_kmh": 51.6
}
```

Mensaje real enviado por el nodo 2 desde Wokwi (respuesta `HTTP 201`).

Cuando `gps_valid` es `false` no se envían `latitude`, `longitude` ni `speed_kmh` (no se mandan coordenadas ficticias).

## Respuestas de la API

| Código | Caso |
|---|---|
| 201 | Medición guardada |
| 200 | Reintento de un mensaje ya guardado (no se duplica) |
| 400 | JSON mal formado, campos faltantes, tipos o rangos inválidos |
| 401 | Falta el encabezado `X-Device-Token` |
| 403 | Token incorrecto, dispositivo inactivo o envío no asignado al dispositivo |
| 500 | Error interno (sin exponer detalles) |

## Despliegue

En AWS CloudShell (región `us-east-2`):

```bash
bash infra/deploy.sh      # tablas, dispositivos, rol IAM, Lambda y HTTP API
bash tests/test_api.sh    # pruebas con curl
```

`deploy.sh` genera un token aleatorio por dispositivo en `~/agrotrack-act3-tokens.env` y en DynamoDB guarda solo su hash. El rol de la Lambda solo tiene `dynamodb:PutItem` sobre `Telemetry`, `dynamodb:GetItem` sobre `Devices` y `Shipments` y permisos de logs. El stage `prod` limita las solicitudes (10 por segundo, ráfaga de 20).

## Firmware (Arduino IDE 2.x o Wokwi)

1. Placa: ESP32 Dev Module (paquete de Espressif). Librerías: ArduinoJson, Adafruit SHT31 Library y TinyGPSPlus.
2. Copiar `secrets.example.h` como `secrets.h` y completar Wi-Fi, URL de la API, `DEVICE_ID`, `SHIPMENT_ID`, token y ruta simulada. `secrets.h` no se sube al repositorio.
3. `config.h`: `SIMULATION 1` para valores simulados, `0` para SHT31 (SDA 21, SCL 22) y GPS NEO-6M (RX2 16, TX2 17); envío cada 60 s.
4. El nodo valida el certificado de API Gateway con Amazon Root CA 1, sincroniza la hora por NTP (UTC, ISO 8601) y conserva hasta 20 mediciones en cola si falla el envío.

En Wokwi se usan `diagram.json` y `libraries.txt` de `firmware/wokwi/` y la red `Wokwi-GUEST`.

## Resultados

- Endpoint: `https://yjxol2002f.execute-api.us-east-2.amazonaws.com/prod/telemetry`
- Nodo `AGT-ESP32-001` (envío `ENV-2026-001`) y nodo `AGT-ESP32-002` (envío `ENV-2026-002`) ejecutados en Wokwi: cada medición recibió `HTTP 201` y quedó en `Telemetry`, ordenada por `timestamp` dentro de su envío.
- Pruebas con curl: válido 201, reintento 200 (sin duplicar), JSON mal formado 400, humedad fuera de rango 400, token incorrecto 403, sin token 401, token de otro dispositivo 403. Ninguno de los mensajes rechazados se guardó.
- En el simulador el reloj del ESP32 avanza más lento que el real, por eso `timestamp` (captura) queda uno o dos minutos antes que `received_at` (recepción en la Lambda); ambos se guardan por separado.
- Presupuesto mensual `agrotrack-presupuesto-mensual` de 5 USD en AWS Budgets, con aviso por correo al 80 % del gasto real y al 100 % del pronosticado ([captura](docs/presupuesto_aws.png)).
