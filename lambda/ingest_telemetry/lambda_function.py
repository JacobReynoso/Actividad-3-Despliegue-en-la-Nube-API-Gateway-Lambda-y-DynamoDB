"""AgroTrack - Lambda de ingesta de telemetría (POST /telemetry).

Valida el token del dispositivo, el cuerpo JSON y la relación dispositivo-envío,
y guarda la medición en la tabla Telemetry de DynamoDB.
"""
import hashlib
import hmac
import json
import os
import re
from datetime import datetime, timezone
from decimal import Decimal

import boto3
from botocore.exceptions import ClientError

dynamodb = boto3.resource("dynamodb")
DEVICES = dynamodb.Table(os.environ["DEVICES_TABLE"])
SHIPMENTS = dynamodb.Table(os.environ["SHIPMENTS_TABLE"])
TELEMETRY = dynamodb.Table(os.environ["TELEMETRY_TABLE"])

MAX_BODY_BYTES = 2048
ISO_UTC = re.compile(r"^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}Z$")
ID_RE = re.compile(r"^[A-Za-z0-9-]{3,40}$")

# campo: (tipo, mínimo, máximo)
NUMERIC_RANGES = {
    "temperature_c": (-40, 125),
    "humidity_pct": (0, 100),
    "latitude": (-90, 90),
    "longitude": (-180, 180),
    "speed_kmh": (0, 300),
}


def response(status, body):
    return {
        "statusCode": status,
        "headers": {"Content-Type": "application/json"},
        "body": json.dumps(body),
    }


def is_number(value):
    return isinstance(value, (int, float)) and not isinstance(value, bool)


def validate_payload(p):
    """Devuelve una lista de errores; vacía si el mensaje es válido."""
    errors = []
    if not isinstance(p, dict):
        return ["el cuerpo debe ser un objeto JSON"]

    for field in ("device_id", "shipment_id", "message_id"):
        if not isinstance(p.get(field), str) or not ID_RE.match(p[field]):
            errors.append(f"{field} ausente o con formato inválido")

    ts = p.get("timestamp")
    if not isinstance(ts, str) or not ISO_UTC.match(ts):
        errors.append("timestamp debe ser ISO 8601 en UTC (AAAA-MM-DDTHH:MM:SSZ)")
    else:
        try:
            datetime.strptime(ts, "%Y-%m-%dT%H:%M:%SZ")
        except ValueError:
            errors.append("timestamp no es una fecha válida")

    for field in ("temperature_c", "humidity_pct"):
        if not is_number(p.get(field)):
            errors.append(f"{field} es obligatorio y numérico")

    if not isinstance(p.get("gps_valid"), bool):
        errors.append("gps_valid es obligatorio y booleano")
    elif p["gps_valid"]:
        for field in ("latitude", "longitude", "speed_kmh"):
            if not is_number(p.get(field)):
                errors.append(f"{field} es obligatorio cuando gps_valid es true")
    else:
        for field in ("latitude", "longitude", "speed_kmh"):
            if field in p:
                errors.append(f"{field} no debe enviarse cuando gps_valid es false")

    for field, (low, high) in NUMERIC_RANGES.items():
        value = p.get(field)
        if is_number(value) and not (low <= value <= high):
            errors.append(f"{field} fuera de rango [{low}, {high}]")

    allowed = {"device_id", "shipment_id", "message_id", "timestamp", "gps_valid"} | set(NUMERIC_RANGES)
    extra = set(p) - allowed
    if extra:
        errors.append("campos no permitidos: " + ", ".join(sorted(extra)))
    return errors


def lambda_handler(event, context):
    method = event.get("requestContext", {}).get("http", {}).get("method", "")
    if method != "POST":
        return response(405, {"accepted": False, "error": "método no permitido"})

    headers = {k.lower(): v for k, v in (event.get("headers") or {}).items()}
    token = headers.get("x-device-token")
    if not token:
        return response(401, {"accepted": False, "error": "falta el encabezado X-Device-Token"})

    body = event.get("body") or ""
    if event.get("isBase64Encoded"):
        return response(400, {"accepted": False, "error": "cuerpo en formato no soportado"})
    if len(body.encode("utf-8")) > MAX_BODY_BYTES:
        return response(400, {"accepted": False, "error": "cuerpo demasiado grande"})

    try:
        payload = json.loads(body, parse_float=float)
    except json.JSONDecodeError:
        return response(400, {"accepted": False, "error": "JSON mal formado"})

    errors = validate_payload(payload)
    if errors:
        return response(400, {"accepted": False, "errors": errors})

    try:
        device = DEVICES.get_item(Key={"device_id": payload["device_id"]}).get("Item")
        token_hash = hashlib.sha256(token.encode("utf-8")).hexdigest()
        if not device or device.get("status") != "ACTIVE" or not hmac.compare_digest(
            token_hash, device.get("token_sha256", "")
        ):
            return response(403, {"accepted": False, "error": "dispositivo o token no autorizado"})

        shipment = SHIPMENTS.get_item(Key={"shipment_id": payload["shipment_id"]}).get("Item")
        if not shipment or shipment.get("device_id") != payload["device_id"]:
            return response(403, {"accepted": False, "error": "el envío no está asignado a este dispositivo"})

        item = json.loads(json.dumps(payload), parse_float=Decimal)
        item["received_at"] = datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
        try:
            TELEMETRY.put_item(
                Item=item,
                ConditionExpression="attribute_not_exists(shipment_id) AND attribute_not_exists(#ts)",
                ExpressionAttributeNames={"#ts": "timestamp"},
            )
        except ClientError as exc:
            if exc.response["Error"]["Code"] == "ConditionalCheckFailedException":
                # Reintento del mismo mensaje: no se duplica el registro.
                return response(200, {"accepted": True, "duplicate": True, "message_id": payload["message_id"]})
            raise
    except ClientError as exc:
        print(json.dumps({"level": "ERROR", "error": exc.response["Error"]["Code"],
                          "device_id": payload.get("device_id")}))
        return response(500, {"accepted": False, "error": "error interno"})

    print(json.dumps({"level": "INFO", "stored": True, "device_id": payload["device_id"],
                      "shipment_id": payload["shipment_id"], "timestamp": payload["timestamp"]}))
    return response(201, {"accepted": True, "message_id": payload["message_id"],
                          "received_at": item["received_at"]})
