# Sistema IoT de Seguimiento de Mascotas

Trabajo Práctico Final de Sistemas Distribuidos.
**Grupo 3 - Variante: Pérdida de enlace y zonas (`link-loss-zones`).**

Aplicación distribuida para el seguimiento en tiempo real de mascotas sobre **Ovenbird IoT Cloud**, implementando el contrato de interoperabilidad v1 entre frontend y backend.

## Variante asignada: pérdida de enlace y zonas

Además de la funcionalidad base común a todos los grupos (cuentas de usuario, ABM de mascotas, emparejamiento de collares y mapa en vivo), el sistema incorpora:

- **Zonas seguras circulares:** cada mascota puede tener una o más geocercas activas definidas por centro y radio, dibujadas y editables sobre el mapa.
- **Detección de salida de zona sin falsas alarmas:** se evalúa la distancia geodésica (Haversine) ante cada lectura GPS válida. Se requieren 2 lecturas consecutivas fuera de todas las zonas activas para generar una alerta `ZONE_EXIT`, y un reingreso con 10% de histéresis hacia el interior del radio para resolverla sin rebotes en el borde.
- **Detección de pérdida de enlace:** se genera una alerta `LINK_LOSS` cuando se pierde el enlace LoRa entre el collar y la unidad (`collar_online = false`), o cuando la unidad queda desconectada de la nube (`device.offline`) durante más de 30 segundos (tiempo de gracia para ignorar microcortes).
- **Alertas en tiempo real:** el historial y los eventos en vivo llegan al portal web mediante Server-Sent Events (`/api/v1/alerts/stream`) y se pueden marcar como reconocidas.

## Arquitectura

![Diagrama de arquitectura del sistema](./docs/arquitectura.jpg)

El sistema se divide en cinco componentes conectados a través de Ovenbird IoT Cloud:

| Componente | Responsabilidad |
| --- | --- |
| Collar (Arduino Nano + GPS + LoRa) | Obtiene la ubicación periódica, atiende comandos y reporta por LoRa a la unidad. |
| Unidad del usuario (ESP32 + LoRa + BLE) | Recibe tramas del collar, detecta pérdida de enlace LoRa y expone los datos por BLE. |
| App móvil Ovenbird Smart + Ovenbird IoT Cloud | Vincula la unidad, ingesta los datos en la nube y provee la API REST, eventos SSE y tokens de embebido. |
| Backend (`backend/`) | API REST + SSE en NestJS 10 con TypeORM y SQLite. Gestiona usuarios, mascotas, zonas, alertas, monitoreo en vivo y la comunicación con `@ovenbird/node`. |
| Frontend (`frontend/`) | Portal web en Next.js 16 + React 19. Consume la API REST/SSE del backend y embebe el mapa y estado en vivo mediante `@ovenbird/react`. |

Flujo principal de datos: `Collar -> Unidad (LoRa) -> Ovenbird Smart (BLE) -> Ovenbird IoT Cloud (HTTPS) -> Backend NestJS (REST + SSE) -> Frontend Next.js`. El mapa del frontend consulta directamente a Ovenbird usando un token temporal emitido por el backend, sin conocer nunca las credenciales del integrador.

### Estructura del repositorio

- `firmware/collar/`: firmware del collar (Arduino Nano, GPS NMEA, protocolo LoRa v1 y simulación Wokwi).
- `firmware/unidad/`: firmware de la unidad del usuario (ESP32, protocolo LoRa v1, perfil BLE v1 e ingesta HTTPS hacia Ovenbird).
- `backend/`: API NestJS, persistencia SQLite, motor de monitoreo de zonas/enlace y pruebas con Jest.
- `frontend/`: aplicación web Next.js, formularios validados, mapa interactivo y panel de alertas.
- `docs/`: diagrama de arquitectura del sistema.
- `Acuerdo de interoperabilidad.pdf`: especificación común acordada entre grupos.
- `.github/workflows/ci.yml`: integración continua (lint, tests y build de backend y frontend).

## Cómo ejecutar en local

Requisitos: **Node.js 20+** y **npm**.

### 1. Backend (puerto 3001)

```bash
cd backend
cp .env.example .env
npm install
npm run start:dev
```

