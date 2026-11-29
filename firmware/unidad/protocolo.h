#ifndef PROTOCOLO_H
#define PROTOCOLO_H

#include <Arduino.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>

// ============================================================================
// CONSTANTES DEL PROTOCOLO COLLAR <-> UNIDAD (CONSENSO v1)
// ============================================================================
#define PROTO_SYNC_0         0xAA
#define PROTO_SYNC_1         0x55
#define PROTO_VER            0x01
#define PROTO_HEADER_LEN     7
#define PROTO_CRC_LEN        2
#define PROTO_MIN_LEN        12
#define PROTO_MAX_LEN        64
#define PROTO_TEL_BASE_LEN   23
#define PROTO_ACK_LEN        12
#define PROTO_MAX_CMD_PARAMS (PROTO_MAX_LEN - PROTO_MIN_LEN)

// Esquema DEV_ID: (numero_grupo << 8) | numero_collar (Grupo 3, collar 1 = 0x0301)
#define PROTO_HACER_DEV_ID(grupo, collar) ((uint16_t)(((uint16_t)(grupo) << 8) | ((uint16_t)(collar) & 0xFF)))

// Tipos de trama (offset 3)
enum ProtoTipo : uint8_t {
  TIPO_TELEMETRIA = 0x01,
  TIPO_COMANDO    = 0x02,
  TIPO_ACK        = 0x03
};

// Valores del campo FIX (bits 0..1 de FLAGS)
enum ProtoFix : uint8_t {
  FIX_NONE = 0,
  FIX_2D   = 1,
  FIX_3D   = 2
};

// Máscaras de bits del byte FLAGS (offset 9 en Telemetría)
#define FLAG_FIX_MASK         0x03
#define FLAG_ESCUCHA_CONTINUA (1 << 2)
#define FLAG_MODO_AHORRO      (1 << 3)
#define FLAG_REINICIO         (1 << 4)

// Catálogo común de comandos
enum ProtoCmdCode : uint8_t {
  CMD_SET_INTERVAL      = 0x01, // u16 seg (5..3600)
  CMD_FIND_ME           = 0x02, // u8 seg (0..60)
  CMD_REQUEST_TELEMETRY = 0x03  // sin parámetros
};

// Códigos de resultado de ACK
enum ProtoAckResult : uint8_t {
  ACK_OK            = 0x00,
  ACK_UNSUPPORTED   = 0x01,
  ACK_INVALID_PARAM = 0x02,
  ACK_FAILED        = 0x03
};

// Tipos TLV comunes
#define TLV_FW_VERSION  0x01 // L=3: major, minor, patch
#define TLV_GPS_QUALITY 0x20 // L=3: sats (u8), hdop_x100 (u16 BE)

#define BAT_DESCONOCIDA     0xFF
#define FIX_AGE_DESCONOCIDA 0xFFFF
#define HDOP_DESCONOCIDO    0xFFFF

// ============================================================================
// ESTRUCTURAS DE DATOS LIMPIAS
// ============================================================================
struct TramaTelemetria {
  uint16_t devId;
  uint16_t seq;
  uint8_t  fix;             // FIX_NONE (0), FIX_2D (1), FIX_3D (2)
  bool     escuchaContinua;
  bool     modoAhorro;
  bool     reinicio;
  int32_t  latE6;           // grados * 10^6 (0 si fix == FIX_NONE)
  int32_t  lonE6;           // grados * 10^6 (0 si fix == FIX_NONE)
  uint8_t  bateria;         // 0..100 o 0xFF
  uint16_t fixAge;          // segundos o 0xFFFF

  // TLVs conocidos opcionales
  bool     tieneFwVersion;
  uint8_t  fwMajor;
  uint8_t  fwMinor;
  uint8_t  fwPatch;

  bool     tieneGpsQuality;
  uint8_t  gpsSats;
  uint16_t gpsHdopX100;     // 0xFFFF si desconocido
};

