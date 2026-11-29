#include <Arduino.h>
#include <TinyGPS++.h>
#include "protocolo.h"
#include "radio.h"

// ============================================================================
// CONFIGURACIÓN DEL COLLAR (Grupo 3, Collar 1 -> 0x0301)
// ============================================================================
const uint8_t  GRUPO_ID        = 3;
const uint8_t  COLLAR_NUM      = 1;
const uint16_t DEV_ID_COLLAR   = PROTO_HACER_DEV_ID(GRUPO_ID, COLLAR_NUM);

const uint8_t  FW_MAJOR        = 1;
const uint8_t  FW_MINOR        = 0;
const uint8_t  FW_PATCH        = 0;

// Pines de actuadores (ajustar si tu diagram.json usa otros pines)
const int PIN_LED    = 7;
const int PIN_BUZZER = 8;

// Intervalo inicial de reporte (5..3600 s)
unsigned long intervaloReporteMs = 5000UL;

// ============================================================================
// SIMULACIÓN DE RUTA NMEA EN MAR DEL PLATA (pasa por TinyGPS++)
// ============================================================================
struct PuntoRutaNmea {
  const char* latNmea; // DDMM.MMMM (Sur)
  const char* lonNmea; // DDDMM.MMMM (Oeste)
  bool        conFix;
};

// Ruta de prueba para Variante 3:
// 0-1: adentro de Casa (-38.0055, -57.5426) | 2-4: afuera (~390 m) | 5: vuelve a Casa
const PuntoRutaNmea RUTA_MDP[] = {
  { "3800.3300", "05732.5560", true }, // -38.0055, -57.5426 (Casa)
  { "3800.3360", "05732.5560", true }, // -38.0056, -57.5426 (Casa)
  { "3800.5400", "05732.5560", true }, // -38.0090, -57.5426 (Afuera 1/3)
  { "3800.5460", "05732.5560", true }, // -38.0091, -57.5426 (Afuera 2/3)
  { "3800.5520", "05732.5560", true }, // -38.0092, -57.5426 (Afuera 3/3)
  { "3800.3300", "05732.5560", true }  // -38.0055, -57.5426 (Vuelve a Casa)
};
const size_t CANT_PUNTOS_RUTA = sizeof(RUTA_MDP) / sizeof(RUTA_MDP[0]);

TinyGPSPlus gps;
size_t indiceRuta = 0;

// ============================================================================
// ESTADO INTERNO DEL COLLAR
// ============================================================================
uint16_t      seqActual               = 0;
uint8_t       tramasReinicioRestantes = 3;   // REINICIO=1 en las primeras 3 tramas
uint8_t       bateriaPct              = 100;

bool          huboFixAlgunaVez        = false;
uint8_t       ultimoFixTipo           = FIX_NONE;
int32_t       ultimaLatE6             = 0;
int32_t       ultimaLonE6             = 0;
unsigned long tUltimoFixValidoMs      = 0;

unsigned long tUltimoEnvioMs          = 0;

// Estado no bloqueante de FIND_ME (buzzer + LED)
bool          findMeActivo            = false;
unsigned long tFinFindMeMs            = 0;
unsigned long tUltimoParpadeoMs       = 0;
bool          estadoBuzzerLed         = false;

// Memoria de idempotencia (último comando ejecutado)
bool    hayUltimoCmd     = false;
uint8_t ultimoCmdId      = 0;
uint8_t ultimoCmdCode    = 0;
uint8_t ultimoCmdResult  = ACK_OK;

// Buffers de trabajo (sin asignación dinámica)
uint8_t bufTx[PROTO_MAX_LEN];
uint8_t bufRx[PROTO_MAX_LEN];