Completar en `backend/.env` un `JWT_SECRET` de al menos 32 caracteres y las credenciales del proyecto de Ovenbird (`OVENBIRD_CLIENT_ID` y `OVENBIRD_CLIENT_SECRET`). La base SQLite (`./data/iot-pets.db`) se crea automáticamente al iniciar.

- API base: `http://localhost:3001/api/v1`
- Documentación Swagger: `http://localhost:3001/api/docs` (JSON en `/api/docs-json`)

### 2. Frontend (puerto 3000)

```bash
cd frontend
cp .env.example .env.local
npm install
npm run dev
```

Abrir `http://localhost:3000`. El origen `http://localhost:3000` debe estar habilitado en los orígenes permitidos del proyecto de Ovenbird para que funcione el mapa embebido.

### 3. Pruebas y verificaciones

```bash
# Backend
cd backend
npm run lint
npm test
npm run test:e2e

# Frontend
cd frontend
npm run lint
npm run typecheck
npm run build
```

## Variables de entorno

### Backend (`backend/.env.example`)

| Variable | Descripción | Valor por defecto |
| --- | --- | --- |
| `PORT` | Puerto HTTP del servidor | `3001` |
| `DATABASE_PATH` | Archivo de base de datos SQLite | `./data/iot-pets.db` |
| `JWT_SECRET` | Clave secreta para firmar tokens JWT (mín. 32 bytes) | — |
| `JWT_EXPIRES_IN_SECONDS` | Vigencia del JWT en segundos | `86400` |
| `JWT_ISSUER` | Claim `iss` del JWT | `iot-pets-backend` |
| `JWT_AUDIENCE` | Claim `aud` del JWT | `iot-pets-web` |
| `THROTTLE_TTL_MS` | Ventana de rate limiting en ms | `60000` |
| `THROTTLE_LIMIT` | Máximo de requests por IP por ventana | `120` |
| `OVENBIRD_URL` | URL base de Ovenbird IoT Cloud | `https://iotplatform.ovenbirdconsulting.com.ar` |
| `OVENBIRD_CLIENT_ID` | Identificador de integrador en Ovenbird | — |
| `OVENBIRD_CLIENT_SECRET` | Secreto de integrador en Ovenbird (solo backend) | — |
| `OVENBIRD_EVENTS_ENABLED` | Habilita la suscripción SSE a eventos de Ovenbird | `true` |
| `ZONE_CONSECUTIVE_OUTSIDE_READINGS` | Lecturas seguidas fuera de zona para disparar `ZONE_EXIT` | `2` |
| `ZONE_HYSTERESIS_RATIO` | Margen de histéresis para resolver `ZONE_EXIT` (0 a 0.5) | `0.1` |
| `LINK_LOSS_GRACE_SECONDS` | Tiempo de gracia en segundos ante `device.offline` | `30` |

### Frontend (`frontend/.env.example`)

| Variable | Descripción | Valor por defecto |
| --- | --- | --- |
| `NEXT_PUBLIC_API_URL` | URL base del backend (`/api/v1`) | `http://localhost:3001/api/v1` |
| `NEXT_PUBLIC_OVENBIRD_URL` | URL pública de Ovenbird IoT Cloud | `https://iotplatform.ovenbirdconsulting.com.ar` |

## Decisiones de diseño y requisitos no funcionales

