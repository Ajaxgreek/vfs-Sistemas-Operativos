#include "vfs.h"
#include <string.h>
#include <stdlib.h>

/* Calcula cuántos bloques de índices requiere un archivo según su cantidad de bloques de datos */
static uint32_t calc_index_blocks_needed(uint32_t data_blocks) {
    if (data_blocks <= DIRECT_PTRS) {
        return 0;
    }
    uint32_t rem = data_blocks - DIRECT_PTRS;
    if (rem <= PTRS_PER_BLOCK) {
        return 1; /* Solo 1 bloque indirecto simple */
    }
    rem -= PTRS_PER_BLOCK;
    uint32_t l2_blocks = (rem + PTRS_PER_BLOCK - 1) / PTRS_PER_BLOCK;
    return 1 + 1 + l2_blocks; /* 1 indirecto simple + 1 indirecto doble L1 + N bloques L2 */
}

/* Obtiene o asigna el bloque físico correspondiente al índice lógico `logical_idx` de un archivo */
static int get_or_alloc_file_block(FILE *fp, Superbloque *sb, Inodo *inodo, uint32_t logical_idx, bool allocate, uint32_t *out_phys_block) {
    /* 1. Apuntadores Directos (0 .. 9) */
    if (logical_idx < DIRECT_PTRS) {
        if (allocate && inodo->directos[logical_idx] == INVALID_BLOCK) {
            if (alloc_data_block(fp, sb, &inodo->directos[logical_idx]) != 0) return -1;
        }
        *out_phys_block = inodo->directos[logical_idx];
        return 0;
    }

    logical_idx -= DIRECT_PTRS;

    /* 2. Apuntador Indirecto Simple (0 .. 255) */
    if (logical_idx < PTRS_PER_BLOCK) {
        if (allocate && inodo->indirecto_simple == INVALID_BLOCK) {
            if (alloc_data_block(fp, sb, &inodo->indirecto_simple) != 0) return -1;
        }
        if (inodo->indirecto_simple == INVALID_BLOCK) return -1;

        uint32_t idx_block[PTRS_PER_BLOCK];
        if (read_block(fp, inodo->indirecto_simple, idx_block) != 0) return -1;

        if (allocate && idx_block[logical_idx] == INVALID_BLOCK) {
            if (alloc_data_block(fp, sb, &idx_block[logical_idx]) != 0) return -1;
            if (write_block(fp, inodo->indirecto_simple, idx_block) != 0) return -1;
        }
        *out_phys_block = idx_block[logical_idx];
        return 0;
    }

    logical_idx -= PTRS_PER_BLOCK;

    /* 3. Apuntador Indirecto Doble (0 .. 65535) */
    uint32_t l1_idx = logical_idx / PTRS_PER_BLOCK;
    uint32_t l2_idx = logical_idx % PTRS_PER_BLOCK;

    if (l1_idx >= PTRS_PER_BLOCK) return -1; /* Excede capacidad máxima */

    if (allocate && inodo->indirecto_doble == INVALID_BLOCK) {
        if (alloc_data_block(fp, sb, &inodo->indirecto_doble) != 0) return -1;
    }
    if (inodo->indirecto_doble == INVALID_BLOCK) return -1;

    uint32_t l1_block[PTRS_PER_BLOCK];
    if (read_block(fp, inodo->indirecto_doble, l1_block) != 0) return -1;

    if (allocate && l1_block[l1_idx] == INVALID_BLOCK) {
        if (alloc_data_block(fp, sb, &l1_block[l1_idx]) != 0) return -1;
        if (write_block(fp, inodo->indirecto_doble, l1_block) != 0) return -1;
    }
    if (l1_block[l1_idx] == INVALID_BLOCK) return -1;

    uint32_t l2_block[PTRS_PER_BLOCK];
    if (read_block(fp, l1_block[l1_idx], l2_block) != 0) return -1;

    if (allocate && l2_block[l2_idx] == INVALID_BLOCK) {
        if (alloc_data_block(fp, sb, &l2_block[l2_idx]) != 0) return -1;
        if (write_block(fp, l1_block[l1_idx], l2_block) != 0) return -1;
    }

    *out_phys_block = l2_block[l2_idx];
    return 0;
}

