# Backend (NestJS + TypeORM)

API REST y stream SSE del **Grupo 3 (`link-loss-zones`)**. Implementa el contrato común v1 (`/api/v1`), la integración con Ovenbird IoT Cloud mediante `@ovenbird/node` y el monitoreo en tiempo real de zonas seguras y pérdida de enlace.

## Estructura de módulos

- `src/auth`: registro, inicio de sesión, `/auth/me`, hashing con `bcryptjs` y autenticación JWT (`HS256`) con `JwtAuthGuard` global.
- `src/pets`: CRUD paginado de mascotas con aislamiento por usuario y desvinculación automática del collar al eliminar.
- `src/devices`: generación de códigos de emparejamiento, listado de collares del usuario y recién emparejados (ventana de 10 minutos), vínculo/desvínculo mascota-collar y emisión de tokens de embebido.
- `src/zones`: CRUD de zonas circulares, evaluación de geocercas (Haversine con debounce e histéresis), detección de pérdida de enlace LoRa y nube, historial/reconocimiento de alertas y stream SSE.
- `src/capabilities`: expone `GET /api/v1/capabilities` con `{ apiVersion: "1", variants: ["link-loss-zones"] }`.
- `src/health`: expone `GET /api/v1/health` para verificación de estado.
- `src/common`: filtro de errores RFC 9457 (`application/problem+json`), traducción de errores de `@ovenbird/node`, middleware de logging HTTP y bus de eventos interno (`DomainEventsService`).

## Instalación y ejecución

Requisitos: Node.js 20+ y npm.

```bash
cp .env.example .env
npm install
npm run start:dev
```

Para producción:

```bash
npm run build
npm run start:prod
```

- API: `http://localhost:3001/api/v1`
- Swagger UI: `http://localhost:3001/api/docs`
- OpenAPI JSON: `http://localhost:3001/api/docs-json`

La base SQLite (`DATABASE_PATH`, por defecto `./data/iot-pets.db`) y sus tablas (`users`, `pets`, `pairing_sessions`, `safe_zones`, `alerts`) se crean automáticamente al iniciar.

## Pruebas y lint

```bash
npm run lint       # ESLint
npm test           # Pruebas unitarias (Jest, servicios con mocks)
npm run test:e2e   # Pruebas HTTP E2E (SQLite en memoria + SDK simulado)
```

## Variables de entorno

Las variables se definen en `.env` (ver `.env.example`, sin valores reales en el repositorio):

| Variable | Descripción | Defecto |
| --- | --- | --- |
| `PORT` | Puerto HTTP | `3001` |
| `DATABASE_PATH` | Ruta del archivo SQLite | `./data/iot-pets.db` |
| `JWT_SECRET` | Secreto JWT (mínimo 32 caracteres) | — |
| `JWT_EXPIRES_IN_SECONDS` | Duración del JWT en segundos | `86400` |
| `JWT_ISSUER` | Claim `iss` del JWT | `iot-pets-backend` |
| `JWT_AUDIENCE` | Claim `aud` del JWT | `iot-pets-web` |
| `THROTTLE_TTL_MS` | Ventana de rate limiting (ms) | `60000` |
| `THROTTLE_LIMIT` | Requests máximos por IP en la ventana | `120` |
| `OVENBIRD_URL` | URL base de Ovenbird IoT Cloud | `https://iotplatform.ovenbirdconsulting.com.ar` |
| `OVENBIRD_CLIENT_ID` | Client ID del grupo en Ovenbird | — |
| `OVENBIRD_CLIENT_SECRET` | Client Secret del grupo en Ovenbird | — |
| `OVENBIRD_EVENTS_ENABLED` | Activa el stream SSE hacia Ovenbird | `true` |
| `ZONE_CONSECUTIVE_OUTSIDE_READINGS` | Lecturas fuera de zona antes de alertar | `2` |
| `ZONE_HYSTERESIS_RATIO` | Margen de histéresis para resolver (0..0.5) | `0.1` |
| `LINK_LOSS_GRACE_SECONDS` | Gracia ante `device.offline` (segundos) | `30` |

## Endpoints principales

### Contrato común v1

| Método | Ruta | Auth | Descripción |
| --- | --- | :---: | --- |
| `POST` | `/api/v1/auth/register` | Pública | Registro de usuario |
| `POST` | `/api/v1/auth/login` | Pública | Inicio de sesión |
| `GET` | `/api/v1/auth/me` | Bearer | Usuario autenticado |
| `GET` | `/api/v1/pets` | Bearer | Listado paginado de mascotas |
| `POST` | `/api/v1/pets` | Bearer | Crear mascota |
| `GET` | `/api/v1/pets/:petId` | Bearer | Obtener mascota |
| `PATCH` | `/api/v1/pets/:petId` | Bearer | Actualizar mascota (parcial) |
| `DELETE` | `/api/v1/pets/:petId` | Bearer | Eliminar mascota y desvincular collar |
| `POST` | `/api/v1/pairing-codes` | Bearer | Generar código de emparejamiento (10 min) |
| `GET` | `/api/v1/devices` | Bearer | Dispositivos vinculados y recién emparejados |
| `PUT` | `/api/v1/pets/:petId/device` | Bearer | Vincular collar a una mascota |
| `DELETE` | `/api/v1/pets/:petId/device` | Bearer | Desvincular collar |
| `POST` | `/api/v1/embed-token` | Bearer | Emitir token temporal para `@ovenbird/react` |
| `GET` | `/api/v1/capabilities` | Pública | Versión de API y variantes soportadas |
| `GET` | `/api/v1/health` | Pública | Estado del servidor |

### Variante Grupo 3 (`link-loss-zones`)

| Método | Ruta | Auth | Descripción |
| --- | --- | :---: | --- |
| `GET` | `/api/v1/zones` | Bearer | Zonas del usuario (filtro `?petId=`) |
| `GET` | `/api/v1/pets/:petId/zones` | Bearer | Zonas seguras de una mascota |
| `POST` | `/api/v1/pets/:petId/zones` | Bearer | Crear zona circular |
| `PATCH` | `/api/v1/zones/:zoneId` | Bearer | Editar zona circular |
| `DELETE` | `/api/v1/zones/:zoneId` | Bearer | Eliminar zona |
| `GET` | `/api/v1/alerts` | Bearer | Historial paginado de alertas (`status`, `type`, `petId`) |
| `POST` | `/api/v1/alerts/:alertId/acknowledge` | Bearer | Marcar alerta como reconocida |
| `GET` | `/api/v1/pets/:petId/monitoring` | Bearer | Estado de enlace, última ubicación, distancias y alertas activas |
| `GET` | `/api/v1/alerts/stream` | Bearer | Stream SSE (`alert.created`, `alert.resolved`, `monitoring.updated`) |
