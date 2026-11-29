#include <Arduino.h>
#include <stdlib.h>
#include <string.h>

// Activa el autotest de protocolo v1 al iniciar el ESP32
#define PROTO_ENABLE_SELFTEST

#include "protocolo.h"
#include "radio.h"
#include "ovenbird.h"

// ============================================================================
// 1. CONFIGURACIÓN DE LA UNIDAD (Grupo 3, vinculada al collar 0x0301)
// ============================================================================
const uint8_t  GRUPO_COLLAR_VINCULADO = 3;
const uint8_t  NUM_COLLAR_VINCULADO   = 1;
uint16_t       devIdVinculado         = PROTO_HACER_DEV_ID(GRUPO_COLLAR_VINCULADO, NUM_COLLAR_VINCULADO);

// Pines de alertas locales (ajustar si tu diagram.json usa otros)
const int PIN_LED    = 2;
const int PIN_BUZZER = 4;

// ============================================================================
// 2. PARÁMETROS DE RSSI CON HISTÉRESIS Y COLA DE COMANDOS
// ============================================================================
const int     UMBRAL_RSSI_DEBIL    = -105; // dBm: entra advertencia
const int     UMBRAL_RSSI_RECUPERA = -98;  // dBm: sale advertencia
const uint8_t MUESTRAS_RSSI        = 4;
const uint8_t LECTURAS_RSSI_DEBIL  = 3;

const uint8_t MAX_COLA_CMD         = 4;
const uint8_t MAX_REINTENTOS_CONT  = 3;

#ifdef RADIO_MODO_SIM_HEX
const unsigned long INTERVALO_REINTENTO_MS = 15000UL; // Margen para copiar/pegar en Wokwi
#else
const unsigned long INTERVALO_REINTENTO_MS = 1000UL;  // Consenso real (3 veces cada 1 s)
#endif

struct CmdPendiente {
  bool          esDeBle;
  uint16_t      bleCmdId;
  uint8_t       loraCmdId;
  uint8_t       cmdCode;
  uint8_t       plen;
  uint8_t       params[4];
  bool          esperandoAck;
  uint8_t       intentos;
  unsigned long tUltimoEnvioMs;
  unsigned long tEncoladoMs;
};

// ============================================================================
// 3. ESTADO INTERNO DE LA UNIDAD
// ============================================================================
// Anti-duplicados (últimos 4 SEQ + manejo de REINICIO)
uint16_t ultimosSeq[4]      = { 0, 0, 0, 0 };
uint8_t  cantSeqGuardados   = 0;
uint8_t  idxSeqCircular     = 0;
bool     tieneUltimoSeq     = false;
uint16_t ultimoSeqValido    = 0;
bool     enRafagaReinicio   = false;

// Estado del enlace y último reporte conocido del collar
bool          collarOnline          = false;
bool          huboTramaValida       = false;
bool          collarEscuchaContinua = true;
bool          collarModoAhorro      = false;
uint16_t      intervaloConocidoS    = 0; // 0 = todavía no configurado por comando
unsigned long tUltimaTramaOkMs      = 0;
bool          avisoDemoraEmitido    = false;
bool          alarmaPerdidaEnlace   = false;

// Últimos valores conocidos para reenviar a Ovenbird (incluso al pasar a offline)
bool     ultimaTieneUbicacion = false;
double   ultimaLat            = 0.0;
double   ultimaLon            = 0.0;
uint8_t  ultimaBateria        = BAT_DESCONOCIDA;
char     ultimaFwCollar[16]   = "";
float    ultimoHdop           = -1.0f;
uint8_t  ultimoFixBle         = 0;

// Estado RSSI suavizado con histéresis
int      histRssi[MUESTRAS_RSSI];
uint8_t  cantMuestrasRssi     = 0;
uint8_t  idxRssi              = 0;
uint8_t  consecRssiDebil      = 0;
bool     advertenciaRssi      = false;

// Cola FIFO de comandos pendientes
CmdPendiente  colaCmd[MAX_COLA_CMD];
uint8_t       cantColaCmd     = 0;
uint8_t       siguienteCmdId  = 1;

// Estado no bloqueante de alarmas (LED + buzzer)
unsigned long tUltimoParpadeoMs = 0;
bool          faseAlarma        = false;

// Buffers de trabajo
uint8_t bufTx[PROTO_MAX_LEN];
uint8_t bufRx[PROTO_MAX_LEN];