static int copy_real_to_virtual(const char *disk_path, const char *host_src, const char *virt_dst) {
    if (strlen(virt_dst) >= MAX_FILENAME_LEN) {
        fprintf(stderr, "Error: El nombre destino '%s' excede los %d caracteres permitidos.\n", virt_dst, MAX_FILENAME_LEN - 1);
        return 1;
    }

    FILE *f_host = fopen(host_src, "rb");
    if (!f_host) {
        perror("Error al abrir el archivo origen del sistema anfitrión");
        return 1;
    }

    fseek(f_host, 0, SEEK_END);
    long file_size = ftell(f_host);
    fseek(f_host, 0, SEEK_SET);

    if (file_size < 0) {
        fclose(f_host);
        return 1;
    }

    uint64_t max_file_size = (uint64_t)(DIRECT_PTRS + PTRS_PER_BLOCK + (PTRS_PER_BLOCK * PTRS_PER_BLOCK)) * BLOCK_SIZE;
    if ((uint64_t)file_size > max_file_size) {
        fprintf(stderr, "Error: El archivo excede la capacidad máxima de un nodo-i (~64.26 MB).\n");
        fclose(f_host);
        return 1;
    }

    FILE *f_vfs = fopen(disk_path, "rb+");
    if (!f_vfs) {
        perror("Error al abrir el disco virtual");
        fclose(f_host);
        return 1;
    }

    Superbloque sb;
    if (read_superblock(f_vfs, &sb) != 0) {
        fclose(f_host);
        fclose(f_vfs);
        return 1;
    }

    /* Validar nombre duplicado */
    if (find_dir_entry(f_vfs, &sb, virt_dst, NULL, NULL) == 0) {
        fprintf(stderr, "Error: Ya existe un archivo llamado '%s' en el sistema virtual.\n", virt_dst);
        fclose(f_host);
        fclose(f_vfs);
        return 1;
    }

    /* Validar espacio y nodos-i disponibles */
    uint32_t data_blocks_needed = (file_size == 0) ? 0 : ((uint32_t)file_size + BLOCK_SIZE - 1) / BLOCK_SIZE;
    uint32_t index_blocks_needed = calc_index_blocks_needed(data_blocks_needed);
    uint32_t total_blocks_needed = data_blocks_needed + index_blocks_needed;

    if (sb.free_inodes == 0) {
        fprintf(stderr, "Error: No hay nodos-i libres disponibles.\n");
        fclose(f_host);
        fclose(f_vfs);
        return 1;
    }

    if (sb.free_blocks < total_blocks_needed) {
        fprintf(stderr, "Error: Espacio insuficiente. Se requieren %u bloques (%u datos + %u índices), disponibles: %u.\n",
                total_blocks_needed, data_blocks_needed, index_blocks_needed, sb.free_blocks);
        fclose(f_host);
        fclose(f_vfs);
        return 1;
    }

    /* Reservar nodo-i */
    uint32_t inode_idx;
    if (alloc_inode(f_vfs, &sb, &inode_idx) != 0) {
        fprintf(stderr, "Error interno al asignar nodo-i.\n");
        fclose(f_host);
        fclose(f_vfs);
        return 1;
    }

    Inodo inodo;
    memset(&inodo, 0, sizeof(Inodo));
    inodo.ocupado = 1;
    inodo.tam_bytes = (uint32_t)file_size;
    inodo.bloques_datos = data_blocks_needed;
    inodo.fecha_creacion = (int64_t)time(NULL);

    /* Transferir bloque por bloque */
    uint8_t buffer[BLOCK_SIZE];
    for (uint32_t i = 0; i < data_blocks_needed; i++) {
        memset(buffer, 0, BLOCK_SIZE);
        size_t bytes_read = fread(buffer, 1, BLOCK_SIZE, f_host);
        if (bytes_read == 0 && ferror(f_host)) {
            fprintf(stderr, "Error leyendo archivo origen.\n");
            fclose(f_host);
            fclose(f_vfs);
            return 1;
        }

        uint32_t phys_block;
        if (get_or_alloc_file_block(f_vfs, &sb, &inodo, i, true, &phys_block) != 0) {
            fprintf(stderr, "Error asignando bloque de datos.\n");
            fclose(f_host);
            fclose(f_vfs);
            return 1;
        }

        if (write_block(f_vfs, phys_block, buffer) != 0) {
            fprintf(stderr, "Error escribiendo bloque de datos en VFS.\n");
            fclose(f_host);
            fclose(f_vfs);
            return 1;
        }
    }

    /* Persistir nodo-i, entrada de directorio y superbloque */
    write_inode(f_vfs, &sb, inode_idx, &inodo);
    add_dir_entry(f_vfs, &sb, virt_dst, inode_idx);
    write_superblock(f_vfs, &sb);

    fclose(f_host);
    fclose(f_vfs);
    printf("Archivo '%s' copiado al disco virtual como '%s' (%u bytes, %u bloques datos, %u bloques índices).\n",
           host_src, virt_dst, inodo.tam_bytes, data_blocks_needed, index_blocks_needed);
    return 0;
}

