#include "vfs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void print_usage(const char *prog) {
    fprintf(stderr, "Uso:\n");
    fprintf(stderr, "  %s formatear <archivo_disco> <tamano_MB> [-f]\n", prog);
    fprintf(stderr, "  %s copiar <rv|vr> <archivo_disco> <archivo_origen> <archivo_destino>\n", prog);
    fprintf(stderr, "  %s borrar <archivo_disco> <nombre_archivo_virtual>\n", prog);
    fprintf(stderr, "  %s listar <archivo_disco>\n", prog);
}

int main(int argc, char *argv[]) {
    if (argc < 3) {
        print_usage(argv[0]);
        return 1;
    }

    const char *cmd = argv[1];

    if (strcmp(cmd, "formatear") == 0) {
        if (argc < 4 || argc > 5) {
            print_usage(argv[0]);
            return 1;
        }
        bool force = (argc == 5 && strcmp(argv[4], "-f") == 0);
        uint32_t size_mb = (uint32_t)atoi(argv[3]);
        return cmd_formatear(argv[2], size_mb, force);

    } else if (strcmp(cmd, "copiar") == 0) {
        if (argc != 6) {
            print_usage(argv[0]);
            return 1;
        }
        return cmd_copiar(argv[2], argv[3], argv[4], argv[5]);

    } else if (strcmp(cmd, "borrar") == 0) {
        if (argc != 4) {
            print_usage(argv[0]);
            return 1;
        }
        return cmd_borrar(argv[2], argv[3]);

    } else if (strcmp(cmd, "listar") == 0) {
        if (argc != 3) {
            print_usage(argv[0]);
            return 1;
        }
        return cmd_listar(argv[2]);

    } else {
        fprintf(stderr, "Error: Comando desconocido '%s'.\n", cmd);
        print_usage(argv[0]);
        return 1;
    }
}
