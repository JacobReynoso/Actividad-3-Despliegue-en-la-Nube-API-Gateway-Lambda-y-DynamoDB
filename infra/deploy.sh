#!/usr/bin/env bash
# AgroTrack Actividad 3 - Infraestructura de ingesta (us-east-2)
# DynamoDB (Devices, Shipments, Telemetry) + Lambda (Python) + HTTP API (POST /telemetry, stage prod)
set -euo pipefail
export AWS_DEFAULT_REGION=us-east-2
ACCOUNT=$(aws sts get-caller-identity --query Account --output text)
DIR=$(cd "$(dirname "$0")/.." && pwd)
FN=agrotrack-act3-ingest
ROLE=agrotrack-act3-ingest-role
API_NAME=agrotrack-act3-api

echo "== 1. Tablas DynamoDB"
aws dynamodb create-table --table-name Devices --billing-mode PAY_PER_REQUEST \
  --attribute-definitions AttributeName=device_id,AttributeType=S \
  --key-schema AttributeName=device_id,KeyType=HASH >/dev/null
aws dynamodb create-table --table-name Shipments --billing-mode PAY_PER_REQUEST \
  --attribute-definitions AttributeName=shipment_id,AttributeType=S \
  --key-schema AttributeName=shipment_id,KeyType=HASH >/dev/null
aws dynamodb create-table --table-name Telemetry --billing-mode PAY_PER_REQUEST \
  --attribute-definitions AttributeName=shipment_id,AttributeType=S AttributeName=timestamp,AttributeType=S \
  --key-schema AttributeName=shipment_id,KeyType=HASH AttributeName=timestamp,KeyType=RANGE >/dev/null
for t in Devices Shipments Telemetry; do aws dynamodb wait table-exists --table-name $t; done

echo "== 2. Dispositivos (token por dispositivo, solo se guarda su hash) y envíos"
TOKENS=$HOME/agrotrack-act3-tokens.env
if [ ! -f "$TOKENS" ]; then
  umask 077
  echo "TOKEN_001=$(openssl rand -hex 24)" >  "$TOKENS"
  echo "TOKEN_002=$(openssl rand -hex 24)" >> "$TOKENS"
fi
source "$TOKENS"
NOW=$(date -u +%Y-%m-%dT%H:%M:%SZ)
put_device () {
  local hash; hash=$(printf '%s' "$2" | sha256sum | cut -d' ' -f1)
  aws dynamodb put-item --table-name Devices --item "{\"device_id\":{\"S\":\"$1\"},\"status\":{\"S\":\"ACTIVE\"},\"token_sha256\":{\"S\":\"$hash\"},\"shipment_id\":{\"S\":\"$3\"},\"created_at\":{\"S\":\"$NOW\"}}"
}
put_device AGT-ESP32-001 "$TOKEN_001" ENV-2026-001
put_device AGT-ESP32-002 "$TOKEN_002" ENV-2026-002
aws dynamodb put-item --table-name Shipments --item "{\"shipment_id\":{\"S\":\"ENV-2026-001\"},\"device_id\":{\"S\":\"AGT-ESP32-001\"},\"product\":{\"S\":\"Mango Ataulfo\"},\"origin\":{\"S\":\"La Huerta, Jal.\"},\"destination\":{\"S\":\"Autlán, Jal.\"},\"status\":{\"S\":\"EN_TRANSITO\"}}"
aws dynamodb put-item --table-name Shipments --item "{\"shipment_id\":{\"S\":\"ENV-2026-002\"},\"device_id\":{\"S\":\"AGT-ESP32-002\"},\"product\":{\"S\":\"Limón persa\"},\"origin\":{\"S\":\"Cihuatlán, Jal.\"},\"destination\":{\"S\":\"Manzanillo, Col.\"},\"status\":{\"S\":\"EN_TRANSITO\"}}"

echo "== 3. Rol IAM con privilegio mínimo"
aws iam create-role --role-name $ROLE --assume-role-policy-document \
  '{"Version":"2012-10-17","Statement":[{"Effect":"Allow","Principal":{"Service":"lambda.amazonaws.com"},"Action":"sts:AssumeRole"}]}' >/dev/null
cat > /tmp/policy.json <<EOF
{"Version":"2012-10-17","Statement":[
 {"Sid":"EscribirTelemetria","Effect":"Allow","Action":"dynamodb:PutItem",
  "Resource":"arn:aws:dynamodb:us-east-2:$ACCOUNT:table/Telemetry"},
 {"Sid":"LeerDispositivosYEnvios","Effect":"Allow","Action":"dynamodb:GetItem",
  "Resource":["arn:aws:dynamodb:us-east-2:$ACCOUNT:table/Devices","arn:aws:dynamodb:us-east-2:$ACCOUNT:table/Shipments"]},
 {"Sid":"Logs","Effect":"Allow","Action":["logs:CreateLogGroup","logs:CreateLogStream","logs:PutLogEvents"],
  "Resource":"arn:aws:logs:us-east-2:$ACCOUNT:log-group:/aws/lambda/$FN:*"}]}
EOF
aws iam put-role-policy --role-name $ROLE --policy-name agrotrack-act3-ingest-policy --policy-document file:///tmp/policy.json
sleep 15

echo "== 4. Lambda de ingesta"
(cd "$DIR/lambda/ingest_telemetry" && zip -q /tmp/ingest.zip lambda_function.py)
aws lambda create-function --function-name $FN --runtime python3.13 --handler lambda_function.lambda_handler \
  --role arn:aws:iam::$ACCOUNT:role/$ROLE --zip-file fileb:///tmp/ingest.zip --timeout 10 --memory-size 128 \
  --environment "Variables={DEVICES_TABLE=Devices,SHIPMENTS_TABLE=Shipments,TELEMETRY_TABLE=Telemetry}" >/dev/null
aws lambda wait function-active-v2 --function-name $FN

echo "== 5. HTTP API: POST /telemetry, stage prod"
API_ID=$(aws apigatewayv2 create-api --name $API_NAME --protocol-type HTTP --query ApiId --output text)
INT_ID=$(aws apigatewayv2 create-integration --api-id $API_ID --integration-type AWS_PROXY \
  --integration-uri arn:aws:lambda:us-east-2:$ACCOUNT:function:$FN --payload-format-version 2.0 --query IntegrationId --output text)
aws apigatewayv2 create-route --api-id $API_ID --route-key "POST /telemetry" --target integrations/$INT_ID >/dev/null
aws apigatewayv2 create-stage --api-id $API_ID --stage-name prod --auto-deploy \
  --default-route-settings ThrottlingBurstLimit=20,ThrottlingRateLimit=10 >/dev/null
aws lambda add-permission --function-name $FN --statement-id apigw-post-telemetry --action lambda:InvokeFunction \
  --principal apigateway.amazonaws.com --source-arn "arn:aws:execute-api:us-east-2:$ACCOUNT:$API_ID/*/POST/telemetry" >/dev/null

echo "API_URL=https://$API_ID.execute-api.us-east-2.amazonaws.com/prod/telemetry" | tee $HOME/agrotrack-act3-api.env
