#include "vfs.h"
#include <stdio.h>
#include <time.h>

static uint32_t get_index_blocks_count(uint32_t data_blocks) {
    if (data_blocks <= DIRECT_PTRS) return 0;
    uint32_t rem = data_blocks - DIRECT_PTRS;
    if (rem <= PTRS_PER_BLOCK) return 1;
    rem -= PTRS_PER_BLOCK;
    uint32_t l2 = (rem + PTRS_PER_BLOCK - 1) / PTRS_PER_BLOCK;
    return 2 + l2;
}

int cmd_listar(const char *disk_path) {
    FILE *fp = fopen(disk_path, "rb");
    if (!fp) {
        perror("Error al abrir el disco virtual");
        return 1;
    }

    Superbloque sb;
    if (read_superblock(fp, &sb) != 0) {
        fclose(fp);
        return 1;
    }

    printf("\n%-28s | %-6s | %-12s | %-13s | %-15s | %-19s\n",
           "Nombre", "Nodo-i", "Tamano (B)", "Bloques Datos", "Bloques Indices", "Fecha de Creacion");
    printf("-------------------------------------------------------------------------------------------------------------\n");

    uint8_t block_buf[BLOCK_SIZE];
    EntradaDir *entries = (EntradaDir *)block_buf;
    uint32_t file_count = 0;

    for (uint32_t b = 0; b < DIR_BLOCKS; b++) {
        if (read_block(fp, sb.start_root_dir + b, block_buf) != 0) {
            fclose(fp);
            return 1;
        }

        for (uint32_t i = 0; i < DIR_ENTRIES_PER_BLOCK; i++) {
            if (entries[i].nombre[0] != '\0') {
                Inodo inodo;
                if (read_inode(fp, &sb, entries[i].num_inodo, &inodo) == 0 && inodo.ocupado) {
                    char time_str[20];
                    time_t raw_time = (time_t)inodo.fecha_creacion;
                    struct tm *tm_info = localtime(&raw_time);
                    strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", tm_info);

                    uint32_t idx_blocks = get_index_blocks_count(inodo.bloques_datos);

                    printf("%-28s | %-6u | %-12u | %-13u | %-15u | %-19s\n",
                           entries[i].nombre,
                           entries[i].num_inodo,
                           inodo.tam_bytes,
                           inodo.bloques_datos,
                           idx_blocks,
                           time_str);
                    file_count++;
                }
            }
        }
    }

    if (file_count == 0) {
        printf("(El sistema de archivos esta vacio)\n");
    }

    uint32_t total_data_blocks = sb.total_blocks - sb.start_data_area;
    uint64_t free_bytes = (uint64_t)sb.free_blocks * BLOCK_SIZE;
    double free_kb = (double)free_bytes / 1024.0;

    printf("-------------------------------------------------------------------------------------------------------------\n");
    printf("Resumen del Sistema (%s):\n", disk_path);
    printf("  * Nodos-i libres/totales : %u / %u\n", sb.free_inodes, sb.total_inodes);
    printf("  * Bloques libres/totales : %u / %u (Area de datos)\n", sb.free_blocks, total_data_blocks);
    printf("  * Espacio disponible     : %llu bytes (%.2f KB)\n\n", (unsigned long long)free_bytes, free_kb);

    fclose(fp);
    return 0;
}