- **Seguridad y control de acceso:** todas las rutas del backend están protegidas por defecto con `JwtAuthGuard` (con excepciones explícitas mediante `@Public()`). Las contraseñas se almacenan hasheadas con `bcryptjs`, los JWT se firman y verifican explícitamente con `HS256` validando `iss` y `aud`, y cada consulta filtra por `userId` devolviendo `404` sobre recursos ajenos. Se aplican cabeceras de seguridad con `helmet` en backend y `next.config.ts` en frontend, rate limiting por IP (más estricto en login y registro), validación de esquema `http/https` en `photoUrl`, escape HTML en etiquetas pasadas a Leaflet y codificación de parámetros de ruta. Las credenciales de Ovenbird nunca salen del backend ni se versionan en Git.
- **Confiabilidad de los datos:** las lecturas GPS con `fix = "none"` o coordenadas fuera de rango se descartan. El consumidor SSE de Ovenbird mantiene un registro acotado de los últimos 1000 `event.id` para ignorar duplicados en reconexiones. Las listas paginadas usan orden determinista con `id` como desempate. El debounce de 2 lecturas, la histéresis del 10% y el tiempo de gracia de 30 segundos evitan falsas alarmas.
- **Robustez y disponibilidad:** al iniciar, el backend hidrata el estado actual de los dispositivos desde Ovenbird y reconecta automáticamente el stream SSE en caso de cortes. El cliente `@ovenbird/node` reintenta errores transitorios, y todos los fallos se traducen a respuestas RFC 9457 (`application/problem+json`) sin exponer stack traces. Para mantener un uso acotado de recursos y un estado seguro ante cortes o cierres, el backend limita a 1000 el registro de eventos procesados, limpia timers pendientes al desvincular o apagar el servicio y purga sesiones de emparejamiento vencidas; en el firmware las tramas están acotadas a 64 bytes y el aviso `FIND_ME` tiene duración finita (`0..60 s`). En el frontend, el stream `/alerts/stream` reconecta leyendo el token vigente y resincroniza la caché de TanStack Query.
- **Interoperabilidad entre grupos:** el backend expone el prefijo `/api/v1`, CORS habilitado, `ValidationPipe` tolerante a campos extra de otras variantes y `GET /api/v1/capabilities`. El frontend consulta `/capabilities` al iniciar sesión y solo habilita las pantallas de zonas y alertas si el backend anuncia `link-loss-zones`; contra el backend de otro grupo funciona en modo base cambiando únicamente `NEXT_PUBLIC_API_URL`.
- **Mantenibilidad y pruebas:** el backend está separado por módulos de dominio desacoplados con un bus de eventos interno (`DomainEventsService`), y el frontend sigue una arquitectura de tres capas (`services/` -> `hooks/` -> UI) con el SDK `@ovenbird/react` aislado en un único componente. Las funciones críticas cuentan con pruebas unitarias (dependencias mockeadas) y pruebas E2E HTTP en memoria con Jest.
- **Eficiencia y observabilidad:** el backend registra cada request HTTP mediante `LoggerMiddleware` (método, ruta, código de estado y duración, sin registrar encabezados `Authorization` ni cuerpos de solicitud), expone `GET /api/v1/health` y cuenta con verificación automática en `.github/workflows/ci.yml`. En el collar, la trama binaria compacta de 23 bytes, el intervalo de reporte configurable (`SET_INTERVAL`) y el modo de escucha (`ESCUCHA_CONTINUA`) reducen el uso del canal de radio y el consumo energético.

## Firmware y simulación (Wokwi)

El segmento embebido se divide en dos proyectos independientes de Wokwi que comparten las capas de protocolo (`protocolo.h`) y radio simulada (`radio.h`):

* **`firmware/collar/` (`Collar.ino`):** interpreta sentencias NMEA simuladas, arma tramas binarias de telemetría (protocolo LoRa v1) y responde comandos con confirmación (`ACK`). Su identificador fijo del grupo es `0x0301`.
* **`firmware/unidad/` (`Unidad.ino`, `ovenbird.h`, `ble_profile.h`):** ESP32 que recibe las tramas del collar por puerto serie (`RadioSim`), valida integridad y secuencia, gestiona alertas locales de enlace/RSSI y publica la telemetría en **Ovenbird IoT Cloud** por Wi-Fi (`Wokwi-GUEST` -> HTTPS `/v1/ingest`).

Al iniciar la Unidad en Wokwi ejecuta un autotest interno contra los vectores del protocolo (`9/9 PASS`).

---

### Flujo de funcionamiento en simulación

1. El **Collar** imprime por Monitor Serie las tramas LoRa en hexadecimal.
2. En la **Unidad**, esas líneas HEX se pegan en el Monitor Serie (`115200 bps`, acepta con o sin espacios; omitir líneas de comentarios `#`).
3. La Unidad valida encabezado, `CRC-16`, `DEV_ID` y secuencia; luego envía el reporte a Ovenbird Cloud (`HTTP 200`, `{"accepted":1,"rejected":[]}`).
4. El **Backend** consume los datos desde Ovenbird, evalúa las zonas seguras y actualiza el mapa/alertas en el **Frontend**.