// ============================================================================
// 4. HELPERS (TIMEOUT OFFLINE, MAPEO BLE, ANTI-DUPLICADOS)
// ============================================================================
// Consenso §4.5: T_offline = max(2 * I + 30 s, 60 s), o 60 s / 360 s si no se conoce I
unsigned long calcularTimeoutOfflineMs() {
  if (intervaloConocidoS > 0) {
    unsigned long seg = 2UL * (unsigned long)intervaloConocidoS + 30UL;
    if (seg < 60UL) seg = 60UL;
    return seg * 1000UL;
  }
  return collarModoAhorro ? 360000UL : 60000UL;
}

uint8_t mapearFixLoraABle(uint8_t fixLora) {
  if (fixLora == FIX_2D) return 2;
  if (fixLora == FIX_3D) return 3;
  return 0;
}

void limpiarHistorialSeq() {
  cantSeqGuardados = 0;
  idxSeqCircular   = 0;
  tieneUltimoSeq   = false;
}

bool esSeqDuplicado(uint16_t seq) {
  for (uint8_t i = 0; i < cantSeqGuardados; i++) {
    if (ultimosSeq[i] == seq) return true;
  }
  return false;
}

void registrarSeq(uint16_t seq) {
  ultimosSeq[idxSeqCircular] = seq;
  idxSeqCircular = (idxSeqCircular + 1) % 4;
  if (cantSeqGuardados < 4) cantSeqGuardados++;
  ultimoSeqValido = seq;
  tieneUltimoSeq  = true;
}

void imprimirDevIdHex(uint16_t id) {
  char txt[7];
  snprintf(txt, sizeof(txt), "0x%04X", id);
  LOG_PRINT(txt);
}

// ============================================================================
// 5. EVALUACIÓN DE RSSI Y ACTUADORES NO BLOQUEANTES
// ============================================================================
void evaluarRssiConHisteresis(int rssiDbm) {
  histRssi[idxRssi] = rssiDbm;
  idxRssi = (idxRssi + 1) % MUESTRAS_RSSI;
  if (cantMuestrasRssi < MUESTRAS_RSSI) cantMuestrasRssi++;

  long suma = 0;
  for (uint8_t i = 0; i < cantMuestrasRssi; i++) suma += histRssi[i];
  int promedio = (int)(suma / cantMuestrasRssi);

  if (!advertenciaRssi) {
    if (promedio < UMBRAL_RSSI_DEBIL) {
      consecRssiDebil++;
      if (consecRssiDebil >= LECTURAS_RSSI_DEBIL) {
        advertenciaRssi = true;
        LOG_PRINT(F("[ADVERTENCIA] Collar alejandose (RSSI promedio: "));
        LOG_PRINT(promedio);
        LOG_PRINTLN(F(" dBm)."));
      }
    } else {
      consecRssiDebil = 0;
    }
  } else if (promedio > UMBRAL_RSSI_RECUPERA) {
    advertenciaRssi = false;
    consecRssiDebil = 0;
    LOG_PRINT(F("[SENAL OK] RSSI recuperado (promedio: "));
    LOG_PRINT(promedio);
    LOG_PRINTLN(F(" dBm)."));
  }
}

void actualizarActuadores(unsigned long ahoraMs) {
  if (alarmaPerdidaEnlace) {
    if (ahoraMs - tUltimoParpadeoMs >= 300UL) {
      tUltimoParpadeoMs = ahoraMs;
      faseAlarma = !faseAlarma;
      digitalWrite(PIN_LED, faseAlarma ? HIGH : LOW);
      if (faseAlarma) {
        tone(PIN_BUZZER, 1500);
      } else {
        noTone(PIN_BUZZER);
      }
    }
  } else if (advertenciaRssi) {
    // Advertencia preventiva de señal débil: LED fijo, sin buzzer
    digitalWrite(PIN_LED, HIGH);
    noTone(PIN_BUZZER);
  } else {
    digitalWrite(PIN_LED, LOW);
    noTone(PIN_BUZZER);
  }
}

// ============================================================================
// 6. COLA DE COMANDOS, VENTANA RX (CLASS A) Y REINTENTOS
// ============================================================================
void sacarFrenteCola() {
  if (cantColaCmd == 0) return;
  for (uint8_t i = 1; i < cantColaCmd; i++) {
    colaCmd[i - 1] = colaCmd[i];
  }
  cantColaCmd--;
}

