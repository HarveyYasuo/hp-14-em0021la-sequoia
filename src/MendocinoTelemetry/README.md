# MendocinoTelemetry 0.1.1

Sonda x86_64 de APERF/MPERF para AMD Family 17h modelo A0h. Parte del servicio, el cliente IOKit, el lector protegido y la CLI de v45/v50. Recupera de v52 únicamente la declaración explícita de kmod que corrigió el rechazo del prelink. El paquete tiene un único selector de frecuencia. Los registros leídos son MPERF (0xE7) y APERF (0xE8).

## Ejecución

El arranque registra el servicio y publica los resultados de CPUID. Lilu resuelve por nombre cpu_number, el par de preemption de XNU y rdmsr_carefully. La bandera de disponibilidad se publica con semántica release/acquire después de resolverlos todos. El servicio puede diagnosticar que faltan helpers y en ese caso rechaza el muestreo. -mendocinotelemetryoff deshabilita el servicio.

Solo un cliente administrador puede pedir una muestra. Una bandera atómica rechaza peticiones concurrentes sin esperar. La sección local deshabilita preemption durante la identificación del CPU y las dos lecturas protegidas, con restauración antes de registrar o publicar el resultado. No hay IPI, rendezvous, asignación dinámica, locks, esperas ni llamadas IOKit en esa sección. Los logs del arranque y los límites de la sección salen por printf hacia el buffer que ya conserva RembrandtGfx en /var/log/rmb-msgbuf.log. Ante un bloqueo duro, cabe que el último mensaje aún esté en memoria.

--sample-once ejecuta una petición única sobre el CPU lógico elegido por el planificador. --interval-ms 100..5000 hace dos peticiones, separadas por una espera en espacio de usuario. La segunda incluye el CPU y APIC de la primera. Si se produjo migración, el driver rechaza el segundo muestreo sin leer MSR. No reintenta. El muestreo de ocho CPUs queda fuera de esta variante inicial.

## Interpretación

- APERF wall MHz es delta APERF dividido por el intervalo completo medido en ese mismo CPU con Mach monotónico. Incluye los períodos de reposo.
- Los MHz en actividad requieren (delta APERF / delta MPERF) × la frecuencia P0 de referencia de AMD. --p0-mhz admite una referencia ya validada externamente. Sin ella, la CLI muestra el ratio y omite los MHz en actividad.
- TSC se usa como comprobación temporal. MPERF dividido por el intervalo es una tasa observada que incluye reposo. Incluso una meseta bajo carga no certifica P0 sin evidencia de residencia activa. No se ha establecido un valor numérico de P0 para esta unidad. Los resultados se informan por CPU lógico y no se suman entre hilos SMT. [AMD64 Architecture Programmer's Manual, capítulo 17](https://www.amd.com/content/dam/amd/en/documents/processor-tech-docs/programmer-references/24593.pdf) · [AMD uProf, contadores efectivos](https://docs.amd.com/r/en-US/57368-uProf-user-guide/Predefined-Core-PMC-Events)

## Compilación

Desde el directorio del proyecto, use Apple Command Line Tools con MacKernelSDK y Lilu 1.7.2 disponibles. Para fuentes recuperadas, indique sus rutas mediante MAC_KERNEL_SDK y LILU_ROOT:

    make check LD='/Library/Developer/CommandLineTools/usr/bin/ld -ld_classic'

Lilu Library/plugin_start.cpp conserva la [licencia de Lilu](https://github.com/acidanthera/Lilu/blob/1.7.2/Lilu/LICENSE.txt). Los avisos de MacKernelSDK permanecen en su repositorio original.

## Muestreo oportunista desde la CLI v56

La CLI v56 conserva el protocolo y kext v55. Se compila por separado:

    clang -std=c11 -O2 -Wall -Wextra -Werror cli/mendocino-telemetry.c \
        -framework IOKit -framework CoreFoundation -o mendocino-telemetry

    sudo ./mendocino-telemetry --all-cpus
    sudo ./mendocino-telemetry --all-cpus --json --session-reference

Cada consulta toma una muestra del CPU lógico donde entra al kext. La CLI utiliza una conexión y una solicitud a la vez, con un intervalo de al menos 25 ms entre solicitudes, un plazo de 3 s para iniciar consultas y un techo de 120. El plazo no interrumpe una llamada IOKit en curso. No intenta cambiar la afinidad. La cobertura depende del planificador.

Para cada CPU lógico, exigir el mismo APIC y un tramo monotónico de al menos 100 ms permite calcular deltas por identidad usando su intervalo Mach real. La salida informa todos los CPU esperados, incluidos los que no se observaron o carecen de un par válido. Si falla una consulta, cesa el muestreo y se conservan los resultados parciales. El código de salida es 1 si la cobertura es incompleta o se interrumpió la captura. Un resultado parcial sigue siendo JSON válido.

`--session-reference` usa 2794.748 MHz, observados en el CPU 0 bajo carga durante la validación de v55, para estimar actividad a partir de MPERF. La frecuencia efectiva del intervalo se calcula como delta APERF dividido por su tiempo y no requiere esa referencia. La estimación de actividad no se recorta a 100% y no equivale a una medición de C-state. Las ventanas por CPU pueden ser distintas.