struct TramaComando {
  uint16_t devId;
  uint8_t  cmdId;
  uint8_t  cmdCode;
  uint8_t  plen;
  uint8_t  params[PROTO_MAX_CMD_PARAMS];
};

struct TramaAck {
  uint16_t devId;
  uint8_t  cmdId;
  uint8_t  cmdCode;
  uint8_t  result;
};

// ============================================================================
// HELPERS BIG-ENDIAN Y CRC-16/CCITT-FALSE
// ============================================================================
inline void protoEscribirU16(uint8_t* buf, size_t offset, uint16_t val) {
  buf[offset]     = (uint8_t)((val >> 8) & 0xFF);
  buf[offset + 1] = (uint8_t)(val & 0xFF);
}

inline uint16_t protoLeerU16(const uint8_t* buf, size_t offset) {
  return ((uint16_t)buf[offset] << 8) | (uint16_t)buf[offset + 1];
}

inline void protoEscribirI32(uint8_t* buf, size_t offset, int32_t val) {
  uint32_t u = (uint32_t)val;
  buf[offset]     = (uint8_t)((u >> 24) & 0xFF);
  buf[offset + 1] = (uint8_t)((u >> 16) & 0xFF);
  buf[offset + 2] = (uint8_t)((u >> 8)  & 0xFF);
  buf[offset + 3] = (uint8_t)(u & 0xFF);
}

inline int32_t protoLeerI32(const uint8_t* buf, size_t offset) {
  uint32_t u = ((uint32_t)buf[offset]     << 24) |
               ((uint32_t)buf[offset + 1] << 16) |
               ((uint32_t)buf[offset + 2] << 8)  |
               ((uint32_t)buf[offset + 3]);
  return (int32_t)u;
}

// Polinomio 0x1021, init 0xFFFF, sin reflexión ni XOR final. CRC("123456789") = 0x29B1
inline uint16_t protoCalcularCrc16(const uint8_t* data, size_t len) {
  uint16_t crc = 0xFFFF;
  for (size_t i = 0; i < len; i++) {
    crc ^= ((uint16_t)data[i] << 8);
    for (uint8_t bit = 0; bit < 8; bit++) {
      if (crc & 0x8000) {
        crc = (uint16_t)((crc << 1) ^ 0x1021);
      } else {
        crc = (uint16_t)(crc << 1);
      }
    }
  }
  return crc;
}

// ============================================================================
// VALIDACIÓN ESTRICTA DE ENCABEZADO + CRC (PASOS 1 A 6 DEL CONSENSO)
// ============================================================================
inline bool protoValidarBase(const uint8_t* buf, size_t len, uint16_t devIdEsperado, uint8_t* outTipo = nullptr) {
  // 1. Largo mínimo y SYNC == AA 55
  if (len < PROTO_MIN_LEN || len > PROTO_MAX_LEN) return false;
  if (buf[0] != PROTO_SYNC_0 || buf[1] != PROTO_SYNC_1) return false;

  // 2. Versión conocida (0x01)
  if (buf[2] != PROTO_VER) return false;

  // 3. LEN coincide con bytes recibidos y está dentro de [12..64]
  uint8_t lenDeclarado = buf[4];
  if (lenDeclarado != len || lenDeclarado < PROTO_MIN_LEN || lenDeclarado > PROTO_MAX_LEN) return false;

  // 4. CRC-16 sobre bytes [2 .. LEN-3]
  uint16_t crcEsperado = protoCalcularCrc16(buf + 2, len - 4);
  uint16_t crcRecibido = protoLeerU16(buf, len - 2);
  if (crcRecibido != crcEsperado) return false;

  // 5. Tipo conocido
  uint8_t tipo = buf[3];
  if (tipo != TIPO_TELEMETRIA && tipo != TIPO_COMANDO && tipo != TIPO_ACK) return false;

  // 6. DEV_ID coincide con el propio (Collar) o el vinculado (Unidad)
  uint16_t devId = protoLeerU16(buf, 5);
  if (devId != devIdEsperado) return false;

  if (outTipo != nullptr) *outTipo = tipo;
  return true;
}

