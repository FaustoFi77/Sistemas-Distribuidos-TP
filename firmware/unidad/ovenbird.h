#ifndef OVENBIRD_H
#define OVENBIRD_H

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <time.h>
#include <sys/time.h>
#include <string.h>
#include "ble_profile.h"

// ============================================================================
// CONFIGURACIÓN BASE DE OVENBIRD CLOUD (SIN CREDENCIALES HARDCODEADAS)
// Emparejar en ejecución por Monitor Serie con: PAIR:<CODIGO> o TOKEN:<TOKEN>
// ============================================================================
static const char* OB_BASE_URL     = "https://iotplatform.ovenbirdconsulting.com.ar";
static const char* OB_DEVICE_UID   = "g3-wokwi";          // Prefijo base del UID
static const char* OB_DEVICE_NAME  = "Unidad Wokwi G3";   // Nombre base en Ovenbird
static const char* FW_VERSION      = "1.0.0-g3";

// Wi-Fi virtual de Wokwi (no cambiar)
static const char* WIFI_SSID = "Wokwi-GUEST";
static const char* WIFI_PASS = "";

// ============================================================================
// ESTRUCTURA COMPATIBLE CON Unidad.ino
// ============================================================================
struct ReporteOvenbird {
  bool        tieneUbicacion;
  double      lat;
  double      lon;
  uint8_t     batteryPct;
  int         linkRssiDbm;
  float       linkSnrDb;
  bool        collarOnline;
  float       hdop      = -1.0f;
  uint8_t     fix       = 3;
  uint32_t    ts        = 0;
  uint16_t    fixAgeS   = 0;
  const char* fwVersion = nullptr;
};

static char     obTokenActivo[256] = { 0 };
static uint32_t obSeqNube          = 0;
static bool     obWifiListo        = false;
static char     obUidActivo[64]    = { 0 };

// Helper usado por Unidad.ino para el atajo manual BLE:...
inline bool bleParsearCommand(const uint8_t* raw, size_t len, ob_command_t& out) {
  if (raw == nullptr || len != sizeof(ob_command_t)) return false;
  memcpy(&out, raw, sizeof(ob_command_t));
  return true;
}

// ============================================================================
// HELPERS INTERNOS (WIFI, NTP Y EXTRACCIÓN SIMPLE DE TOKEN JSON)
// ============================================================================
inline bool obExtraerCampoJson(const String& json, const char* clave, char* out, size_t maxLen) {
  String patron = String("\"") + clave + "\"";
  int pos = json.indexOf(patron);
  if (pos < 0) return false;

  pos = json.indexOf(':', pos + patron.length());
  if (pos < 0) return false;
  pos++;

  while (pos < (int)json.length() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\n')) {
    pos++;
  }
  if (pos >= (int)json.length() || json[pos] != '"') return false;
  pos++;

  size_t idx = 0;
  while (pos < (int)json.length() && json[pos] != '"' && idx + 1 < maxLen) {
    out[idx++] = json[pos++];
  }
  out[idx] = '\0';
  return (idx > 0);
}

inline bool obSincronizarHoraDesdeHttp() {
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;

  if (!http.begin(client, String(OB_BASE_URL) + "/")) return false;
  const char* headerKeys[] = { "Date" };
  http.collectHeaders(headerKeys, 1);
  http.setTimeout(5000);

  int code = http.sendRequest("HEAD");
  String dateHdr = http.header("Date");
  http.end();

  if (code <= 0 || dateHdr.length() < 20) return false;

  char dow[4], monStr[4];
  int day = 0, year = 0, hh = 0, mm = 0, ss = 0;
  if (sscanf(dateHdr.c_str(), "%3s, %d %3s %d %d:%d:%d",
             dow, &day, monStr, &year, &hh, &mm, &ss) != 7) {
    return false;
  }

  const char* meses = "JanFebMarAprMayJunJulAugSepOctNovDec";
  const char* pMon = strstr(meses, monStr);
  if (pMon == nullptr) return false;

  struct tm t = {};
  t.tm_year = year - 1900;
  t.tm_mon  = (int)((pMon - meses) / 3);
  t.tm_mday = day;
  t.tm_hour = hh;
  t.tm_min  = mm;
  t.tm_sec  = ss;

  time_t epoch = mktime(&t);
  if (epoch < 1700000000L) return false;

  struct timeval tv = { epoch, 0 };
  settimeofday(&tv, nullptr);
  Serial.print(F("[HORA] Sincronizada via HTTP Date -> epoch="));
  Serial.println((unsigned long)epoch);
  return true;
}