static int copy_virtual_to_real(const char *disk_path, const char *virt_src, const char *host_dst) {
    FILE *f_vfs = fopen(disk_path, "rb");
    if (!f_vfs) {
        perror("Error al abrir el disco virtual");
        return 1;
    }

    Superbloque sb;
    if (read_superblock(f_vfs, &sb) != 0) {
        fclose(f_vfs);
        return 1;
    }

    uint32_t inode_idx;
    if (find_dir_entry(f_vfs, &sb, virt_src, &inode_idx, NULL) != 0) {
        fprintf(stderr, "Error: El archivo '%s' no existe en el sistema virtual.\n", virt_src);
        fclose(f_vfs);
        return 1;
    }

    Inodo inodo;
    if (read_inode(f_vfs, &sb, inode_idx, &inodo) != 0 || !inodo.ocupado) {
        fprintf(stderr, "Error: Nodo-i corrupto o no asignado.\n");
        fclose(f_vfs);
        return 1;
    }

    FILE *f_host = fopen(host_dst, "wb");
    if (!f_host) {
        perror("Error al crear el archivo destino en el sistema anfitrión");
        fclose(f_vfs);
        return 1;
    }

    uint32_t bytes_remaining = inodo.tam_bytes;
    uint8_t buffer[BLOCK_SIZE];

    for (uint32_t i = 0; i < inodo.bloques_datos; i++) {
        uint32_t phys_block;
        if (get_or_alloc_file_block(f_vfs, &sb, &inodo, i, false, &phys_block) != 0) {
            fprintf(stderr, "Error resolviendo bloque lógico %u.\n", i);
            fclose(f_host);
            fclose(f_vfs);
            return 1;
        }

        if (read_block(f_vfs, phys_block, buffer) != 0) {
            fprintf(stderr, "Error leyendo bloque físico %u.\n", phys_block);
            fclose(f_host);
            fclose(f_vfs);
            return 1;
        }

        uint32_t to_write = (bytes_remaining < BLOCK_SIZE) ? bytes_remaining : BLOCK_SIZE;
        if (fwrite(buffer, 1, to_write, f_host) != to_write) {
            perror("Error escribiendo en archivo destino");
            fclose(f_host);
            fclose(f_vfs);
            return 1;
        }
        bytes_remaining -= to_write;
    }

    fclose(f_host);
    fclose(f_vfs);
    printf("Archivo '%s' extraído exitosamente hacia '%s' (%u bytes).\n", virt_src, host_dst, inodo.tam_bytes);
    return 0;
}

int cmd_copiar(const char *mode, const char *disk_path, const char *src, const char *dst) {
    if (strcmp(mode, "rv") == 0) {
        return copy_real_to_virtual(disk_path, src, dst);
    } else if (strcmp(mode, "vr") == 0) {
        return copy_virtual_to_real(disk_path, src, dst);
    } else {
        fprintf(stderr, "Error: Modo de copia inválido '%s'. Use 'rv' o 'vr'.\n", mode);
        return 1;
    }
}