void transmitirFrenteCola(unsigned long ahoraMs) {
  if (cantColaCmd == 0) return;
  CmdPendiente& c = colaCmd[0];

  TramaComando trama = {};
  trama.devId   = devIdVinculado;
  trama.cmdId   = c.loraCmdId;
  trama.cmdCode = c.cmdCode;
  trama.plen    = c.plen;
  if (c.plen > 0) memcpy(trama.params, c.params, c.plen);

  size_t len = protoEmpaquetarComando(trama, bufTx, sizeof(bufTx));
  if (len > 0) {
    c.esperandoAck   = true;
    c.intentos++;
    c.tUltimoEnvioMs = ahoraMs;

    LOG_PRINT(F("[CMD TX] cmdId="));
    LOG_PRINT(c.loraCmdId);
    LOG_PRINT(F(" code=0x"));
    LOG_PRINT_FMT(c.cmdCode, HEX);
    LOG_PRINT(F(" (intento "));
    LOG_PRINT(c.intentos);
    LOG_PRINTLN(F(")"));
    radioEnviar(bufTx, len);
  }
}

bool encolarComando(uint8_t cmdCode, const uint8_t* params, uint8_t plen,
                    bool esDeBle, uint16_t bleCmdId, unsigned long ahoraMs) {
  if (cantColaCmd >= MAX_COLA_CMD) {
    LOG_PRINTLN(F("[CMD] Cola llena (4/4). Comando rechazado por ocupado."));
    if (esDeBle) ovenbirdEnviarAckBle(bleCmdId, 1); // 1 = ocupado
    return false;
  }

  CmdPendiente& c = colaCmd[cantColaCmd++];
  memset(&c, 0, sizeof(c));
  c.esDeBle      = esDeBle;
  c.bleCmdId     = bleCmdId;
  c.loraCmdId    = siguienteCmdId++;
  c.cmdCode      = cmdCode;
  c.plen         = plen;
  if (plen > 0 && params != nullptr) memcpy(c.params, params, plen);
  c.esperandoAck = false;
  c.intentos     = 0;
  c.tEncoladoMs  = ahoraMs;

  if (cantColaCmd == 1 && collarEscuchaContinua) {
    transmitirFrenteCola(ahoraMs);
  } else if (!collarEscuchaContinua) {
    LOG_PRINTLN(F("[CMD] Collar con ahorro (ESCUCHA_CONTINUA=0): comando encolado hasta proxima telemetria."));
  }
  return true;
}

void gestionarColaComandos(unsigned long ahoraMs) {
  if (cantColaCmd == 0) return;
  CmdPendiente& c = colaCmd[0];

  if (collarEscuchaContinua) {
    if (!c.esperandoAck) {
      transmitirFrenteCola(ahoraMs);
      return;
    }
    if (ahoraMs - c.tUltimoEnvioMs >= INTERVALO_REINTENTO_MS) {
      if (c.intentos < MAX_REINTENTOS_CONT) {
        transmitirFrenteCola(ahoraMs);
      } else {
        LOG_PRINT(F("[CMD TIMEOUT] Sin ACK tras 3 intentos para cmdId="));
        LOG_PRINTLN(c.loraCmdId);
        if (c.esDeBle) {
          ovenbirdEnviarAckBle(c.bleCmdId, 3); // 3 = sin respuesta del collar
        } else {
          ovenbirdConfirmarComando(c.cmdCode, false);
        }
        sacarFrenteCola();
        if (cantColaCmd > 0) transmitirFrenteCola(ahoraMs);
      }
    }
  } else {
    if (c.esperandoAck && (ahoraMs - c.tUltimoEnvioMs >= 1000UL)) {
      c.esperandoAck = false;
      LOG_PRINTLN(F("[CMD] Ventana RX vencida sin ACK; se reintentara en la proxima telemetria."));
    }
    unsigned long ttlAhorroMs = calcularTimeoutOfflineMs();
    if (ahoraMs - c.tEncoladoMs >= ttlAhorroMs) {
      LOG_PRINTLN(F("[CMD TTL] Comando vencido esperando ventana RX."));
      if (c.esDeBle) {
        ovenbirdEnviarAckBle(c.bleCmdId, 3);
      } else {
        ovenbirdConfirmarComando(c.cmdCode, false);
      }
      sacarFrenteCola();
    }
  }
}

