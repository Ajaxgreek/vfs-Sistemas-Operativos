#include "vfs.h"
#include <string.h>
#include <unistd.h>
#include <ctype.h>

int cmd_formatear(const char *disk_path, uint32_t size_mb, bool force) {
    if (size_mb == 0) {
        fprintf(stderr, "Error: El tamaño del disco debe ser mayor a 0 MB.\n");
        return 1;
    }

    /* Verificar existencia previa */
    if (!force && access(disk_path, F_OK) == 0) {
        printf("El archivo '%s' ya existe. ¿Desea sobrescribirlo? (s/n): ", disk_path);
        int resp = getchar();
        if (tolower(resp) != 's') {
            printf("Operación cancelada.\n");
            return 0;
        }
    }

    uint32_t total_blocks = (size_mb * 1024 * 1024) / BLOCK_SIZE;
    
    /* Cálculo dinámico de bloques de control */
    uint32_t sb_blocks = 1;
    uint32_t inode_bmp_blocks = 1;
    /* Bits necesarios para total_blocks (aprox) -> 1 bloque cubre 8192 bloques (8 MB) */
    uint32_t data_bmp_blocks = (total_blocks + (BLOCK_SIZE * 8) - 1) / (BLOCK_SIZE * 8);
    uint32_t inode_table_blocks = (NUM_INODES * sizeof(Inodo)) / BLOCK_SIZE; /* 8 bloques */
    uint32_t root_dir_blocks = DIR_BLOCKS; /* 4 bloques */

    uint32_t control_blocks = sb_blocks + inode_bmp_blocks + data_bmp_blocks + inode_table_blocks + root_dir_blocks;

    if (total_blocks <= control_blocks + 10) {
        fprintf(stderr, "Error: Tamaño insuficiente. Se requieren al menos %u bloques para control y datos.\n", control_blocks + 10);
        return 1;
    }

    FILE *fp = fopen(disk_path, "wb+");
    if (!fp) {
        perror("Error al crear el archivo de disco virtual");
        return 1;
    }

    /* Inicializar todo el archivo en ceros bloque por bloque */
    uint8_t zero_block[BLOCK_SIZE] = {0};
    for (uint32_t i = 0; i < total_blocks; i++) {
        if (fwrite(zero_block, 1, BLOCK_SIZE, fp) != BLOCK_SIZE) {
            perror("Error escribiendo bloques iniciales");
            fclose(fp);
            return 1;
        }
    }

    /* Configurar Superbloque */
    Superbloque sb;
    memset(&sb, 0, sizeof(Superbloque));
    strncpy(sb.magic, MAGIC_STR, MAGIC_LEN);
    sb.block_size = BLOCK_SIZE;
    sb.total_blocks = total_blocks;
    sb.total_inodes = NUM_INODES;
    sb.free_inodes = NUM_INODES;
    
    sb.start_inode_bitmap = 1;
    sb.start_data_bitmap  = sb.start_inode_bitmap + inode_bmp_blocks;
    sb.start_inode_table  = sb.start_data_bitmap + data_bmp_blocks;
    sb.start_root_dir     = sb.start_inode_table + inode_table_blocks;
    sb.start_data_area    = sb.start_root_dir + root_dir_blocks;
    
    sb.free_blocks = total_blocks - sb.start_data_area;

    if (write_superblock(fp, &sb) != 0) {
        fprintf(stderr, "Error al escribir el Superbloque.\n");
        fclose(fp);
        return 1;
    }

    fclose(fp);
    printf("Disco virtual '%s' formateado exitosamente (%u MB, %u bloques totales, %u bloques de datos libres).\n",
           disk_path, size_mb, sb.total_blocks, sb.free_blocks);
    return 0;
}
