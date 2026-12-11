/*
  AgroTrack - Nodo ESP32 (Arduino)
  Lee temperatura/humedad (SHT31) y posición (GPS NEO-6M), arma un JSON
  y lo envía por HTTPS a API Gateway (POST /telemetry) cada SEND_INTERVAL_MS.

  SIMULATION = 1 genera los valores de los sensores (sin hardware físico).
  SIMULATION = 0 usa el SHT31 (I2C 21/22) y el GPS (UART2 16/17).
*/
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <time.h>

#include "config.h"
#include "secrets.h"   // WIFI_SSID, WIFI_PASS, API_URL, DEVICE_ID, SHIPMENT_ID, DEVICE_TOKEN, SIM_ROUTE
#include "root_ca.h"

#if !SIMULATION
  #include <Wire.h>
  #include <Adafruit_SHT31.h>
  #include <TinyGPSPlus.h>
  Adafruit_SHT31 sht31;
  TinyGPSPlus gps;
  HardwareSerial GPSSerial(2);
#endif

// ---------- Lectura de sensores ----------
struct Reading {
  float temperatureC;
  float humidityPct;
  bool gpsValid;
  double latitude;
  double longitude;
  float speedKmh;
};

#if SIMULATION
struct Waypoint { double lat; double lon; };
// Rutas de prueba (coordenadas aproximadas de localidades reales).
const Waypoint ROUTE_1[] = {{19.4836, -104.6432}, {19.6067, -104.4339}, {19.7717, -104.3658}};  // La Huerta -> Casimiro Castillo -> Autlán
const Waypoint ROUTE_2[] = {{19.2366, -104.5672}, {19.1580, -104.4500}, {19.0522, -104.3158}};  // Cihuatlán -> ruta costera -> Manzanillo
const int ROUTE_POINTS = 3;
const int STEPS_PER_LEG = 10;

float simTemp = (SIM_ROUTE == 1) ? 26.0 : 24.5;
float simHum  = (SIM_ROUTE == 1) ? 62.0 : 70.0;
int simStep = 0;

float drift(float value, float maxStep, float low, float high) {
  value += random(-100, 101) / 100.0 * maxStep;
  return constrain(value, low, high);
}

Reading readSensors() {
  Reading r;
  simTemp = drift(simTemp, 0.4, 18.0, 34.0);
  simHum  = drift(simHum, 1.0, 45.0, 90.0);
  r.temperatureC = simTemp;
  r.humidityPct = simHum;

  // La primera lectura simula que el GPS todavía no tiene fix.
  if (simStep == 0) {
    r.gpsValid = false;
  } else {
    const Waypoint* route = (SIM_ROUTE == 1) ? ROUTE_1 : ROUTE_2;
    int totalSteps = (ROUTE_POINTS - 1) * STEPS_PER_LEG;
    int s = (simStep - 1) % (totalSteps + 1);
    int leg = min(s / STEPS_PER_LEG, ROUTE_POINTS - 2);
    float t = (s - leg * STEPS_PER_LEG) / (float)STEPS_PER_LEG;
    r.gpsValid = true;
    r.latitude  = route[leg].lat + (route[leg + 1].lat - route[leg].lat) * t;
    r.longitude = route[leg].lon + (route[leg + 1].lon - route[leg].lon) * t;
    r.speedKmh  = 40.0 + random(0, 3000) / 100.0;
  }
  simStep++;
  return r;
}
#else
Reading readSensors() {
  Reading r;
  r.temperatureC = sht31.readTemperature();
  r.humidityPct = sht31.readHumidity();
  r.gpsValid = gps.location.isValid() && gps.location.age() < 5000;
  if (r.gpsValid) {
    r.latitude = gps.location.lat();
    r.longitude = gps.location.lng();
    r.speedKmh = gps.speed.isValid() ? gps.speed.kmph() : 0;
  }
  return r;
}
#endif

// ---------- Wi-Fi y hora ----------
void connectWiFi() {
  if (WiFi.status() == WL_CONNECTED) return;
  Serial.printf("[WiFi] Conectando a %s", WIFI_SSID);
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 20000) {
    delay(250);
    Serial.print(".");
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.printf("\n[WiFi] Conectado, IP: %s\n", WiFi.localIP().toString().c_str());
  } else {
    Serial.println("\n[WiFi] Sin conexión, se reintentará");
  }
}