// ============================================================================
// EMPAQUETADO (SERIALIZACIÓN)
// ============================================================================
inline size_t protoEmpaquetarTelemetria(const TramaTelemetria& t, uint8_t* outBuf, size_t maxLen) {
  size_t total = PROTO_TEL_BASE_LEN;
  if (t.tieneFwVersion)  total += 5; // T(1) + L(1) + V(3)
  if (t.tieneGpsQuality) total += 5; // T(1) + L(1) + V(3)

  if (total > PROTO_MAX_LEN || total > maxLen) return 0;

  // Encabezado común (7 bytes)
  outBuf[0] = PROTO_SYNC_0;
  outBuf[1] = PROTO_SYNC_1;
  outBuf[2] = PROTO_VER;
  outBuf[3] = TIPO_TELEMETRIA;
  outBuf[4] = (uint8_t)total;
  protoEscribirU16(outBuf, 5, t.devId);

  // Cuerpo base (14 bytes: offsets 7..20)
  protoEscribirU16(outBuf, 7, t.seq);

  uint8_t fixVal = (t.fix <= FIX_3D) ? t.fix : FIX_NONE;
  uint8_t flags = (uint8_t)(fixVal & FLAG_FIX_MASK);
  if (t.escuchaContinua) flags |= FLAG_ESCUCHA_CONTINUA;
  if (t.modoAhorro)      flags |= FLAG_MODO_AHORRO;
  if (t.reinicio)        flags |= FLAG_REINICIO;
  outBuf[9] = flags;

  int32_t lat = (fixVal == FIX_NONE) ? 0 : t.latE6;
  int32_t lon = (fixVal == FIX_NONE) ? 0 : t.lonE6;
  protoEscribirI32(outBuf, 10, lat);
  protoEscribirI32(outBuf, 14, lon);

  outBuf[18] = t.bateria;
  protoEscribirU16(outBuf, 19, t.fixAge);

  // Extensiones TLV (desde offset 21)
  size_t idx = 21;
  if (t.tieneFwVersion) {
    outBuf[idx++] = TLV_FW_VERSION;
    outBuf[idx++] = 3;
    outBuf[idx++] = t.fwMajor;
    outBuf[idx++] = t.fwMinor;
    outBuf[idx++] = t.fwPatch;
  }
  if (t.tieneGpsQuality) {
    outBuf[idx++] = TLV_GPS_QUALITY;
    outBuf[idx++] = 3;
    outBuf[idx++] = t.gpsSats;
    protoEscribirU16(outBuf, idx, t.gpsHdopX100);
    idx += 2;
  }

  // CRC-16 sobre bytes [2 .. idx-1]
  uint16_t crc = protoCalcularCrc16(outBuf + 2, idx - 2);
  protoEscribirU16(outBuf, idx, crc);
  idx += 2;

  return idx;
}

inline size_t protoEmpaquetarComando(const TramaComando& c, uint8_t* outBuf, size_t maxLen) {
  if (c.plen > PROTO_MAX_CMD_PARAMS) return 0;
  size_t total = (size_t)PROTO_MIN_LEN + c.plen;
  if (total > PROTO_MAX_LEN || total > maxLen) return 0;

  outBuf[0] = PROTO_SYNC_0;
  outBuf[1] = PROTO_SYNC_1;
  outBuf[2] = PROTO_VER;
  outBuf[3] = TIPO_COMANDO;
  outBuf[4] = (uint8_t)total;
  protoEscribirU16(outBuf, 5, c.devId);

  outBuf[7] = c.cmdId;
  outBuf[8] = c.cmdCode;
  outBuf[9] = c.plen;
  if (c.plen > 0) {
    memcpy(outBuf + 10, c.params, c.plen);
  }

  size_t idx = 10 + c.plen;
  uint16_t crc = protoCalcularCrc16(outBuf + 2, idx - 2);
  protoEscribirU16(outBuf, idx, crc);
  return total;
}