---

### Qué cambiar para pruebas cruzadas (interoperabilidad)

No hace falta modificar lógica ni parsers. Según el consenso, toda prueba entre grupos se resuelve ajustando parámetros de configuración o comandos de consola:

| Qué se va a probar | Dónde cambiarlo | Qué modificar | Notas |
| :--- | :--- | :--- | :--- |
| **Collar de otro grupo → Nuestra Unidad** | `Unidad.ino` | `GRUPO_COLLAR_VINCULADO`<br>`NUM_COLLAR_VINCULADO` | Forma `DEV_ID = (grupo << 8) \| collar` (ej.: Grupo 2, collar 1 → `2, 1` = `0x0201`). **Nunca se modifica el `DEV_ID` del Collar.** |
| **Nuestra Unidad → Backend/cuenta nueva** | Monitor Serie | `PAIR:<CODIGO>` | Genera un sufijo único sobre `OB_DEVICE_UID` automáticamente (evita quedar fuera de la ventana de 10 min del Backend) y guarda el `bridgeToken` en RAM sin tocar código. |

#### Emparejamiento con Ovenbird Cloud (sin credenciales en el código)

Por seguridad, `firmware/unidad/ovenbird.h` no contiene constantes ni credenciales de emparejamiento ni tokens hardcodeados. Todo se inyecta en tiempo de ejecución desde el Monitor Serie de la Unidad:

1. **Primera corrida:** generar un código de emparejamiento en el Frontend (vence a los 10 min), iniciar la simulación en Wokwi y enviar `PAIR:<CODIGO>` por el Monitor Serie. La Unidad se registra con un UID único, asigna el `bridgeToken` en memoria RAM y queda lista sin reiniciar; luego vincular la unidad a una mascota desde el Frontend.
2. **Corridas siguientes:** si se reinicia Wokwi y se quiere reutilizar la misma unidad ya vinculada, enviar `TOKEN:<bridgeToken>` por el Monitor Serie (guardando el token localmente, fuera del repositorio).

---

### Comandos y pruebas por Monitor Serie (Unidad)

Además de pegar tramas HEX del Collar, el Monitor Serie de la Unidad acepta atajos para emparejamiento, simulación de radio y comandos desde la app:

| Comando en consola | Acción |
| :--- | :--- |
| `PAIR:ABC-123` | Empareja la unidad con Ovenbird usando un código vigente de 10 min y guarda el `bridgeToken` en RAM. |
| `TOKEN:<bridgeToken>` | Carga en RAM un `bridgeToken` ya emitido sin modificar el código fuente. |
| `RSSI:-120` | Cambia el RSSI simulado (dBm) para probar advertencia de señal débil. |
| `APP:FIND,10` | Emite comando `FIND_ME` por `10` s (`0..60`; `0` apaga). |
| `APP:INT,15` | Emite comando `SET_INTERVAL` a `15` s (`5..3600`) y ajusta `T_offline` al recibir `ACK_OK`. |
| `APP:REQ` | Emite `REQUEST_TELEMETRY` (solicita telemetría inmediata con `FW_VERSION`). |
| `BLE:07 00 01 0A 00` | Inyecta un comando crudo de 5 B del Perfil BLE v1 (`cmd_id`, `opcode`, `arg` en little-endian). |

*Nota para collares en modo ahorro (`ESCUCHA_CONTINUA = 0`):* ejecutar primero el comando (`APP:*` o `BLE:*`) para encolarlo y luego pegar la siguiente trama de telemetría del collar; la Unidad lo transmitirá en su ventana de recepción.

---

### Consenso y decisiones de diseño

