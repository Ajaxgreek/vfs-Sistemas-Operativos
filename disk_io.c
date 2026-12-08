#include "vfs.h"
#include <string.h>
#include <stdlib.h>

int read_block(FILE *fp, uint32_t block_num, void *buffer) {
    if (fseek(fp, (long)block_num * BLOCK_SIZE, SEEK_SET) != 0) return -1;
    if (fread(buffer, 1, BLOCK_SIZE, fp) != BLOCK_SIZE) return -1;
    return 0;
}

int write_block(FILE *fp, uint32_t block_num, const void *buffer) {
    if (fseek(fp, (long)block_num * BLOCK_SIZE, SEEK_SET) != 0) return -1;
    if (fwrite(buffer, 1, BLOCK_SIZE, fp) != BLOCK_SIZE) return -1;
    fflush(fp);
    return 0;
}

int read_superblock(FILE *fp, Superbloque *sb) {
    if (read_block(fp, 0, sb) != 0) return -1;
    if (strncmp(sb->magic, MAGIC_STR, MAGIC_LEN) != 0) {
        fprintf(stderr, "Error: El archivo no tiene un formato VFS válido.\n");
        return -1;
    }
    return 0;
}

int write_superblock(FILE *fp, const Superbloque *sb) {
    return write_block(fp, 0, sb);
}

int read_inode(FILE *fp, const Superbloque *sb, uint32_t inode_idx, Inodo *inodo) {
    if (inode_idx >= sb->total_inodes) return -1;
    long offset = (long)sb->start_inode_table * BLOCK_SIZE + (long)inode_idx * sizeof(Inodo);
    if (fseek(fp, offset, SEEK_SET) != 0) return -1;
    if (fread(inodo, 1, sizeof(Inodo), fp) != sizeof(Inodo)) return -1;
    return 0;
}

int write_inode(FILE *fp, const Superbloque *sb, uint32_t inode_idx, const Inodo *inodo) {
    if (inode_idx >= sb->total_inodes) return -1;
    long offset = (long)sb->start_inode_table * BLOCK_SIZE + (long)inode_idx * sizeof(Inodo);
    if (fseek(fp, offset, SEEK_SET) != 0) return -1;
    if (fwrite(inodo, 1, sizeof(Inodo), fp) != sizeof(Inodo)) return -1;
    fflush(fp);
    return 0;
}

int alloc_inode(FILE *fp, Superbloque *sb, uint32_t *out_idx) {
    if (sb->free_inodes == 0) return -1;

    uint8_t bitmap[BLOCK_SIZE];
    if (read_block(fp, sb->start_inode_bitmap, bitmap) != 0) return -1;

    for (uint32_t i = 0; i < sb->total_inodes; i++) {
        uint32_t byte_idx = i / 8;
        uint8_t bit_mask = (1 << (i % 8));
        if ((bitmap[byte_idx] & bit_mask) == 0) {
            bitmap[byte_idx] |= bit_mask;
            if (write_block(fp, sb->start_inode_bitmap, bitmap) != 0) return -1;
            sb->free_inodes--;
            *out_idx = i;
            return 0;
        }
    }
    return -1;
}

int free_inode(FILE *fp, Superbloque *sb, uint32_t inode_idx) {
    if (inode_idx >= sb->total_inodes) return -1;

    uint8_t bitmap[BLOCK_SIZE];
    if (read_block(fp, sb->start_inode_bitmap, bitmap) != 0) return -1;

    uint32_t byte_idx = inode_idx / 8;
    uint8_t bit_mask = (1 << (inode_idx % 8));

    if (bitmap[byte_idx] & bit_mask) {
        bitmap[byte_idx] &= ~bit_mask;
        if (write_block(fp, sb->start_inode_bitmap, bitmap) != 0) return -1;
        sb->free_inodes++;
    }
    return 0;
}

