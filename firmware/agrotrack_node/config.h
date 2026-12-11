// Configuración general del nodo (sin secretos).
#pragma once

#define SIMULATION 1                    // 1 = valores simulados (sin hardware), 0 = SHT31 + GPS reales
#define SEND_INTERVAL_MS 60000UL        // intervalo de envío: 60 s
#define QUEUE_SIZE 20                   // mediciones pendientes que se conservan sin conexión