// Atajos para los 3 comandos comunes obligatorios
inline size_t protoEmpaquetarSetInterval(uint16_t devId, uint8_t cmdId, uint16_t segundos, uint8_t* outBuf, size_t maxLen) {
  TramaComando c = {};
  c.devId   = devId;
  c.cmdId   = cmdId;
  c.cmdCode = CMD_SET_INTERVAL;
  c.plen    = 2;
  protoEscribirU16(c.params, 0, segundos);
  return protoEmpaquetarComando(c, outBuf, maxLen);
}

inline size_t protoEmpaquetarFindMe(uint16_t devId, uint8_t cmdId, uint8_t segundos, uint8_t* outBuf, size_t maxLen) {
  TramaComando c = {};
  c.devId     = devId;
  c.cmdId     = cmdId;
  c.cmdCode   = CMD_FIND_ME;
  c.plen      = 1;
  c.params[0] = segundos;
  return protoEmpaquetarComando(c, outBuf, maxLen);
}

inline size_t protoEmpaquetarRequestTelemetry(uint16_t devId, uint8_t cmdId, uint8_t* outBuf, size_t maxLen) {
  TramaComando c = {};
  c.devId   = devId;
  c.cmdId   = cmdId;
  c.cmdCode = CMD_REQUEST_TELEMETRY;
  c.plen    = 0;
  return protoEmpaquetarComando(c, outBuf, maxLen);
}

inline size_t protoEmpaquetarAck(const TramaAck& a, uint8_t* outBuf, size_t maxLen) {
  if (maxLen < PROTO_ACK_LEN) return 0;

  outBuf[0] = PROTO_SYNC_0;
  outBuf[1] = PROTO_SYNC_1;
  outBuf[2] = PROTO_VER;
  outBuf[3] = TIPO_ACK;
  outBuf[4] = PROTO_ACK_LEN;
  protoEscribirU16(outBuf, 5, a.devId);

  outBuf[7] = a.cmdId;
  outBuf[8] = a.cmdCode;
  outBuf[9] = a.result;

  uint16_t crc = protoCalcularCrc16(outBuf + 2, 8);
  protoEscribirU16(outBuf, 10, crc);
  return PROTO_ACK_LEN;
}

// ============================================================================
// DESEMPAQUETADO (PARSEO CON PASO 7 DE VALIDACIÓN)
// ============================================================================
inline bool protoDesempaquetarTelemetria(const uint8_t* buf, size_t len, uint16_t devIdEsperado, TramaTelemetria& out) {
  uint8_t tipo = 0;
  if (!protoValidarBase(buf, len, devIdEsperado, &tipo)) return false;
  if (tipo != TIPO_TELEMETRIA) return false;
  if (len < PROTO_TEL_BASE_LEN) return false; // Paso 7: largo mínimo telemetría

  memset(&out, 0, sizeof(out));
  out.devId           = protoLeerU16(buf, 5);
  out.seq             = protoLeerU16(buf, 7);
  uint8_t flags       = buf[9];
  out.fix             = (uint8_t)(flags & FLAG_FIX_MASK);
  out.escuchaContinua = (flags & FLAG_ESCUCHA_CONTINUA) != 0;
  out.modoAhorro      = (flags & FLAG_MODO_AHORRO) != 0;
  out.reinicio        = (flags & FLAG_REINICIO) != 0;
  out.latE6           = protoLeerI32(buf, 10);
  out.lonE6           = protoLeerI32(buf, 14);
  out.bateria         = buf[18];
  out.fixAge          = protoLeerU16(buf, 19);
  out.gpsHdopX100     = HDOP_DESCONOCIDO;

  // Paso 7: validar y recorrer TLVs estrictamente dentro de [21 .. len - 2)
  size_t pos = 21;
  size_t finCuerpo = len - PROTO_CRC_LEN;
  while (pos < finCuerpo) {
    if (pos + 2 > finCuerpo) return false; // Cabecera TLV truncada -> descartar trama
    uint8_t t = buf[pos++];
    uint8_t l = buf[pos++];
    if (pos + l > finCuerpo) return false; // Valor TLV fuera de límites -> descartar trama

    if (t == TLV_FW_VERSION && l == 3) {
      out.tieneFwVersion = true;
      out.fwMajor = buf[pos];
      out.fwMinor = buf[pos + 1];
      out.fwPatch = buf[pos + 2];
    } else if (t == TLV_GPS_QUALITY && l == 3) {
      out.tieneGpsQuality = true;
      out.gpsSats         = buf[pos];
      out.gpsHdopX100     = protoLeerU16(buf, pos + 1);
    }
    // Cualquier otro TLV desconocido se salta avanzando L bytes
    pos += l;
  }

  return true;
}