* **Protocolo LoRa v1:** encabezado de 7 B (`AA 55`, versión `0x01`, tipo, largo `<= 64`, `DEV_ID` big-endian), telemetría base de 23 B, `CRC-16/CCITT-FALSE` y CRC físico obligatorio en hardware real (`433.175 MHz`, `BW 125 kHz`, `SF7`, `CR 4/5`, `SyncWord 0x12`, `14 dBm`).
* **Vinculación por configuración (ADR 0010):** la Unidad acepta tramas de un único `DEV_ID` configurado y descarta el resto. No hay emparejamiento por radio ni broadcast.
* **Extensiones TLV (ADR 0003):** se soporta el TLV común `0x01` (`FW_VERSION`). Cualquier TLV desconocido o de otro grupo se saltea según su campo `L` validando límites del buffer.
* **Comandos, ventana RX e idempotencia (ADR 0002):** soporta los 3 comandos obligatorios (`SET_INTERVAL`, `FIND_ME`, `REQUEST_TELEMETRY`) y ACK fijo de 12 B (`OK`, `UNSUPPORTED`, `INVALID_PARAM`, `FAILED`). Con `ESCUCHA_CONTINUA = 0` los comandos se retienen en cola hasta la ventana RX posterior a la telemetría; con `1` se envían al instante con hasta 3 reintentos y mismo `CMD_ID`.
* **Secuencia y reinicios (ADR 0006):** la Unidad filtra duplicados contra los últimos 4 `SEQ` y limpia ese historial al recibir `REINICIO = 1`. Hacia Ovenbird, `seq` se inicializa desde la hora UTC (sincronizada por NTP o cabecera HTTP `Date`) para que no se reinicie a `1` en cada corrida de Wokwi.
* **Seguridad (ADR 0005):** sin cifrado ni MIC en el enlace LoRa (criterio KISS); la identidad y clave por dispositivo se cumplen en el tramo Unidad → Ovenbird mediante `bridgeToken` inyectado únicamente en ejecución (`PAIR:` / `TOKEN:`), sin secretos hardcodeados en el repositorio.
* **Marca de tiempo y firmware:** al publicar en `/v1/ingest`, la Unidad calcula `ts = ahora - FIX_AGE` para ubicaciones diferidas y reenvía en `fw_version` la versión informada por el collar en el TLV `0x01`.
* **Separación de responsabilidades (Variante Grupo 3):** la Unidad limita sus actuadores locales (LED/buzzer) a **pérdida de enlace** (`T_offline = max(2 * I + 30 s, 60 s)`, `60 s` por defecto) y **RSSI débil con histéresis** (`< -105 dBm` en 3 lecturas para activar LED fijo, `> -98 dBm` para recuperar). Las geocercas y alertas de zona se resuelven exclusivamente en el Backend.

---

### Parámetros físicos para hardware real (Arduino IDE)

Al compilar fuera de Wokwi con módulos LoRa SX1278 / Ra-01 (desactivando el modo simulación serie en `radio.h`), tanto el Collar como la Unidad deben usar exactamente la configuración física del consenso:

| Parámetro | Valor |
| :--- | :--- |
| Frecuencia | `433.175 MHz` |
| Ancho de banda (BW) | `125 kHz` |
| Spreading Factor (SF) | `SF7` |
| Coding Rate (CR) | `4/5` |
| Sync Word | `0x12` |
| Potencia de TX | `14 dBm` |
| Preámbulo | `8 símbolos` |
| CRC de capa física | Activado (`LoRa.enableCrc()`) |

---

### Vectores HEX de prueba (Collar `0x0301`)

Trama válida lista para pegar en el Monitor Serie de cualquier Unidad configurada con `DEV_ID = 0x0301` (`FIX = 3D`, `ESCUCHA_CONTINUA = 1`, `REINICIO = 1`, batería `100%`, `FIX_AGE = 0 s` y TLV `FW_VERSION = 1.0.0`):

* **Punto 1 (`Seq: 1`, `-38.005600, -57.542600`, Mar del Plata):**
```text
AA 55 01 01 1C 03 01 00 01 16 FD BC 14 A0 FC 91 F8 38 64 00 00 01 03 01 00 00 7A DF
```

## Documentación y enlaces

- [README del Backend](./backend/README.md)
- [README del Frontend](./frontend/README.md)
- [Acuerdo de interoperabilidad (PDF)](./Acuerdo%20de%20interoperabilidad.pdf)
- [Proyecto Wokwi - Collar](https://wokwi.com/projects/481239021751634945)
- [Proyecto Wokwi - Unidad de Usuario](https://wokwi.com/projects/481241563246494721)