// ============================================================================
// GENERACIÓN Y PARSEO DE SENTENCIAS NMEA REALES CON TinyGPS++
// ============================================================================
void alimentarSentenciaNmea(const char* cuerpoSinPesos) {
  uint8_t chk = 0;
  gps.encode('$');
  for (const char* p = cuerpoSinPesos; *p != '\0'; p++) {
    chk ^= (uint8_t)(*p);
    gps.encode(*p);
  }
  gps.encode('*');
  const char hexDigits[] = "0123456789ABCDEF";
  gps.encode(hexDigits[(chk >> 4) & 0x0F]);
  gps.encode(hexDigits[chk & 0x0F]);
  gps.encode('\r');
  gps.encode('\n');
}

int32_t rawDegreesAE6(const RawDegrees& d) {
  int32_t val = (int32_t)d.deg * 1000000L + (int32_t)((d.billionths + 500UL) / 1000UL);
  return d.negative ? -val : val;
}

void actualizarGpsDesdeRuta(unsigned long ahoraMs) {
  const PuntoRutaNmea& pt = RUTA_MDP[indiceRuta];
  indiceRuta = (indiceRuta + 1) % CANT_PUNTOS_RUTA;

  char sentencia[84];
  if (pt.conFix) {
    snprintf(sentencia, sizeof(sentencia),
             "GPRMC,120000.00,A,%s,S,%s,W,0.5,0.0,221126,,,A",
             pt.latNmea, pt.lonNmea);
    alimentarSentenciaNmea(sentencia);

    snprintf(sentencia, sizeof(sentencia),
             "GPGGA,120000.00,%s,S,%s,W,1,08,1.2,10.0,M,0.0,M,,",
             pt.latNmea, pt.lonNmea);
    alimentarSentenciaNmea(sentencia);

    if (gps.location.isValid() && gps.location.isUpdated()) {
      huboFixAlgunaVez   = true;
      ultimoFixTipo      = FIX_3D;
      ultimaLatE6        = rawDegreesAE6(gps.location.rawLat());
      ultimaLonE6        = rawDegreesAE6(gps.location.rawLng());
      tUltimoFixValidoMs = ahoraMs;
    }
  } else {
    alimentarSentenciaNmea("GPRMC,120000.00,V,,,,,0.0,0.0,221126,,,N");
    alimentarSentenciaNmea("GPGGA,120000.00,,,,,0,00,99.9,,,,,,");
    ultimoFixTipo = FIX_NONE;
  }
}

// ============================================================================
// ENVÍO DE TELEMETRÍA Y ACK
// ============================================================================
void enviarTelemetria(bool forzarFwVersion, unsigned long ahoraMs) {
  TramaTelemetria t = {};
  t.devId           = DEV_ID_COLLAR;
  t.seq             = seqActual++;
  t.escuchaContinua = true;
  t.modoAhorro      = false;
  t.reinicio        = (tramasReinicioRestantes > 0);
  t.bateria         = bateriaPct;

  if (huboFixAlgunaVez && ultimoFixTipo != FIX_NONE) {
    t.fix   = ultimoFixTipo;
    t.latE6 = ultimaLatE6;
    t.lonE6 = ultimaLonE6;
    unsigned long edadS = (ahoraMs - tUltimoFixValidoMs) / 1000UL;
    t.fixAge = (edadS > 65535UL) ? 65535 : (uint16_t)edadS;
  } else {
    t.fix    = FIX_NONE;
    t.latE6  = 0;
    t.lonE6  = 0;
    t.fixAge = FIX_AGE_DESCONOCIDA;
  }

  // Consenso: TLV FW_VERSION obligatorio cuando REINICIO=1 y en REQUEST_TELEMETRY
  if (t.reinicio || forzarFwVersion) {
    t.tieneFwVersion = true;
    t.fwMajor = FW_MAJOR;
    t.fwMinor = FW_MINOR;
    t.fwPatch = FW_PATCH;
  }

  if (tramasReinicioRestantes > 0) {
    tramasReinicioRestantes--;
  }

  size_t len = protoEmpaquetarTelemetria(t, bufTx, sizeof(bufTx));
  if (len > 0) {
    LOG_PRINT(F("[GPS] Seq:"));
    LOG_PRINT(t.seq);
    LOG_PRINT(F(" Fix:"));
    LOG_PRINT(t.fix);
    LOG_PRINT(F(" LatE6:"));
    LOG_PRINT(t.latE6);
    LOG_PRINT(F(" LonE6:"));
    LOG_PRINT(t.lonE6);
    LOG_PRINT(F(" Bat:"));
    LOG_PRINT(t.bateria);
    LOG_PRINT(F("%"));
    if (t.reinicio) LOG_PRINT(F(" [REINICIO+FW]"));
    LOG_PRINTLN(F(""));
    radioEnviar(bufTx, len);
  }

  // Descarga simulada suave
  if (seqActual > 0 && (seqActual % 10 == 0) && bateriaPct > 5) {
    bateriaPct--;
  }
}

