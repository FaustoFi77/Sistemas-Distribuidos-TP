#ifndef RADIO_H
#define RADIO_H

#include <Arduino.h>
#include <ctype.h>
#include <string.h>
#include "protocolo.h"

// ============================================================================
// SELECCIÓN DE TRANSPORTE (dejar solo UNO activo)
// ============================================================================
#define RADIO_MODO_SIM_HEX    // Wokwi: copiar/pegar tramas HEX por Monitor Serie
// #define RADIO_MODO_SIM_BIN // Enlace serie binario crudo 115200 8N1 (Consenso)
// #define RADIO_MODO_LORA    // Hardware real: módulo SX1278 / Ra-01 (433.175 MHz)

// Macros de log: se silencian automáticamente en modo binario crudo para no romper AA 55
#ifdef RADIO_MODO_SIM_BIN
  #define LOG_PRINT(x)
  #define LOG_PRINTLN(x)
  #define LOG_PRINT_FMT(x, f)
#else
  #define LOG_PRINT(x)        Serial.print(x)
  #define LOG_PRINTLN(x)      Serial.println(x)
  #define LOG_PRINT_FMT(x, f) Serial.print(x, f)
#endif

// ============================================================================
// ESTADO DE SEÑAL (RSSI / SNR)
// ============================================================================
static int   radioRssiActual = -72;
static float radioSnrActual  = 8.5f;

inline int   radioUltimoRssi() { return radioRssiActual; }
inline float radioUltimoSnr()  { return radioSnrActual;  }
inline void  radioSetSimSenal(int rssiDbm, float snrDb = 8.5f) {
  radioRssiActual = rssiDbm;
  radioSnrActual  = snrDb;
}

// ============================================================================
// MODO 1: SIMULACIÓN EN HEX PARA WOKWI (por defecto)
// ============================================================================
#if defined(RADIO_MODO_SIM_HEX)

static char   radioLineaBuf[200];
static size_t radioLineaLen = 0;

static char   radioAtajoBuf[64];
static bool   radioAtajoPendiente = false;

inline bool radioHayAtajo() { return radioAtajoPendiente; }

inline bool radioLeerAtajo(char* out, size_t maxLen) {
  if (!radioAtajoPendiente) return false;
  strncpy(out, radioAtajoBuf, maxLen - 1);
  out[maxLen - 1] = '\0';
  radioAtajoPendiente = false;
  return true;
}

inline int8_t radioHexNibble(char c) {
  if (c >= '0' && c <= '9') return (int8_t)(c - '0');
  if (c >= 'a' && c <= 'f') return (int8_t)(c - 'a' + 10);
  if (c >= 'A' && c <= 'F') return (int8_t)(c - 'A' + 10);
  return -1;
}

inline void radioIniciar() {
  Serial.begin(115200);
  LOG_PRINTLN(F("[RADIO SIM HEX] 115200 bps activo (acepta HEX con o sin espacios)."));
}

inline bool radioEnviar(const uint8_t* data, size_t len) {
  if (len == 0 || len > PROTO_MAX_LEN) return false;
  Serial.print(F("[RADIO TX] "));
  for (size_t i = 0; i < len; i++) {
    if (i > 0) Serial.print(' ');
    if (data[i] < 0x10) Serial.print('0');
    Serial.print(data[i], HEX);
  }
  Serial.println();
  return true;
}

inline size_t radioRecibir(uint8_t* outBuf, size_t maxLen) {
  while (Serial.available() > 0) {
    char c = (char)Serial.read();
    if (c == '\r') continue;

    if (c == '\n') {
      radioLineaBuf[radioLineaLen] = '\0';
      size_t lenLinea = radioLineaLen;
      radioLineaLen = 0;
      if (lenLinea == 0) continue;

      // Saltear espacios iniciales
      const char* p = radioLineaBuf;
      while (*p == ' ' || *p == '\t') p++;
      if (*p == '\0') continue;

      // Detectar atajos de simulación para la Unidad (RSSI:, APP:, BLE:)
      if (strncmp(p, "RSSI:", 5) == 0 ||
    strncmp(p, "APP:", 4)  == 0 ||
    strncmp(p, "BLE:", 4)  == 0 ||
    strncmp(p, "PAIR:", 5) == 0 ||
    strncmp(p, "TOKEN:", 6) == 0) {
        strncpy(radioAtajoBuf, p, sizeof(radioAtajoBuf) - 1);
        radioAtajoBuf[sizeof(radioAtajoBuf) - 1] = '\0';
        radioAtajoPendiente = true;
        return 0;
      }

      // Permitir pegar directo una línea "[RADIO TX] AA 55 ..."
      if (strncmp(p, "[RADIO TX]", 10) == 0) {
        p += 10;
      }

      // Parsear pares hexadecimales ignorando espacios/separadores
      size_t bytesLeidos = 0;
      int8_t hi = -1;
      bool invalido = false;

      while (*p != '\0') {
        if (*p == ' ' || *p == '\t' || *p == ':' || *p == '-') {
          p++;
          continue;
        }
        int8_t nib = radioHexNibble(*p);
        if (nib < 0) {
          invalido = true;
          break;
        }
        if (hi < 0) {
          hi = nib;
        } else {
          if (bytesLeidos >= maxLen || bytesLeidos >= PROTO_MAX_LEN) {
            invalido = true;
            break;
          }
          outBuf[bytesLeidos++] = (uint8_t)((hi << 4) | nib);
          hi = -1;
        }
        p++;
      }

      if (!invalido && hi < 0 && bytesLeidos > 0) {
        return bytesLeidos;
      }
      LOG_PRINTLN(F("[RADIO SIM HEX] Linea ignorada (HEX invalido)."));
    } else {
      if (radioLineaLen < sizeof(radioLineaBuf) - 1) {
        radioLineaBuf[radioLineaLen++] = c;
      }
    }
  }
  return 0;
}