int alloc_data_block(FILE *fp, Superbloque *sb, uint32_t *out_block) {
    if (sb->free_blocks == 0) return -1;

    uint32_t total_data_blocks = sb->total_blocks - sb->start_data_area;
    uint32_t bitmap_blocks = sb->start_inode_table - sb->start_data_bitmap;
    uint8_t bitmap[BLOCK_SIZE];

    for (uint32_t b = 0; b < bitmap_blocks; b++) {
        if (read_block(fp, sb->start_data_bitmap + b, bitmap) != 0) return -1;
        
        for (uint32_t byte_idx = 0; byte_idx < BLOCK_SIZE; byte_idx++) {
            if (bitmap[byte_idx] != 0xFF) { /* Hay al menos un bit libre en este byte */
                for (uint8_t bit = 0; bit < 8; bit++) {
                    uint32_t rel_block = (b * BLOCK_SIZE * 8) + (byte_idx * 8) + bit;
                    if (rel_block >= total_data_blocks) return -1;
                    
                    uint8_t mask = (1 << bit);
                    if ((bitmap[byte_idx] & mask) == 0) {
                        bitmap[byte_idx] |= mask;
                        if (write_block(fp, sb->start_data_bitmap + b, bitmap) != 0) return -1;
                        sb->free_blocks--;
                        *out_block = sb->start_data_area + rel_block;
                        
                        /* Limpiar el bloque recién asignado con ceros */
                        uint8_t zero_buf[BLOCK_SIZE] = {0};
                        write_block(fp, *out_block, zero_buf);
                        return 0;
                    }
                }
            }
        }
    }
    return -1;
}

int free_data_block(FILE *fp, Superbloque *sb, uint32_t block_num) {
    if (block_num < sb->start_data_area || block_num >= sb->total_blocks) return -1;

    uint32_t rel_block = block_num - sb->start_data_area;
    uint32_t bitmap_block_offset = rel_block / (BLOCK_SIZE * 8);
    uint32_t bit_in_block = rel_block % (BLOCK_SIZE * 8);
    uint32_t byte_idx = bit_in_block / 8;
    uint8_t mask = (1 << (bit_in_block % 8));

    uint8_t bitmap[BLOCK_SIZE];
    uint32_t target_bitmap_block = sb->start_data_bitmap + bitmap_block_offset;
    if (read_block(fp, target_bitmap_block, bitmap) != 0) return -1;

    if (bitmap[byte_idx] & mask) {
        bitmap[byte_idx] &= ~mask;
        if (write_block(fp, target_bitmap_block, bitmap) != 0) return -1;
        sb->free_blocks++;
    }
    return 0;
}

int find_dir_entry(FILE *fp, const Superbloque *sb, const char *filename, uint32_t *out_inode_idx, uint32_t *out_entry_idx) {
    uint8_t block_buf[BLOCK_SIZE];
    EntradaDir *entries = (EntradaDir *)block_buf;

    for (uint32_t b = 0; b < DIR_BLOCKS; b++) {
        if (read_block(fp, sb->start_root_dir + b, block_buf) != 0) return -1;
        for (uint32_t i = 0; i < DIR_ENTRIES_PER_BLOCK; i++) {
            if (entries[i].nombre[0] != '\0' && strncmp(entries[i].nombre, filename, MAX_FILENAME_LEN) == 0) {
                if (out_inode_idx) *out_inode_idx = entries[i].num_inodo;
                if (out_entry_idx) *out_entry_idx = b * DIR_ENTRIES_PER_BLOCK + i;
                return 0; /* Encontrado */
            }
        }
    }
    return -1; /* No encontrado */
}

int add_dir_entry(FILE *fp, const Superbloque *sb, const char *filename, uint32_t inode_idx) {
    uint8_t block_buf[BLOCK_SIZE];
    EntradaDir *entries = (EntradaDir *)block_buf;

    for (uint32_t b = 0; b < DIR_BLOCKS; b++) {
        if (read_block(fp, sb->start_root_dir + b, block_buf) != 0) return -1;
        for (uint32_t i = 0; i < DIR_ENTRIES_PER_BLOCK; i++) {
            if (entries[i].nombre[0] == '\0') {
                memset(entries[i].nombre, 0, MAX_FILENAME_LEN);
                strncpy(entries[i].nombre, filename, MAX_FILENAME_LEN - 1);
                entries[i].num_inodo = inode_idx;
                return write_block(fp, sb->start_root_dir + b, block_buf);
            }
        }
    }
    return -1; /* Directorio lleno */
}

int remove_dir_entry(FILE *fp, const Superbloque *sb, uint32_t entry_idx) {
    uint32_t b = entry_idx / DIR_ENTRIES_PER_BLOCK;
    uint32_t i = entry_idx % DIR_ENTRIES_PER_BLOCK;
    if (b >= DIR_BLOCKS) return -1;

    uint8_t block_buf[BLOCK_SIZE];
    if (read_block(fp, sb->start_root_dir + b, block_buf) != 0) return -1;
    
    EntradaDir *entries = (EntradaDir *)block_buf;
    memset(&entries[i], 0, sizeof(EntradaDir));
    return write_block(fp, sb->start_root_dir + b, block_buf);
}