// ============================================================================
// 7. PROCESAMIENTO DE TRAMAS LORA ENTRANTES (TELEMETRÍA Y ACK)
// ============================================================================
void marcarCollarOnline(unsigned long ahoraMs) {
  if (alarmaPerdidaEnlace) {
    LOG_PRINTLN(F("[ENLACE] Conexion restablecida con el collar."));
  }
  huboTramaValida     = true;
  collarOnline        = true;
  alarmaPerdidaEnlace = false;
  avisoDemoraEmitido  = false;
  tUltimaTramaOkMs    = ahoraMs;
}

void procesarTelemetria(const TramaTelemetria& t, unsigned long ahoraMs) {
  // 1. Manejo de reinicio del collar (REINICIO=1 en las 3 primeras tramas)
  if (t.reinicio) {
    if (!enRafagaReinicio || (tieneUltimoSeq && t.seq < ultimoSeqValido)) {
      limpiarHistorialSeq();
      enRafagaReinicio = true;
      LOG_PRINTLN(F("[UNIDAD] Reinicio del collar detectado (REINICIO=1). Historial SEQ limpiado."));
    }
  } else {
    enRafagaReinicio = false;
  }

  // 2. Anti-duplicados (últimos 4 SEQ)
  if (esSeqDuplicado(t.seq)) {
    LOG_PRINT(F("[UNIDAD] Telemetria duplicada ignorada (Seq="));
    LOG_PRINT(t.seq);
    LOG_PRINTLN(F(")."));
    return;
  }

  // 3. Trazabilidad de pérdidas si SEQ salta más de 1
  if (tieneUltimoSeq) {
    uint16_t delta = (uint16_t)(t.seq - ultimoSeqValido);
    if (delta > 1 && delta < 1000) {
      LOG_PRINT(F("[UNIDAD] Perdida detectada: faltaron "));
      LOG_PRINT(delta - 1);
      LOG_PRINTLN(F(" telemetria(s)."));
    }
  }
  registrarSeq(t.seq);

  // 4. Actualizar estado de enlace y capacidades del collar
  marcarCollarOnline(ahoraMs);
  collarEscuchaContinua = t.escuchaContinua;
  collarModoAhorro      = t.modoAhorro;

  int   rssi = radioUltimoRssi();
  float snr  = radioUltimoSnr();

  LOG_PRINT(F("[RX TEL] ID:"));
  imprimirDevIdHex(t.devId);
  LOG_PRINT(F(" Seq:"));
  LOG_PRINT(t.seq);
  LOG_PRINT(F(" Fix:"));
  LOG_PRINT(t.fix);
  LOG_PRINT(F(" Bat:"));
  LOG_PRINT(t.bateria);
  LOG_PRINT(F("% Age:"));
  LOG_PRINT(t.fixAge);
  LOG_PRINT(F("s RSSI:"));
  LOG_PRINT(rssi);
  if (t.tieneFwVersion) {
    LOG_PRINT(F(" FW:"));
    LOG_PRINT(t.fwMajor); LOG_PRINT(F("."));
    LOG_PRINT(t.fwMinor); LOG_PRINT(F("."));
    LOG_PRINT(t.fwPatch);
  }
  if (t.tieneGpsQuality) {
    LOG_PRINT(F(" Sats:"));
    LOG_PRINT(t.gpsSats);
  }
  LOG_PRINTLN(F(""));

  // 5. Evaluar RSSI y preparar posición para Ovenbird (zonas evaluadas en Backend)
  evaluarRssiConHisteresis(rssi);

  ultimaBateria = t.bateria;
  ultimoFixBle  = mapearFixLoraABle(t.fix);
  ultimoHdop    = (t.tieneGpsQuality && t.gpsHdopX100 != HDOP_DESCONOCIDO)
                  ? ((float)t.gpsHdopX100 / 100.0f)
                  : -1.0f;

  if (t.fix != FIX_NONE) {
    ultimaTieneUbicacion = true;
    ultimaLat = (double)t.latE6 / 1000000.0;
    ultimaLon = (double)t.lonE6 / 1000000.0;
  } else {
    ultimaTieneUbicacion = false;
    LOG_PRINTLN(F("[GPS] Sin fix valido (FIX=none)."));
  }

  if (t.tieneFwVersion) {
    snprintf(ultimaFwCollar, sizeof(ultimaFwCollar), "%u.%u.%u", t.fwMajor, t.fwMinor, t.fwPatch);
  }

  // 6. Si el collar duerme la radio (ESCUCHA_CONTINUA=0), responder ANTES del HTTP (< 100 ms)
  if (!collarEscuchaContinua && cantColaCmd > 0 && !colaCmd[0].esperandoAck) {
    transmitirFrenteCola(ahoraMs);
  }

  // 7. Publicar al adaptador Ovenbird (con fixAge y fwVersion del collar)
  ReporteOvenbird rep;
  rep.tieneUbicacion = ultimaTieneUbicacion;
  rep.lat            = ultimaLat;
  rep.lon            = ultimaLon;
  rep.batteryPct     = ultimaBateria;
  rep.linkRssiDbm    = rssi;
  rep.linkSnrDb      = snr;
  rep.collarOnline   = true;
  rep.hdop           = ultimoHdop;
  rep.fix            = ultimoFixBle;
  rep.ts             = 0;
  rep.fixAgeS        = (t.fix != FIX_NONE) ? t.fixAge : 0;
  rep.fwVersion      = (ultimaFwCollar[0] != '\0') ? ultimaFwCollar : nullptr;
  ovenbirdReportar(rep);
}