inline bool obConectarWifi() {
  if (WiFi.status() == WL_CONNECTED) {
    obWifiListo = true;
    return true;
  }

  Serial.print(F("[WIFI] Conectando a Wokwi-GUEST"));
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS, 6);

  unsigned long tInicio = millis();
  while (WiFi.status() != WL_CONNECTED && (millis() - tInicio) < 12000UL) {
    delay(250);
    Serial.print('.');
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    obWifiListo = true;
    Serial.print(F("[WIFI] Conectado. IP: "));
    Serial.println(WiFi.localIP());

    configTime(0, 0, "pool.ntp.org", "time.nist.gov");
    unsigned long tNtp = millis();
    while (time(nullptr) < 1700000000L && (millis() - tNtp) < 3000UL) {
      delay(100);
    }
    if (time(nullptr) < 1700000000L) {
      obSincronizarHoraDesdeHttp();
    } else {
      Serial.print(F("[HORA] Sincronizada via NTP -> epoch="));
      Serial.println((unsigned long)time(nullptr));
    }
    return true;
  }

  obWifiListo = false;
  Serial.println(F("[WIFI] ERROR: No se pudo conectar a Wokwi-GUEST."));
  return false;
}

inline bool obEmparejarConCodigo(const char* code, bool nuevoUid = false) {
  if (!obConectarWifi()) return false;

  char nombreActivo[64];
  if (nuevoUid || obUidActivo[0] == '\0') {
    time_t ahora = time(nullptr);
    if (ahora < 1700000000L) {
      obSincronizarHoraDesdeHttp();
      ahora = time(nullptr);
    }
    unsigned long sufijo = (ahora >= 1700000000L)
                           ? (unsigned long)(ahora % 100000L)
                           : (millis() % 100000UL);
    snprintf(obUidActivo, sizeof(obUidActivo), "%s-%lu", OB_DEVICE_UID, sufijo);
    snprintf(nombreActivo, sizeof(nombreActivo), "%s (%lu)", OB_DEVICE_NAME, sufijo);
  } else {
    strncpy(nombreActivo, OB_DEVICE_NAME, sizeof(nombreActivo) - 1);
    nombreActivo[sizeof(nombreActivo) - 1] = '\0';
  }

  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  String url = String(OB_BASE_URL) + "/v1/app/pair";
  if (!http.begin(client, url)) {
    Serial.println(F("[OVENBIRD PAIR] Error al abrir conexion HTTPS."));
    return false;
  }

  http.setTimeout(8000);
  http.addHeader("Content-Type", "application/json");

  char body[256];
  snprintf(body, sizeof(body),
           "{\"code\":\"%s\",\"productId\":\"%s\",\"uid\":\"%s\",\"name\":\"%s\"}",
           code, OB_PRODUCT_ID, obUidActivo, nombreActivo);

  Serial.print(F("[OVENBIRD PAIR] POST "));
  Serial.print(url);
  Serial.print(F(" | UID: "));
  Serial.println(obUidActivo);

  int status = http.POST((uint8_t*)body, strlen(body));
  String resp = http.getString();
  http.end();

  Serial.print(F("[OVENBIRD PAIR] HTTP "));
  Serial.print(status);
  Serial.print(F(" -> "));
  Serial.println(resp);

  if (status >= 200 && status < 300) {
    if (obExtraerCampoJson(resp, "bridgeToken", obTokenActivo, sizeof(obTokenActivo))) {
      obSeqNube = 0;
      Serial.println(F("[OVENBIRD PAIR] Emparejado y activo en RAM (no hace falta reiniciar Wokwi)."));
      Serial.print(F("[OVENBIRD PAIR] Token (guardar localmente para reusar con TOKEN:): "));
      Serial.println(obTokenActivo);
      return true;
    }
    Serial.println(F("[OVENBIRD PAIR] Respuesta 2xx sin campo bridgeToken visible."));
  }
  return false;
}

// ============================================================================
// INTERFAZ PÚBLICA (LLAMADA POR Unidad.ino)
// ============================================================================
inline void ovenbirdIniciar() {
  strncpy(obUidActivo, OB_DEVICE_UID, sizeof(obUidActivo) - 1);
  obUidActivo[sizeof(obUidActivo) - 1] = '\0';

  Serial.print(F("[OVENBIRD WIFI] Producto: "));
  Serial.print(OB_PRODUCT_ID);
  Serial.print(F(" | UID base: "));
  Serial.print(obUidActivo);
  Serial.print(F(" | FW: "));
  Serial.println(FW_VERSION);

  if (!obConectarWifi()) return;
  Serial.println(F("[OVENBIRD WIFI] Sin credenciales cargadas. Envia PAIR:CODIGO o TOKEN:... por Monitor Serie."));
}

inline void ovenbirdLoop() {
  if (WiFi.status() != WL_CONNECTED && obWifiListo) {
    obWifiListo = false;
    Serial.println(F("[WIFI] Conexion perdida, intentando reconectar..."));
    WiFi.reconnect();
  } else if (WiFi.status() == WL_CONNECTED && !obWifiListo) {
    obWifiListo = true;
    Serial.println(F("[WIFI] Conexion restablecida."));
  }
}