void enviarAck(uint8_t cmdId, uint8_t cmdCode, uint8_t result) {
  TramaAck a = { DEV_ID_COLLAR, cmdId, cmdCode, result };
  size_t len = protoEmpaquetarAck(a, bufTx, sizeof(bufTx));
  if (len > 0) {
    LOG_PRINT(F("[ACK TX] cmdId="));
    LOG_PRINT(cmdId);
    LOG_PRINT(F(" code=0x"));
    LOG_PRINT_FMT(cmdCode, HEX);
    LOG_PRINT(F(" res="));
    LOG_PRINTLN(result);
    radioEnviar(bufTx, len);
  }
}

// ============================================================================
// ACTUADORES NO BLOQUEANTES (FIND_ME)
// ============================================================================
void apagarFindMe() {
  findMeActivo    = false;
  estadoBuzzerLed = false;
  digitalWrite(PIN_LED, LOW);
  noTone(PIN_BUZZER);
}

void iniciarFindMe(uint8_t segundos, unsigned long ahoraMs) {
  if (segundos == 0) {
    apagarFindMe();
    LOG_PRINTLN(F("[FIND_ME] Apagado por comando."));
    return;
  }
  findMeActivo      = true;
  tFinFindMeMs      = ahoraMs + ((unsigned long)segundos * 1000UL);
  tUltimoParpadeoMs = ahoraMs;
  estadoBuzzerLed   = true;
  digitalWrite(PIN_LED, HIGH);
  tone(PIN_BUZZER, 2000);
  LOG_PRINT(F("[FIND_ME] Activado por "));
  LOG_PRINT(segundos);
  LOG_PRINTLN(F(" s."));
}

void actualizarFindMe(unsigned long ahoraMs) {
  if (!findMeActivo) return;

  if ((long)(ahoraMs - tFinFindMeMs) >= 0) {
    apagarFindMe();
    LOG_PRINTLN(F("[FIND_ME] Auto-apagado al vencer tiempo."));
    return;
  }

  // Pulso cada 250 ms sin usar delay()
  if (ahoraMs - tUltimoParpadeoMs >= 250UL) {
    tUltimoParpadeoMs = ahoraMs;
    estadoBuzzerLed = !estadoBuzzerLed;
    digitalWrite(PIN_LED, estadoBuzzerLed ? HIGH : LOW);
    if (estadoBuzzerLed) {
      tone(PIN_BUZZER, 2000);
    } else {
      noTone(PIN_BUZZER);
    }
  }
}

