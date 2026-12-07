# MendocinoPowerManagement v0.4.2

Proveedor manual para el Ryzen 5 7520U/Mendocino, compatible con el ABI `pmDispatch` de XNU 11417.140.69 (`PM_DISPATCH_VERSION=102`). Conserva el HLT predeterminado y los modos C1 MWAIT/C2 SystemIO opt-in validados hasta v93.2. Esta versión no incorpora C3.

## Reposo v93.2

C1 comprueba MONITOR/MWAIT y mantiene el mecanismo de despertar XNU. C2 lee `0x414` solo desde `MachineIdle` con ARAT, callbacks XNU, deadline, interrupciones y secuencia de wakeup verificados; si una condición no se cumple recurre a C1 y luego HLT. Las duraciones son de la ruta del callback, no residencia física del silicio. No altera P-states ni frecuencias. Ver `docs/v932-MENDOCINO-ACPI-IDLE-C2.md`.

## CPPC/EPP manual opt-in

Con `-rmbcppc-epp`, `mendocino-pmctl --cppc-status` lee por CPU lógico CPPC_CAP1, CPPC_ENABLE, CPPC_REQ y CPPC_STATUS si responde. Usa las primitivas fault-safe de XNU y `mp_cpus_call`; no consulta ni escribe MSR durante el arranque.

Los perfiles `performance` (`0x00`), `balanced` (`0x80`) y `efficiency` (`0xFF`) cambian únicamente CPPC_REQ.EPP. Se exige CPU Mendocino, CPUID CPPC en cada hilo, cobertura única 8/8, CPPC_ENABLE ya activo en todos y estado CPPC guardado sin cambios externos. Los perfiles EPP no habilitan CPPC ni fijan límites; v94.1 ofrece una operación manual de inicialización separada.

El primer uso debe ser `sudo mendocino-pmctl --cppc-status`. `--cppc-restore` restaura el EPP original por CPU/APIC solo mientras el valor actual siga siendo el que administra este kext. Si firmware ya restauró el EPP original al reanudar, la orden reconoce ese estado sin escribir; cambios externos distintos se rechazan. No hay política de perfil automática en arranque o reanudación. El estado guardado vive en memoria y se pierde al descargar/reiniciar. El efecto de EPP bajo macOS aún no tiene validación física.

## Build y licencia

`make clean check` construye el kext y la CLI nativos, revisa los plists, la arquitectura y los símbolos privados resueltos mediante Lilu. Se conserva `LICENSE.SMCAMDProcessor` para la infraestructura de reposo reutilizada; el código de gestión de frecuencias de ese proyecto no se incorpora.

## Referencia funcional v94.1

Activación CPPC manual físicamente validada: ENABLE=1, mínimo=16, máximo=166, deseado=0 y EPP=128 en los ocho hilos. La consulta posterior de consolidación mantiene esos valores y confirma C2 con fallback C1. `--cppc-initialize` es una operación separada e irreversible en caliente para ENABLE; no repetirla cuando ENABLE ya es 1. `--cppc-restore` solo restaura EPP. No hay inicialización automática en arranque. Eficiencia/rendimiento completa, otros perfiles y sleep/wake permanecen pendientes. Ver `evidence/v94.1/physical-validation.md` en la raíz del repositorio.

## v94.1.1: EPP personalizado

`--cppc-epp <0-255>` acepta solo decimal entero dentro del rango. `--cppc-profile balanced-efficiency` selecciona 192. Ambos utilizan la operación APPLY_PROFILE existente; el kernel vuelve a validar el rango. Protocolo CPPC v2: usar la CLI incluida con el kext; una versión no coincidente se rechaza. No cambia el protocolo idle. Se exige mantener mínimo 16, máximo 166 y deseado 0 antes de cambiar EPP; cualquier diferencia se rechaza, no se repara. EPP 128 sigue siendo el predeterminado de inicialización manual. No se habilita automatización. [Procedimiento y evidencia](../../docs/v9411-CUSTOM-EPP.md).