// ============================================================================
// MODO 2: SIMULACIÓN BINARIA CRUDA 115200 8N1 CON RESYNC AA 55 (CONSENSO)
// ============================================================================
#elif defined(RADIO_MODO_SIM_BIN)

static uint8_t rxBinBuf[PROTO_MAX_LEN];
static size_t  rxBinLen = 0;

inline bool radioHayAtajo() { return false; }
inline bool radioLeerAtajo(char*, size_t) { return false; }

inline void radioIniciar() {
  Serial.begin(115200);
}

inline bool radioEnviar(const uint8_t* data, size_t len) {
  if (len == 0 || len > PROTO_MAX_LEN) return false;
  Serial.write(data, len);
  Serial.flush();
  return true;
}

// Si falla LEN o CRC, descarta el primer byte (0xAA) y busca el siguiente AA 55
inline void radioDescartarYResync() {
  if (rxBinLen <= 1) {
    rxBinLen = 0;
    return;
  }
  for (size_t pos = 1; pos < rxBinLen; pos++) {
    if (rxBinBuf[pos] == PROTO_SYNC_0 &&
        (pos + 1 == rxBinLen || rxBinBuf[pos + 1] == PROTO_SYNC_1)) {
      size_t restante = rxBinLen - pos;
      memmove(rxBinBuf, rxBinBuf + pos, restante);
      rxBinLen = restante;
      return;
    }
  }
  rxBinLen = 0;
}

inline size_t radioRecibir(uint8_t* outBuf, size_t maxLen) {
  while (Serial.available() > 0) {
    uint8_t b = (uint8_t)Serial.read();

    if (rxBinLen == 0) {
      if (b == PROTO_SYNC_0) rxBinBuf[rxBinLen++] = b;
      continue;
    }
    if (rxBinLen == 1) {
      if (b == PROTO_SYNC_1) {
        rxBinBuf[rxBinLen++] = b;
      } else if (b != PROTO_SYNC_0) {
        rxBinLen = 0;
      }
      continue;
    }

    rxBinBuf[rxBinLen++] = b;

    if (rxBinLen >= 5) {
      uint8_t lenDeclarado = rxBinBuf[4];
      if (lenDeclarado < PROTO_MIN_LEN || lenDeclarado > PROTO_MAX_LEN) {
        radioDescartarYResync();
        continue;
      }
      if (rxBinLen == lenDeclarado) {
        uint16_t crcEsp = protoCalcularCrc16(rxBinBuf + 2, lenDeclarado - 4);
        uint16_t crcRec = protoLeerU16(rxBinBuf, lenDeclarado - 2);
        if (crcRec == crcEsp) {
          size_t copiar = (lenDeclarado <= maxLen) ? lenDeclarado : maxLen;
          memcpy(outBuf, rxBinBuf, copiar);
          rxBinLen = 0;
          return copiar;
        }
        radioDescartarYResync();
      }
    }
  }
  return 0;
}

// ============================================================================
// MODO 3: LORA REAL SX1278 / Ra-01 (PARÁMETROS OBLIGATORIOS DEL CONSENSO)
// ============================================================================
#elif defined(RADIO_MODO_LORA)

#include <SPI.h>
#include <LoRa.h>

#ifndef LORA_PIN_SS
  #define LORA_PIN_SS   10
#endif
#ifndef LORA_PIN_RST
  #define LORA_PIN_RST  9
#endif
#ifndef LORA_PIN_DIO0
  #define LORA_PIN_DIO0 2
#endif

inline bool radioHayAtajo() { return false; }
inline bool radioLeerAtajo(char*, size_t) { return false; }

inline void radioIniciar() {
  Serial.begin(115200);
  LoRa.setPins(LORA_PIN_SS, LORA_PIN_RST, LORA_PIN_DIO0);
  if (!LoRa.begin(433175000)) {
    LOG_PRINTLN(F("[LORA] ERROR al iniciar SX1278 en 433.175 MHz."));
    while (true) { delay(1000); }
  }
  LoRa.setSignalBandwidth(125E3);
  LoRa.setSpreadingFactor(7);
  LoRa.setCodingRate4(5);
  LoRa.setSyncWord(0x12);
  LoRa.setTxPower(14);
  LoRa.setPreambleLength(8);
  LoRa.enableCrc();
  LOG_PRINTLN(F("[LORA] SX1278 listo (433.175 MHz, SF7, BW125, CR4/5, SW 0x12, CRC ON)."));
}

inline bool radioEnviar(const uint8_t* data, size_t len) {
  if (len == 0 || len > PROTO_MAX_LEN) return false;
  LoRa.beginPacket();
  LoRa.write(data, len);
  LoRa.endPacket();
  return true;
}

inline size_t radioRecibir(uint8_t* outBuf, size_t maxLen) {
  int packetSize = LoRa.parsePacket();
  if (packetSize <= 0) return 0;

  size_t leidos = 0;
  while (LoRa.available()) {
    uint8_t b = (uint8_t)LoRa.read();
    if (leidos < maxLen && leidos < PROTO_MAX_LEN) {
      outBuf[leidos++] = b;
    }
  }
  radioRssiActual = LoRa.packetRssi();
  radioSnrActual  = LoRa.packetSnr();
  return leidos;
}

#endif // selección de modo

#endif // RADIO_H