// ============================================================================
// PROCESAMIENTO DE COMANDOS ENTRANTES (CON IDEMPOTENCIA)
// ============================================================================
void procesarComando(const TramaComando& cmd, unsigned long ahoraMs) {
  // Idempotencia: si repite el mismo CMD_ID, reenvía ACK guardado sin re-ejecutar
  if (hayUltimoCmd && cmd.cmdId == ultimoCmdId) {
    LOG_PRINT(F("[CMD] Reintento detectado (cmdId="));
    LOG_PRINT(cmd.cmdId);
    LOG_PRINTLN(F("). Reenviando ACK guardado."));
    enviarAck(ultimoCmdId, ultimoCmdCode, ultimoCmdResult);
    return;
  }

  uint8_t resultado = ACK_OK;
  bool dispararTelemetria = false;

  switch (cmd.cmdCode) {
    case CMD_SET_INTERVAL: {
      if (cmd.plen != 2) {
        resultado = ACK_INVALID_PARAM;
      } else {
        uint16_t seg = protoLeerU16(cmd.params, 0);
        if (seg < 5 || seg > 3600) {
          resultado = ACK_INVALID_PARAM;
        } else {
          intervaloReporteMs = (unsigned long)seg * 1000UL;
          LOG_PRINT(F("[CMD] Nuevo intervalo: "));
          LOG_PRINT(seg);
          LOG_PRINTLN(F(" s."));
        }
      }
      break;
    }

    case CMD_FIND_ME: {
      if (cmd.plen != 1) {
        resultado = ACK_INVALID_PARAM;
      } else {
        uint8_t seg = cmd.params[0];
        if (seg > 60) {
          resultado = ACK_INVALID_PARAM;
        } else {
          iniciarFindMe(seg, ahoraMs);
        }
      }
      break;
    }

    case CMD_REQUEST_TELEMETRY: {
      if (cmd.plen != 0) {
        resultado = ACK_INVALID_PARAM;
      } else {
        dispararTelemetria = true;
      }
      break;
    }

    default:
      resultado = ACK_UNSUPPORTED;
      break;
  }

  hayUltimoCmd    = true;
  ultimoCmdId     = cmd.cmdId;
  ultimoCmdCode   = cmd.cmdCode;
  ultimoCmdResult = resultado;

  // Confirmar siempre (incluso UNSUPPORTED o INVALID_PARAM)
  enviarAck(cmd.cmdId, cmd.cmdCode, resultado);

  if (dispararTelemetria) {
    actualizarGpsDesdeRuta(ahoraMs);
    enviarTelemetria(true, ahoraMs);
    tUltimoEnvioMs = ahoraMs;
  }
}

// ============================================================================
// SETUP Y LOOP PRINCIPAL
// ============================================================================
void setup() {
  pinMode(PIN_LED, OUTPUT);
  pinMode(PIN_BUZZER, OUTPUT);
  apagarFindMe();

  radioIniciar();

  LOG_PRINT(F("=== COLLAR INICIADO (Grupo "));
  LOG_PRINT(GRUPO_ID);
  LOG_PRINT(F(" | DEV_ID 0x0"));
  LOG_PRINT_FMT(DEV_ID_COLLAR, HEX);
  LOG_PRINTLN(F(") ==="));

  // Primera lectura y envío inmediato al arrancar (Seq 0, REINICIO=1 + FW_VERSION)
  unsigned long ahora = millis();
  actualizarGpsDesdeRuta(ahora);
  enviarTelemetria(false, ahora);
  tUltimoEnvioMs = ahora;
}

void loop() {
  unsigned long ahora = millis();

  // 1. Mantener temporizador de FIND_ME sin bloquear
  actualizarFindMe(ahora);

  // 2. Atender tramas entrantes (solo comandos destinados a nuestro DEV_ID)
  size_t rxLen = radioRecibir(bufRx, sizeof(bufRx));
  if (rxLen > 0) {
    TramaComando cmd;
    if (protoDesempaquetarComando(bufRx, rxLen, DEV_ID_COLLAR, cmd)) {
      procesarComando(cmd, ahora);
    } else {
      LOG_PRINTLN(F("[COLLAR] Trama descartada (CRC, formato o DEV_ID ajeno)."));
    }
  }

  // 3. Envío periódico de telemetría
  if (ahora - tUltimoEnvioMs >= intervaloReporteMs) {
    tUltimoEnvioMs = ahora;
    actualizarGpsDesdeRuta(ahora);
    enviarTelemetria(false, ahora);
  }
}