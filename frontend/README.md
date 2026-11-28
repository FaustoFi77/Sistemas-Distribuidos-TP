# Frontend (Next.js + React)

Portal web del cliente para el **Grupo 3 (`link-loss-zones`)**, construido con Next.js 16, React 19, TanStack Query v5, Formik, Zod v4, Tailwind CSS 4, Leaflet y `@ovenbird/react`.

## Instalación y ejecución

Requisitos: Node.js 20+ y npm.

```bash
cp .env.example .env.local
npm install
npm run dev
```

La aplicación queda disponible en `http://localhost:3000`. Para que el mapa en vivo reciba telemetría de Ovenbird, el origen `http://localhost:3000` debe figurar en los orígenes permitidos del proyecto en Ovenbird.

## Scripts

```bash
npm run dev         # Servidor de desarrollo en el puerto 3000
npm run lint        # ESLint
npm run typecheck   # Verificación de tipos (tsc --noEmit)
npm run build       # Compilación de producción
npm run start       # Servidor de producción en el puerto 3000
```

## Variables de entorno

Definidas en `.env.local` (ver `.env.example`):

| Variable | Descripción | Defecto |
| --- | --- | --- |
| `NEXT_PUBLIC_API_URL` | URL base del backend (`/api/v1`). Es lo único que se cambia para conectar con el backend de otro grupo. | `http://localhost:3001/api/v1` |
| `NEXT_PUBLIC_OVENBIRD_URL` | URL pública de Ovenbird IoT Cloud (sin credenciales privadas). | `https://iotplatform.ovenbirdconsulting.com.ar` |

## Pantallas

| Ruta | Descripción |
| --- | --- |
| `/login`, `/registro` | Inicio de sesión y alta de cuenta. |
| `/` | Mapa en vivo con las mascotas vinculadas, sus zonas activas y el estado actual del collar. |
| `/mascotas` | Listado paginado, alta, edición y eliminación de mascotas. |
| `/mascotas/[id]` | Detalle de mascota, generación de código de emparejamiento, vínculo/desvínculo de collar y estado de monitoreo. |
| `/mascotas/[id]/zonas` | ABM de zonas seguras circulares sobre el mapa (solo si el backend anuncia `link-loss-zones`). |
| `/alertas` | Alertas activas e historial con filtros y reconocimiento (solo si el backend anuncia `link-loss-zones`). |

## Organización del código

- `services/`: cliente HTTP con manejo de errores RFC 9457, endpoints por dominio y conexión SSE autenticada (`/alerts/stream`).
- `hooks/`: hooks de TanStack Query con claves centralizadas en `lib/queryKeys.ts`.
- `contexts/`: manejo de sesión JWT y estado de capacidades (`GET /capabilities`) + notificaciones en tiempo real.
- `components/` y `app/`: interfaz de usuario, formularios validados con Formik + Zod y páginas del App Router (`loading.tsx`, `error.tsx`, `not-found.tsx`). El uso de `@ovenbird/react` está aislado en `components/map/OvenbirdLive.tsx`.