bool syncTime() {
  configTime(0, 0, "pool.ntp.org", "time.nist.gov");
  struct tm t;
  for (int i = 0; i < 20; i++) {
    if (getLocalTime(&t, 500) && t.tm_year > (2024 - 1900)) {
      Serial.println("[NTP] Hora sincronizada (UTC)");
      return true;
    }
  }
  Serial.println("[NTP] No se pudo sincronizar la hora");
  return false;
}

String isoTimestamp(time_t now) {
  char buf[25];
  strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", gmtime(&now));
  return String(buf);
}

// ---------- Cola local de mensajes pendientes ----------
String pending[QUEUE_SIZE];
int pendingCount = 0;

void enqueue(const String& json) {
  if (pendingCount == QUEUE_SIZE) {           // cola llena: se descarta el más antiguo
    for (int i = 1; i < QUEUE_SIZE; i++) pending[i - 1] = pending[i];
    pendingCount--;
    Serial.println("[Cola] Llena, se descartó la medición más antigua");
  }
  pending[pendingCount++] = json;
}

// ---------- Envío HTTPS ----------
int postTelemetry(const String& json) {
  WiFiClientSecure client;
  client.setCACert(AMAZON_ROOT_CA1);          // valida el certificado del servidor
  HTTPClient http;
  if (!http.begin(client, API_URL)) return -1;
  http.addHeader("Content-Type", "application/json");
  http.addHeader("X-Device-Token", DEVICE_TOKEN);
  http.setTimeout(10000);
  int code = http.POST(json);
  String resp = http.getString();
  Serial.printf("[HTTP] %d %s\n", code, resp.c_str());
  http.end();
  return code;
}

void flushQueue() {
  while (pendingCount > 0 && WiFi.status() == WL_CONNECTED) {
    int code = postTelemetry(pending[0]);
    // 201 = guardado, 200 = duplicado ya guardado, 4xx = rechazado (no se reintenta)
    if (code == 201 || code == 200 || (code >= 400 && code < 500)) {
      for (int i = 1; i < pendingCount; i++) pending[i - 1] = pending[i];
      pendingCount--;
    } else {
      Serial.printf("[Cola] Envío fallido, pendientes: %d\n", pendingCount);
      break;
    }
  }
}

String buildMessage(const Reading& r, time_t now) {
  JsonDocument doc;
  doc["device_id"] = DEVICE_ID;
  doc["shipment_id"] = SHIPMENT_ID;
  doc["message_id"] = String(DEVICE_ID) + "-" + String((unsigned long)now);
  doc["timestamp"] = isoTimestamp(now);
  doc["temperature_c"] = serialized(String(r.temperatureC, 1));
  doc["humidity_pct"] = serialized(String(r.humidityPct, 1));
  doc["gps_valid"] = r.gpsValid;
  if (r.gpsValid) {                            // sin fix no se envían coordenadas
    doc["latitude"] = serialized(String(r.latitude, 5));
    doc["longitude"] = serialized(String(r.longitude, 5));
    doc["speed_kmh"] = serialized(String(r.speedKmh, 1));
  }
  String out;
  serializeJson(doc, out);
  return out;
}

// ---------- Programa principal ----------
unsigned long lastSend = 0;
bool firstCycle = true;

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.printf("\nAgroTrack nodo %s | envío %s | modo %s\n",
                DEVICE_ID, SHIPMENT_ID, SIMULATION ? "SIMULACION" : "SENSORES");
#if SIMULATION
  randomSeed(esp_random());
#else
  Wire.begin(21, 22);
  if (!sht31.begin(0x44)) Serial.println("[SHT31] No responde en 0x44");
  GPSSerial.begin(9600, SERIAL_8N1, 16, 17);
#endif
  connectWiFi();
  syncTime();
}

void loop() {
#if !SIMULATION
  while (GPSSerial.available()) gps.encode(GPSSerial.read());   // lectura continua del GPS
#endif
  if (firstCycle || millis() - lastSend >= SEND_INTERVAL_MS) {
    firstCycle = false;
    lastSend = millis();
    connectWiFi();
    time_t now = time(nullptr);
    if (now < 1700000000) {                     // sin hora confiable no se envía
      syncTime();
      return;
    }
    Reading r = readSensors();
    String json = buildMessage(r, now);
    Serial.printf("[Medicion] %s\n", json.c_str());
    enqueue(json);
    flushQueue();
  }
}