void procesarAck(const TramaAck& ack, unsigned long ahoraMs) {
  marcarCollarOnline(ahoraMs);

  LOG_PRINT(F("[RX ACK] cmdId="));
  LOG_PRINT(ack.cmdId);
  LOG_PRINT(F(" code=0x"));
  LOG_PRINT_FMT(ack.cmdCode, HEX);
  LOG_PRINT(F(" res="));
  LOG_PRINTLN(ack.result);

  if (cantColaCmd == 0 || colaCmd[0].loraCmdId != ack.cmdId) {
    LOG_PRINTLN(F("[UNIDAD] ACK recibido sin comando pendiente coincidente (ignorado)."));
    return;
  }

  CmdPendiente c = colaCmd[0];

  // Si confirmó SET_INTERVAL, adaptar T_offline al nuevo intervalo
  if (ack.result == ACK_OK && c.cmdCode == CMD_SET_INTERVAL && c.plen == 2) {
    intervaloConocidoS = protoLeerU16(c.params, 0);
    LOG_PRINT(F("[UNIDAD] Intervalo confirmado: "));
    LOG_PRINT(intervaloConocidoS);
    LOG_PRINT(F(" s | Nuevo T_offline: "));
    LOG_PRINT(calcularTimeoutOfflineMs() / 1000UL);
    LOG_PRINTLN(F(" s."));
  }

  uint8_t resBle = 0;
  if (ack.result == ACK_OK) {
    resBle = 0;
  } else if (ack.result == ACK_UNSUPPORTED || ack.result == ACK_INVALID_PARAM) {
    resBle = 2;
  } else {
    resBle = 3;
  }

  if (c.esDeBle) {
    ovenbirdEnviarAckBle(c.bleCmdId, resBle);
  } else {
    ovenbirdConfirmarComando(ack.cmdCode, ack.result == ACK_OK);
  }

  sacarFrenteCola();
  if (cantColaCmd > 0) {
    transmitirFrenteCola(ahoraMs);
  }
}

// ============================================================================
// 8. SUPERVISIÓN DE PÉRDIDA DE ENLACE (CONSENSO §4.5)
// ============================================================================
void supervisarEnlace(unsigned long ahoraMs) {
  if (!huboTramaValida || alarmaPerdidaEnlace) return;

  unsigned long elapsedMs  = ahoraMs - tUltimaTramaOkMs;
  unsigned long tOfflineMs = calcularTimeoutOfflineMs();
  unsigned long tDemoraMs  = tOfflineMs / 2UL;

  if (!avisoDemoraEmitido && elapsedMs >= tDemoraMs && elapsedMs < tOfflineMs) {
    avisoDemoraEmitido = true;
    LOG_PRINT(F("[ENLACE] Demora detectada ("));
    LOG_PRINT(elapsedMs / 1000UL);
    LOG_PRINTLN(F(" s sin tramas). Tolerando corte breve sin sonar alarma..."));
  }

  if (elapsedMs >= tOfflineMs) {
    collarOnline        = false;
    alarmaPerdidaEnlace = true;
    LOG_PRINT(F("[ALERTA] PERDIDA DE ENLACE CON EL COLLAR (T_offline="));
    LOG_PRINT(tOfflineMs / 1000UL);
    LOG_PRINTLN(F(" s)!"));

    ReporteOvenbird rep;
    rep.tieneUbicacion = ultimaTieneUbicacion;
    rep.lat            = ultimaLat;
    rep.lon            = ultimaLon;
    rep.batteryPct     = ultimaBateria;
    rep.linkRssiDbm    = radioUltimoRssi();
    rep.linkSnrDb      = radioUltimoSnr();
    rep.collarOnline   = false;
    rep.hdop           = ultimoHdop;
    rep.fix            = ultimoFixBle;
    rep.ts             = 0;
    ovenbirdReportar(rep);
  }
}

