# Compilar los kexts propios

Este repositorio **distribuye binarios ya compilados** en `EFI/OC/Kexts/` y la
fuente correspondiente. Compilar no es necesario para instalar. Se documenta
para cumplir la GPL y para quien quiera reproducir o modificar el driver.

## Lo que necesitas

- macOS con Xcode Command Line Tools (`clang`, `clang++`, `xcrun`).
- `MacKernelSDK` (headers y `libkmod.a`).
- Fuente de **Lilu 1.7.2**.
- `cctools` con `ld` para kexts (RembrandtGfx usa
  `x86_64-apple-darwin19-ld`).
- `linux-firmware` (o `/usr/lib/firmware/amdgpu`) para extraer los blobs que
  `RembrandtGfx` embebe.
- `zstd`/`xz` si los blobs están comprimidos.

## RembrandtGfx

El `Makefile` usa rutas relativas:

```make
ROOT := ../..
SDK  := ../MacKernelSDK
LILU := ../Lilu-1.7.2/Lilu
LD   := $(ROOT)/build/cctools/bin/x86_64-apple-darwin19-ld
FWSRC ?= /usr/lib/firmware/amdgpu
FWSET ?= mendocino
```

Es decir, espera un árbol de trabajo así:

```
work/
  build/
    cctools/bin/x86_64-apple-darwin19-ld
    kpi/kernel.syms
    kpi/lilu.syms
    MacKernelSDK/
    Lilu-1.7.2/Lilu/
    RembrandtGfx/            <- este src/
```

Desde `src/RembrandtGfx`:

```bash
make FWSRC=/ruta/a/linux-firmware/amdgpu
make check          # requiere build/kpi/*.syms
```

El resultado es `RembrandtGfx.kext`. Compáralo con el binario publicado:

```
d30bbe1c0f30934c9cdbbc221ca64b2efcbd6e24ae7085ea9e545260f5ee14ca
```

Una recompilación no tiene por qué ser byte a byte idéntica (versión de
clang/ld), pero debe conservar el comportamiento y los símbolos.

## MendocinoPowerManagement / MendocinoTelemetry

Sus `Makefile` aceptan rutas explícitas:

```bash
cd src/MendocinoTelemetry
make MAC_KERNEL_SDK=/ruta/MacKernelSDK \
     LILU_ROOT=/ruta/Lilu-1.7.2/Lilu

cd ../MendocinoPowerManagement
make MAC_KERNEL_SDK=/ruta/MacKernelSDK \
     LILU_ROOT=/ruta/Lilu-1.7.2/Lilu
```

`MendocinoPowerManagement` reutiliza infraestructura de `SMCAMDProcessor`; su
licencia está en `LICENSE.SMCAMDProcessor`.

## Verificar el resultado

```bash
file RembrandtGfx.kext/Contents/MacOS/RembrandtGfx
codesign -dvvv RembrandtGfx.kext 2>&1 | head
shasum -a 256 RembrandtGfx.kext/Contents/MacOS/RembrandtGfx
```

Para instalarlo en una EFI, reemplaza el `.kext` en `dist/EFI/OC/Kexts/` y
vuelve a pasar `ocvalidate`. No lo hagas sobre la única EFI que arranca.