inline void ovenbirdReportar(const ReporteOvenbird& r) {
  if (obTokenActivo[0] == '\0') {
    Serial.println(F("[OVENBIRD INGEST] Omitido: falta bridgeToken (usa PAIR:CODIGO o TOKEN:...)."));
    return;
  }
  if (!obConectarWifi()) return;

  time_t ahoraEpoch = time(nullptr);
  if (ahoraEpoch < 1700000000L) {
    obSincronizarHoraDesdeHttp();
    ahoraEpoch = time(nullptr);
  }

  if (obSeqNube == 0 && ahoraEpoch > 1700000000L) {
    obSeqNube = (uint32_t)(ahoraEpoch - 1700000000L);
  } else {
    obSeqNube++;
  }

  time_t tsReporte = ahoraEpoch;
  if (r.tieneUbicacion && r.fixAgeS != 0xFFFF && (time_t)r.fixAgeS < tsReporte) {
    tsReporte -= (time_t)r.fixAgeS;
  }

  char tsField[32];
#ifdef OB_TS_COMO_ISO8601
  struct tm* tmUtc = gmtime(&tsReporte);
  char isoBuf[25];
  strftime(isoBuf, sizeof(isoBuf), "%Y-%m-%dT%H:%M:%SZ", tmUtc);
  snprintf(tsField, sizeof(tsField), "\"%s\"", isoBuf);
#else
  snprintf(tsField, sizeof(tsField), "%lu", (unsigned long)tsReporte);
#endif

  const char* fixStr = "none";
  if (r.fix == 3)      fixStr = "3d";
  else if (r.fix == 2) fixStr = "2d";

  int snrInt = (int)(r.linkSnrDb >= 0.0f ? (r.linkSnrDb + 0.5f) : (r.linkSnrDb - 0.5f));
  if (snrInt < -128) snrInt = -128;
  if (snrInt > 127)  snrInt = 127;

  const char* fwReporte = (r.fwVersion != nullptr) ? r.fwVersion : FW_VERSION;

  char dps[320];
  size_t pos = 0;
  pos += snprintf(dps + pos, sizeof(dps) - pos, "{");

  if (r.tieneUbicacion) {
    if (r.hdop >= 0.0f) {
      pos += snprintf(dps + pos, sizeof(dps) - pos,
                      "\"location\":{\"lat\":%.6f,\"lon\":%.6f,\"fix\":\"%s\",\"hdop\":%.2f},",
                      r.lat, r.lon, fixStr, r.hdop);
    } else {
      pos += snprintf(dps + pos, sizeof(dps) - pos,
                      "\"location\":{\"lat\":%.6f,\"lon\":%.6f,\"fix\":\"%s\"},",
                      r.lat, r.lon, fixStr);
    }
  }

  if (r.batteryPct <= 100) {
    pos += snprintf(dps + pos, sizeof(dps) - pos, "\"battery_pct\":%u,", (unsigned)r.batteryPct);
  }

  pos += snprintf(dps + pos, sizeof(dps) - pos,
                  "\"link_rssi_dbm\":%d,\"link_snr_db\":%d,\"collar_online\":%s,\"fw_version\":\"%s\"}",
                  r.linkRssiDbm, snrInt, r.collarOnline ? "true" : "false", fwReporte);

  char payload[480];
  snprintf(payload, sizeof(payload),
           "{\"reports\":[{\"seq\":%lu,\"ts\":%s,\"dps\":%s}]}",
           (unsigned long)obSeqNube, tsField, dps);

  Serial.print(F("[OVENBIRD INGEST] Payload: "));
  Serial.println(payload);

  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  String url = String(OB_BASE_URL) + "/v1/ingest";
  if (!http.begin(client, url)) {
    Serial.println(F("[OVENBIRD INGEST] Error al iniciar HTTPS."));
    return;
  }

  http.setTimeout(8000);
  http.addHeader("Content-Type", "application/json");
  http.addHeader("Authorization", String("Bearer ") + obTokenActivo);

  int status = http.POST((uint8_t*)payload, strlen(payload));
  String resp = http.getString();
  http.end();

  Serial.print(F("[OVENBIRD INGEST] HTTP "));
  Serial.print(status);
  Serial.print(F(" | Seq:"));
  Serial.println(obSeqNube);
  Serial.print(F("[OVENBIRD INGEST] Resp: "));
  Serial.println(resp);
}

inline void ovenbirdEnviarAckBle(uint16_t cmdId, uint8_t result) {
  Serial.print(F("[OVENBIRD ACK SIM] cmd_id="));
  Serial.print(cmdId);
  Serial.print(F(" result="));
  Serial.println(result);
}

inline void ovenbirdConfirmarComando(uint8_t cmdCode, bool ok) {
  Serial.print(F("[OVENBIRD CMD] code=0x"));
  Serial.print(cmdCode, HEX);
  Serial.println(ok ? F(" -> OK") : F(" -> FAIL"));
}

#endif // OVENBIRD_H