// ============================================================================
// 9. ATAJOS DE SIMULACIÓN EN WOKWI (RSSI:, APP:, BLE:)
// ============================================================================
bool parsearHexLinea(const char* txt, uint8_t* out, size_t maxLen, size_t& outLen) {
  outLen = 0;
  int8_t hi = -1;
  while (*txt != '\0') {
    if (*txt == ' ' || *txt == '\t' || *txt == ':' || *txt == '-') {
      txt++;
      continue;
    }
    int8_t nib = radioHexNibble(*txt);
    if (nib < 0) return false;
    if (hi < 0) {
      hi = nib;
    } else {
      if (outLen >= maxLen) return false;
      out[outLen++] = (uint8_t)((hi << 4) | nib);
      hi = -1;
    }
    txt++;
  }
  return (hi < 0 && outLen > 0);
}

void procesarAtajoConsola(const char* linea, unsigned long ahoraMs) {
  if (strncmp(linea, "RSSI:", 5) == 0) {
    int nuevoRssi = atoi(linea + 5);
    radioSetSimSenal(nuevoRssi, radioUltimoSnr());
    LOG_PRINT(F("[SIM] RSSI simulado ajustado a "));
    LOG_PRINT(nuevoRssi);
    LOG_PRINTLN(F(" dBm."));
    return;
  }

  if (strncmp(linea, "APP:FIND,", 9) == 0) {
    int seg = atoi(linea + 9);
    if (seg < 0 || seg > 60) {
      LOG_PRINTLN(F("[APP] FIND_ME fuera de rango (0..60 s)."));
      return;
    }
    uint8_t p = (uint8_t)seg;
    encolarComando(CMD_FIND_ME, &p, 1, false, 0, ahoraMs);
    return;
  }

  if (strncmp(linea, "APP:INT,", 8) == 0) {
    long seg = atol(linea + 8);
    if (seg < 5 || seg > 3600) {
      LOG_PRINTLN(F("[APP] SET_INTERVAL fuera de rango (5..3600 s)."));
      return;
    }
    uint8_t p[2];
    protoEscribirU16(p, 0, (uint16_t)seg);
    encolarComando(CMD_SET_INTERVAL, p, 2, false, 0, ahoraMs);
    return;
  }

  if (strcmp(linea, "APP:REQ") == 0) {
    encolarComando(CMD_REQUEST_TELEMETRY, nullptr, 0, false, 0, ahoraMs);
    return;
  }

  if (strncmp(linea, "BLE:", 4) == 0) {
    uint8_t raw[8];
    size_t len = 0;
    ob_command_t bleCmd;
    if (!parsearHexLinea(linea + 4, raw, sizeof(raw), len) || !bleParsearCommand(raw, len, bleCmd)) {
      LOG_PRINTLN(F("[BLE SIM] Formato COMMAND invalido (se esperan 5 bytes HEX)."));
      return;
    }

    LOG_PRINT(F("[BLE SIM CMD RX] cmd_id="));
    LOG_PRINT(bleCmd.cmd_id);
    LOG_PRINT(F(" opcode="));
    LOG_PRINT(bleCmd.opcode);
    LOG_PRINT(F(" arg="));
    LOG_PRINTLN(bleCmd.arg);

    if (bleCmd.opcode == OB_OPCODE_FIND_ME) {
      if (bleCmd.arg > 60) {
        ovenbirdEnviarAckBle(bleCmd.cmd_id, 2);
        return;
      }
      uint8_t p = (uint8_t)bleCmd.arg;
      encolarComando(CMD_FIND_ME, &p, 1, true, bleCmd.cmd_id, ahoraMs);
    } else if (bleCmd.opcode == OB_OPCODE_SET_INTERVAL) {
      if (bleCmd.arg < 5 || bleCmd.arg > 3600) {
        ovenbirdEnviarAckBle(bleCmd.cmd_id, 2);
        return;
      }
      uint8_t p[2];
      protoEscribirU16(p, 0, bleCmd.arg);
      encolarComando(CMD_SET_INTERVAL, p, 2, true, bleCmd.cmd_id, ahoraMs);
    } else {
      ovenbirdEnviarAckBle(bleCmd.cmd_id, 2);
    }
    return;
  }

  if (strncmp(linea, "PAIR:", 5) == 0) {
    const char* codigo = linea + 5;
    while (*codigo == ' ') codigo++;
    if (codigo[0] == '\0') {
      LOG_PRINTLN(F("[PAIR] Usa PAIR:CODIGO (ej: PAIR:ABCD-1234)."));
      return;
    }
    obEmparejarConCodigo(codigo, true);
    return;
  }

  if (strncmp(linea, "TOKEN:", 6) == 0) {
    const char* tok = linea + 6;
    while (*tok == ' ') tok++;
    if (tok[0] == '\0') {
      LOG_PRINTLN(F("[TOKEN] Usa TOKEN:tu_bridge_token"));
      return;
    }
    strncpy(obTokenActivo, tok, sizeof(obTokenActivo) - 1);
    obTokenActivo[sizeof(obTokenActivo) - 1] = '\0';
    obSeqNube = 0;
    LOG_PRINTLN(F("[TOKEN] bridgeToken actualizado "));
    return;
  }

}