inline bool protoDesempaquetarComando(const uint8_t* buf, size_t len, uint16_t devIdEsperado, TramaComando& out) {
  uint8_t tipo = 0;
  if (!protoValidarBase(buf, len, devIdEsperado, &tipo)) return false;
  if (tipo != TIPO_COMANDO) return false;

  uint8_t plen = buf[9];
  if (len != (size_t)PROTO_MIN_LEN + plen) return false; // Paso 7: LEN == 12 + PLEN

  out.devId   = protoLeerU16(buf, 5);
  out.cmdId   = buf[7];
  out.cmdCode = buf[8];
  out.plen    = plen;
  if (plen > 0) {
    memcpy(out.params, buf + 10, plen);
  }
  return true;
}

inline bool protoDesempaquetarAck(const uint8_t* buf, size_t len, uint16_t devIdEsperado, TramaAck& out) {
  uint8_t tipo = 0;
  if (!protoValidarBase(buf, len, devIdEsperado, &tipo)) return false;
  if (tipo != TIPO_ACK) return false;
  if (len != PROTO_ACK_LEN) return false; // Paso 7: ACK fijo de 12 bytes

  out.devId   = protoLeerU16(buf, 5);
  out.cmdId   = buf[7];
  out.cmdCode = buf[8];
  out.result  = buf[9];
  return true;
}

// ============================================================================
// AUTOTEST CONTRA LOS 8 VECTORES OFICIALES + CRC("123456789")
// Definir #define PROTO_ENABLE_SELFTEST antes de incluir en ESP32 para correrlo
// ============================================================================
#ifdef PROTO_ENABLE_SELFTEST

inline void protoImprimirHex(const uint8_t* data, size_t len) {
  for (size_t i = 0; i < len; i++) {
    if (i > 0) Serial.print(' ');
    if (data[i] < 0x10) Serial.print('0');
    Serial.print(data[i], HEX);
  }
}

inline bool protoVerificarVector(const char* nombre, const uint8_t* gen, size_t genLen,
                                 const uint8_t* esp, size_t espLen, bool parseOk) {
  bool ok = (genLen == espLen) && (memcmp(gen, esp, espLen) == 0) && parseOk;
  Serial.print(F("[PROTO TEST] "));
  Serial.print(nombre);
  Serial.print(F(": "));
  if (ok) {
    Serial.println(F("PASS"));
  } else {
    Serial.print(F("FAIL | parseOk="));
    Serial.print(parseOk);
    Serial.print(F(" | Gen: "));
    protoImprimirHex(gen, genLen);
    Serial.print(F(" | Esp: "));
    protoImprimirHex(esp, espLen);
    Serial.println();
  }
  return ok;
}

