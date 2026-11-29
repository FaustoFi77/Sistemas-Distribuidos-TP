# Firmware (Collar + Unidad del usuario)

Código del microcontrolador del collar (Arduino Nano + GPS + LoRa) y de la unidad del usuario (ESP32 + LoRa + BLE) para el Grupo 3 (`link-loss-zones`).

## Estructura

- `collar/`: firmware del collar (lectura GPS NMEA, capa `Radio`, envío periódico y recepción de comandos).
- `unidad/`: firmware de la unidad ESP32 (capa `Radio`, detección de pérdida de enlace LoRa y perfil BLE v1 de Ovenbird).

## Proyectos en Wokwi

- Collar: _(pegar enlace de Wokwi)_
- Unidad: _(pegar enlace de Wokwi)_

## Compilación y simulación

_(Completar con el entorno usado (PlatformIO o Arduino IDE), cómo alternar entre `RadioSim` y `RadioLoRa`, y cómo correr la simulación en Wokwi)._
