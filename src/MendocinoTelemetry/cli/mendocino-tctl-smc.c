// AppleSMC request layout based on VirtualSMC 1.3.8 Tools/smcread.
// Copyright (c) 2017 vit9696. See VirtualSMC's BSD-3-Clause license.
#include <IOKit/IOKitLib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/sysctl.h>

enum { SMCMethod = 2, ReadKeyInfo = 9, KeyNotFound = 0x84 };
struct SMCRequest {
    uint32_t key;
    uint8_t version[6];
    struct {
        uint16_t version, length;
        uint32_t cpu, gpu, memory;
    } limits;
    struct {
        uint32_t size, type;
        uint8_t attributes;
    } info;
    uint8_t result, status, command;
    uint32_t index;
    uint8_t data[32];
};
_Static_assert(sizeof(struct SMCRequest) == 80 && offsetof(struct SMCRequest, command) == 42,
               "AppleSMC Intel request layout");

int main(int argc, char **argv) {
    if (argc != 2 || (strcmp(argv[1], "--check") && strcmp(argv[1], "--publish"))) {
        fprintf(stderr, "Uso: mendocino-tctl-smc --check | --publish\n");
        return 2;
    }
    const char *node = "debug.rmb_tctl";
    char state[256];
    size_t length = sizeof(state);
    if (!strcmp(argv[1], "--publish")) {
        if (sysctlbyname(node, state, &length, NULL, 0)) {
            perror(node);
            return 1;
        }
        if (strncmp(state, "state=ok valid=1 ", 17) || !strstr(state, " smc=off")) {
            fprintf(stderr, "Se requiere una caché vigente y SMC desactivado.\n");
            return 1;
        }
    }
    io_service_t service = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("AppleSMC"));
    if (!service) {
        fprintf(stderr, "AppleSMC no está disponible.\n");
        return 1;
    }
    io_connect_t connection;
    kern_return_t kr = IOServiceOpen(service, mach_task_self(), 0, &connection);
    IOObjectRelease(service);
    if (kr != KERN_SUCCESS) {
        fprintf(stderr, "IOServiceOpen: 0x%x\n", kr);
        return 1;
    }
    struct SMCRequest in = { .key = 0x54433045, .command = ReadKeyInfo }, out = {0};
    length = sizeof(out);
    kr = IOConnectCallStructMethod(connection, SMCMethod, &in, sizeof(in), &out, &length);
    IOServiceClose(connection);
    if (kr != kIOReturnNotFound &&
        !(kr == KERN_SUCCESS && length == sizeof(out) && out.result == KeyNotFound)) {
        if (kr == KERN_SUCCESS && length == sizeof(out) && !out.result) {
            fprintf(stderr, "TC0E ya existe (tamaño %u, tipo 0x%08x).\n", out.info.size, out.info.type);
            return 3;
        }
        fprintf(stderr, "No se pudo verificar TC0E: IOReturn=0x%x SMC=0x%x\n", kr, out.result);
        return 1;
    }
    puts("TC0E libre.");
    if (!strcmp(argv[1], "--publish")) {
        char command[] = "publish-smc";
        if (sysctlbyname(node, NULL, NULL, command, strlen(command))) {
            perror(node);
            return 1;
        }
        puts("Publicación solicitada. Comprueba smc=TC0E en debug.rmb_tctl.");
    }
    return 0;
}
