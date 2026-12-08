#include "vfs.h"
#include <string.h>

int cmd_borrar(const char *disk_path, const char *virtual_filename) {
    FILE *fp = fopen(disk_path, "rb+");
    if (!fp) {
        perror("Error al abrir el disco virtual");
        return 1;
    }

    Superbloque sb;
    if (read_superblock(fp, &sb) != 0) {
        fclose(fp);
        return 1;
    }

    uint32_t inode_idx, entry_idx;
    if (find_dir_entry(fp, &sb, virtual_filename, &inode_idx, &entry_idx) != 0) {
        fprintf(stderr, "Error: El archivo '%s' no existe en el sistema virtual.\n", virtual_filename);
        fclose(fp);
        return 1;
    }

    Inodo inodo;
    if (read_inode(fp, &sb, inode_idx, &inodo) != 0 || !inodo.ocupado) {
        fprintf(stderr, "Error: Nodo-i inválido.\n");
        fclose(fp);
        return 1;
    }

    /* 1. Liberar bloques directos */
    for (uint32_t i = 0; i < DIRECT_PTRS; i++) {
        if (inodo.directos[i] != INVALID_BLOCK) {
            free_data_block(fp, &sb, inodo.directos[i]);
        }
    }

    /* 2. Liberar bloque indirecto simple y sus bloques de datos */
    if (inodo.indirecto_simple != INVALID_BLOCK) {
        uint32_t idx_block[PTRS_PER_BLOCK];
        if (read_block(fp, inodo.indirecto_simple, idx_block) == 0) {
            for (uint32_t i = 0; i < PTRS_PER_BLOCK; i++) {
                if (idx_block[i] != INVALID_BLOCK) {
                    free_data_block(fp, &sb, idx_block[i]);
                }
            }
        }
        free_data_block(fp, &sb, inodo.indirecto_simple);
    }

    /* 3. Liberar bloque indirecto doble (Nivel 1 -> Nivel 2 -> Datos) */
    if (inodo.indirecto_doble != INVALID_BLOCK) {
        uint32_t l1_block[PTRS_PER_BLOCK];
        if (read_block(fp, inodo.indirecto_doble, l1_block) == 0) {
            for (uint32_t i = 0; i < PTRS_PER_BLOCK; i++) {
                if (l1_block[i] != INVALID_BLOCK) {
                    uint32_t l2_block[PTRS_PER_BLOCK];
                    if (read_block(fp, l1_block[i], l2_block) == 0) {
                        for (uint32_t j = 0; j < PTRS_PER_BLOCK; j++) {
                            if (l2_block[j] != INVALID_BLOCK) {
                                free_data_block(fp, &sb, l2_block[j]);
                            }
                        }
                    }
                    free_data_block(fp, &sb, l1_block[i]);
                }
            }
        }
        free_data_block(fp, &sb, inodo.indirecto_doble);
    }

    /* 4. Limpiar nodo-i, liberar bit de nodo-i, limpiar directorio y actualizar superbloque */
    memset(&inodo, 0, sizeof(Inodo));
    write_inode(fp, &sb, inode_idx, &inodo);
    free_inode(fp, &sb, inode_idx);
    remove_dir_entry(fp, &sb, entry_idx);
    write_superblock(fp, &sb);

    fclose(fp);
    printf("Archivo '%s' eliminado y todos sus recursos liberados correctamente.\n", virtual_filename);
    return 0;
}
