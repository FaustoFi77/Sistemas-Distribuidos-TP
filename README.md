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

- `backend/`: API NestJS, persistencia SQLite, motor de monitoreo de zonas/enlace y pruebas con Jest.
- `frontend/`: aplicación web Next.js, formularios validados, mapa interactivo y panel de alertas.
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
- **Robustez y recuperación:** al iniciar, el backend hidrata el estado actual de los dispositivos desde Ovenbird y reconecta automáticamente el stream SSE en caso de cortes. El cliente `@ovenbird/node` reintenta errores transitorios, y todos los fallos se traducen a respuestas RFC 9457 (`application/problem+json`) sin exponer stack traces. En el frontend, el stream `/alerts/stream` reconecta leyendo el token vigente y resincroniza la caché de TanStack Query.
- **Interoperabilidad entre grupos:** el backend expone el prefijo `/api/v1`, CORS habilitado, `ValidationPipe` tolerante a campos extra de otras variantes y `GET /api/v1/capabilities`. El frontend consulta `/capabilities` al iniciar sesión y solo habilita las pantallas de zonas y alertas si el backend anuncia `link-loss-zones`; contra el backend de otro grupo funciona en modo base cambiando únicamente `NEXT_PUBLIC_API_URL`.
- **Mantenibilidad y pruebas:** el backend está separado por módulos de dominio desacoplados con un bus de eventos interno (`DomainEventsService`), y el frontend sigue una arquitectura de tres capas (`services/` -> `hooks/` -> UI) con el SDK `@ovenbird/react` aislado en un único componente. Las funciones críticas cuentan con pruebas unitarias (dependencias mockeadas) y pruebas E2E HTTP en memoria con Jest.

## Documentación por componente

- [README del Backend](./backend/README.md)
- [README del Frontend](./frontend/README.md)