inline void protoEjecutarAutotest() {
  Serial.println(F("=== AUTOTEST PROTOCOLO LORA v1 (CONSENSO) ==="));
  int ok = 0;
  uint8_t buf[PROTO_MAX_LEN];
  const uint16_t DEV_TEST = 0x0401;

  // 0. Test vector CRC-16/CCITT-FALSE
  const uint8_t s123[9] = {'1','2','3','4','5','6','7','8','9'};
  uint16_t crcCheck = protoCalcularCrc16(s123, 9);
  bool crcOk = (crcCheck == 0x29B1);
  Serial.print(F("[PROTO TEST] CRC-16(123456789)=0x"));
  Serial.print(crcCheck, HEX);
  Serial.println(crcOk ? F(": PASS") : F(": FAIL"));
  if (crcOk) ok++;

  // 1. Telemetría base
  TramaTelemetria t1 = {};
  t1.devId = DEV_TEST; t1.seq = 1; t1.fix = FIX_3D; t1.escuchaContinua = true;
  t1.latE6 = -34603722; t1.lonE6 = -58381592; t1.bateria = 85; t1.fixAge = 2;
  size_t l1 = protoEmpaquetarTelemetria(t1, buf, sizeof(buf));
  const uint8_t e1[] = {0xAA,0x55,0x01,0x01,0x17,0x04,0x01,0x00,0x01,0x06,0xFD,0xEF,0xFD,0x36,0xFC,0x85,0x2A,0xE8,0x55,0x00,0x02,0xCD,0x69};
  TramaTelemetria r1;
  bool p1 = protoDesempaquetarTelemetria(buf, l1, DEV_TEST, r1) && r1.seq == 1 && r1.latE6 == -34603722 && r1.bateria == 85;
  if (protoVerificarVector("1-Tel-Base", buf, l1, e1, sizeof(e1), p1)) ok++;

  // 2. Telemetría sin fix
  TramaTelemetria t2 = {};
  t2.devId = DEV_TEST; t2.seq = 2; t2.fix = FIX_NONE; t2.escuchaContinua = true;
  t2.bateria = 84; t2.fixAge = FIX_AGE_DESCONOCIDA;
  size_t l2 = protoEmpaquetarTelemetria(t2, buf, sizeof(buf));
  const uint8_t e2[] = {0xAA,0x55,0x01,0x01,0x17,0x04,0x01,0x00,0x02,0x04,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x54,0xFF,0xFF,0xC7,0xDD};
  TramaTelemetria r2;
  bool p2 = protoDesempaquetarTelemetria(buf, l2, DEV_TEST, r2) && r2.fix == FIX_NONE && r2.fixAge == 0xFFFF;
  if (protoVerificarVector("2-Tel-SinFix", buf, l2, e2, sizeof(e2), p2)) ok++;

  // 3. Telemetría reinicio + TLV FW_VERSION 1.0.0
  TramaTelemetria t3 = {};
  t3.devId = DEV_TEST; t3.seq = 0; t3.fix = FIX_3D; t3.escuchaContinua = true; t3.reinicio = true;
  t3.latE6 = -34603722; t3.lonE6 = -58381592; t3.bateria = 100; t3.fixAge = 0;
  t3.tieneFwVersion = true; t3.fwMajor = 1; t3.fwMinor = 0; t3.fwPatch = 0;
  size_t l3 = protoEmpaquetarTelemetria(t3, buf, sizeof(buf));
  const uint8_t e3[] = {0xAA,0x55,0x01,0x01,0x1C,0x04,0x01,0x00,0x00,0x16,0xFD,0xEF,0xFD,0x36,0xFC,0x85,0x2A,0xE8,0x64,0x00,0x00,0x01,0x03,0x01,0x00,0x00,0x32,0x6E};
  TramaTelemetria r3;
  bool p3 = protoDesempaquetarTelemetria(buf, l3, DEV_TEST, r3) && r3.reinicio && r3.tieneFwVersion && r3.fwMajor == 1;
  if (protoVerificarVector("3-Tel-Reinicio-FW", buf, l3, e3, sizeof(e3), p3)) ok++;

  // 4. SET_INTERVAL 15 s
  size_t l4 = protoEmpaquetarSetInterval(DEV_TEST, 1, 15, buf, sizeof(buf));
  const uint8_t e4[] = {0xAA,0x55,0x01,0x02,0x0E,0x04,0x01,0x01,0x01,0x02,0x00,0x0F,0x11,0x06};
  TramaComando r4;
  bool p4 = protoDesempaquetarComando(buf, l4, DEV_TEST, r4) && r4.cmdCode == CMD_SET_INTERVAL && protoLeerU16(r4.params, 0) == 15;
  if (protoVerificarVector("4-CMD-SetInterval", buf, l4, e4, sizeof(e4), p4)) ok++;

  // 5. FIND_ME 10 s
  size_t l5 = protoEmpaquetarFindMe(DEV_TEST, 2, 10, buf, sizeof(buf));
  const uint8_t e5[] = {0xAA,0x55,0x01,0x02,0x0D,0x04,0x01,0x02,0x02,0x01,0x0A,0x2B,0x7E};
  TramaComando r5;
  bool p5 = protoDesempaquetarComando(buf, l5, DEV_TEST, r5) && r5.cmdCode == CMD_FIND_ME && r5.params[0] == 10;
  if (protoVerificarVector("5-CMD-FindMe-10s", buf, l5, e5, sizeof(e5), p5)) ok++;

  // 6. FIND_ME 0 s
  size_t l6 = protoEmpaquetarFindMe(DEV_TEST, 3, 0, buf, sizeof(buf));
  const uint8_t e6[] = {0xAA,0x55,0x01,0x02,0x0D,0x04,0x01,0x03,0x02,0x01,0x00,0xFC,0x80};
  TramaComando r6;
  bool p6 = protoDesempaquetarComando(buf, l6, DEV_TEST, r6) && r6.cmdCode == CMD_FIND_ME && r6.params[0] == 0;
  if (protoVerificarVector("6-CMD-FindMe-0s", buf, l6, e6, sizeof(e6), p6)) ok++;

  // 7. REQUEST_TELEMETRY
  size_t l7 = protoEmpaquetarRequestTelemetry(DEV_TEST, 4, buf, sizeof(buf));
  const uint8_t e7[] = {0xAA,0x55,0x01,0x02,0x0C,0x04,0x01,0x04,0x03,0x00,0x6B,0xCC};
  TramaComando r7;
  bool p7 = protoDesempaquetarComando(buf, l7, DEV_TEST, r7) && r7.cmdCode == CMD_REQUEST_TELEMETRY && r7.plen == 0;
  if (protoVerificarVector("7-CMD-ReqTelemetry", buf, l7, e7, sizeof(e7), p7)) ok++;

  // 8. ACK OK de FIND_ME
  TramaAck a8 = { DEV_TEST, 2, CMD_FIND_ME, ACK_OK };
  size_t l8 = protoEmpaquetarAck(a8, buf, sizeof(buf));
  const uint8_t e8[] = {0xAA,0x55,0x01,0x03,0x0C,0x04,0x01,0x02,0x02,0x00,0x52,0x3C};
  TramaAck r8;
  bool p8 = protoDesempaquetarAck(buf, l8, DEV_TEST, r8) && r8.cmdId == 2 && r8.result == ACK_OK;
  if (protoVerificarVector("8-ACK-OK", buf, l8, e8, sizeof(e8), p8)) ok++;

  Serial.print(F("=== RESULTADO AUTOTEST PROTOCOLO: "));
  Serial.print(ok);
  Serial.println(F("/9 PASS ==="));
}

#endif // PROTO_ENABLE_SELFTEST

#endif // PROTOCOLO_H