// ============================================================================
// 10. SETUP Y LOOP PRINCIPAL
// ============================================================================
void setup() {
  pinMode(PIN_LED, OUTPUT);
  pinMode(PIN_BUZZER, OUTPUT);
  digitalWrite(PIN_LED, LOW);
  noTone(PIN_BUZZER);

  radioIniciar();

  LOG_PRINT(F("=== UNIDAD DEL USUARIO INICIADA (ESP32 - Grupo 3 | Vinculada a "));
  imprimirDevIdHex(devIdVinculado);
  LOG_PRINTLN(F(") ==="));

  protoEjecutarAutotest();
  ovenbirdIniciar();

  LOG_PRINTLN(F("[ATAJOS WOKWI] PAIR:<cod> | TOKEN:<tok> | RSSI:-120 | APP:FIND,10 | APP:INT,15 | APP:REQ | BLE:07 00 01 0A 00"));
}

void loop() {
  unsigned long ahora = millis();

  ovenbirdLoop();

  size_t rxLen = radioRecibir(bufRx, sizeof(bufRx));
  if (rxLen > 0) {
    uint8_t tipo = 0;
    if (protoValidarBase(bufRx, rxLen, devIdVinculado, &tipo)) {
      if (tipo == TIPO_TELEMETRIA) {
        TramaTelemetria t;
        if (protoDesempaquetarTelemetria(bufRx, rxLen, devIdVinculado, t)) {
          procesarTelemetria(t, ahora);
        } else {
          LOG_PRINTLN(F("[PROTOCOLO] Telemetria rechazada (cuerpo o TLV invalido)."));
        }
      } else if (tipo == TIPO_ACK) {
        TramaAck ack;
        if (protoDesempaquetarAck(bufRx, rxLen, devIdVinculado, ack)) {
          procesarAck(ack, ahora);
        } else {
          LOG_PRINTLN(F("[PROTOCOLO] ACK rechazado (largo distinto de 12 B)."));
        }
      } else {
        LOG_PRINTLN(F("[UNIDAD] Trama tipo COMANDO ignorada en la Unidad."));
      }
    } else {
      LOG_PRINTLN(F("[PROTOCOLO] Trama descartada (SYNC, VER, LEN, CRC-16 o DEV_ID ajeno)."));
    }
  }

  if (radioHayAtajo()) {
    char linea[96];
    if (radioLeerAtajo(linea, sizeof(linea))) {
      procesarAtajoConsola(linea, ahora);
    }
  }

  gestionarColaComandos(ahora);
  supervisarEnlace(ahora);
  actualizarActuadores(ahora);
}