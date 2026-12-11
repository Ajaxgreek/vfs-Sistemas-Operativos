#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#define BLOCK_SIZE 1024
#define PTRS_PER_BLOCK (BLOCK_SIZE / (int)sizeof(int)) // 256 apuntadores int por bloque
#define DIRECT_PTRS 10
#define MAX_INODES 256
#define MAX_NAME 60
#define MAGIC_FS 0x4653314B // "FS1K"

typedef struct {
    uint32_t magic;
    int total_blocks;
    int block_size;
    int num_inodes;
    int bitmap_start_block;
    int bitmap_blocks;
    int inode_start_block;
    int inode_blocks;
    int data_start_block;
} Superblock;

typedef struct {
    int used;
    int is_dir;
    int size;
    int direct[DIRECT_PTRS];
    int double_indirect; // Apunta a bloque de punteros int -> bloques de punteros int -> bloques de datos
} Inodo;

typedef struct {
    int used;
    int inode_num;
    char name[MAX_NAME];
} DirEntry;

// Lee exactamente 1 bloque (1024 bytes) del disco virtual
static int read_block(FILE *fp, int block_num, void *buf) {
    long offset = (long)block_num * BLOCK_SIZE;
    if (fseek(fp, offset, SEEK_SET) != 0) return -1;
    size_t n = fread(buf, 1, BLOCK_SIZE, fp);
    if (n < BLOCK_SIZE) {
        memset((char *)buf + n, 0, BLOCK_SIZE - n);
    }
    return 0;
}

// Escribe exactamente 1 bloque (1024 bytes) en el disco virtual
static int write_block(FILE *fp, int block_num, const void *buf) {
    long offset = (long)block_num * BLOCK_SIZE;
    if (fseek(fp, offset, SEEK_SET) != 0) return -1;
    if (fwrite(buf, 1, BLOCK_SIZE, fp) != BLOCK_SIZE) return -1;
    return 0;
}

static int load_superblock(FILE *fp, Superblock *sb) {
    uint8_t buf[BLOCK_SIZE];
    if (read_block(fp, 0, buf) != 0) return -1;
    memcpy(sb, buf, sizeof(Superblock));
    if (sb->magic != MAGIC_FS || sb->block_size != BLOCK_SIZE) {
        fprintf(stderr, "Error: El archivo no tiene un formato de sistema de archivos valido.\n");
        return -1;
    }
    return 0;
}

static int save_superblock(FILE *fp, const Superblock *sb) {
    uint8_t buf[BLOCK_SIZE];
    memset(buf, 0, BLOCK_SIZE);
    memcpy(buf, sb, sizeof(Superblock));
    return write_block(fp, 0, buf);
}

static int get_bit(const uint8_t *bitmap, int idx) {
    return (bitmap[idx / 8] >> (idx % 8)) & 1;
}

static void set_bit(uint8_t *bitmap, int idx, int val) {
    if (val) bitmap[idx / 8] |= (uint8_t)(1u << (idx % 8));
    else     bitmap[idx / 8] &= (uint8_t)~(1u << (idx % 8));
}

static int load_bitmap(FILE *fp, const Superblock *sb, uint8_t **bitmap_out) {
    size_t bytes = (size_t)sb->bitmap_blocks * BLOCK_SIZE;
    uint8_t *bm = malloc(bytes);
    if (!bm) return -1;
    for (int b = 0; b < sb->bitmap_blocks; b++) {
        if (read_block(fp, sb->bitmap_start_block + b, bm + (size_t)b * BLOCK_SIZE) != 0) {
            free(bm);
            return -1;
        }
    }
    *bitmap_out = bm;
    return 0;
}

static int save_bitmap(FILE *fp, const Superblock *sb, const uint8_t *bitmap) {
    for (int b = 0; b < sb->bitmap_blocks; b++) {
        if (write_block(fp, sb->bitmap_start_block + b, bitmap + (size_t)b * BLOCK_SIZE) != 0) {
            return -1;
        }
    }
    return 0;
}

static int read_inode(FILE *fp, const Superblock *sb, int inum, Inodo *ino) {
    if (inum < 0 || inum >= sb->num_inodes) return -1;
    int inodes_per_block = BLOCK_SIZE / (int)sizeof(Inodo);
    int blk = sb->inode_start_block + (inum / inodes_per_block);
    int idx = inum % inodes_per_block;
    uint8_t buf[BLOCK_SIZE];
    if (read_block(fp, blk, buf) != 0) return -1;
    Inodo *arr = (Inodo *)buf;
    *ino = arr[idx];
    return 0;
}

static int write_inode(FILE *fp, const Superblock *sb, int inum, const Inodo *ino) {
    if (inum < 0 || inum >= sb->num_inodes) return -1;
    int inodes_per_block = BLOCK_SIZE / (int)sizeof(Inodo);
    int blk = sb->inode_start_block + (inum / inodes_per_block);
    int idx = inum % inodes_per_block;
    uint8_t buf[BLOCK_SIZE];
    if (read_block(fp, blk, buf) != 0) return -1;
    Inodo *arr = (Inodo *)buf;
    arr[idx] = *ino;
    return write_block(fp, blk, buf);
}

static int alloc_block(FILE *fp, const Superblock *sb, uint8_t *bitmap) {
    for (int b = sb->data_start_block; b < sb->total_blocks; b++) {
        if (!get_bit(bitmap, b)) {
            set_bit(bitmap, b, 1);
            uint8_t zero[BLOCK_SIZE];
            memset(zero, 0, BLOCK_SIZE);
            write_block(fp, b, zero);
            return b;
        }
    }
    return -1;
}

static void free_block(const Superblock *sb, uint8_t *bitmap, int b) {
    if (b >= sb->data_start_block && b < sb->total_blocks) {
        set_bit(bitmap, b, 0);
    }
}

static int alloc_inode(FILE *fp, const Superblock *sb) {
    Inodo tmp;
    for (int i = 1; i < sb->num_inodes; i++) { // Inodo 0 es root
        if (read_inode(fp, sb, i, &tmp) == 0 && !tmp.used) {
            return i;
        }
    }
    return -1;
}

static int get_data_block(FILE *fp, const Superblock *sb, uint8_t *bitmap,
                          Inodo *ino, int logical_block, int allocate) {
    if (logical_block < 0) return -1;

    if (logical_block < DIRECT_PTRS) {
        if (ino->direct[logical_block] == -1) {
            if (!allocate) return -1;
            int nb = alloc_block(fp, sb, bitmap);
            if (nb < 0) return -1;
            ino->direct[logical_block] = nb;
        }
        return ino->direct[logical_block];
    }

    int rel = logical_block - DIRECT_PTRS;
    int max_dind = PTRS_PER_BLOCK * PTRS_PER_BLOCK;
    if (rel >= max_dind) {
        fprintf(stderr, "Error: Archivo excede capacidad de indirecto doble.\n");
        return -1;
    }

    int l1_idx = rel / PTRS_PER_BLOCK;
    int l2_idx = rel % PTRS_PER_BLOCK;

    int l1_ptrs[PTRS_PER_BLOCK];
    if (ino->double_indirect == -1) {
        if (!allocate) return -1;
        int dind_blk = alloc_block(fp, sb, bitmap);
        if (dind_blk < 0) return -1;
        ino->double_indirect = dind_blk;
        for (int k = 0; k < PTRS_PER_BLOCK; k++) l1_ptrs[k] = -1;
        write_block(fp, ino->double_indirect, l1_ptrs);
    } else {
        read_block(fp, ino->double_indirect, l1_ptrs);
    }

    int l2_ptrs[PTRS_PER_BLOCK];
    if (l1_ptrs[l1_idx] == -1) {
        if (!allocate) return -1;
        int l2_blk = alloc_block(fp, sb, bitmap);
        if (l2_blk < 0) return -1;
        l1_ptrs[l1_idx] = l2_blk;
        write_block(fp, ino->double_indirect, l1_ptrs);
        for (int k = 0; k < PTRS_PER_BLOCK; k++) l2_ptrs[k] = -1;
        write_block(fp, l1_ptrs[l1_idx], l2_ptrs);
    } else {
        read_block(fp, l1_ptrs[l1_idx], l2_ptrs);
    }

    if (l2_ptrs[l2_idx] == -1) {
        if (!allocate) return -1;
        int data_blk = alloc_block(fp, sb, bitmap);
        if (data_blk < 0) return -1;
        l2_ptrs[l2_idx] = data_blk;
        write_block(fp, l1_ptrs[l1_idx], l2_ptrs);
    }

    return l2_ptrs[l2_idx];
}

static void free_inode_blocks(FILE *fp, const Superblock *sb, uint8_t *bitmap, Inodo *ino) {
    for (int i = 0; i < DIRECT_PTRS; i++) {
        if (ino->direct[i] != -1) {
            free_block(sb, bitmap, ino->direct[i]);
            ino->direct[i] = -1;
        }
    }

    if (ino->double_indirect != -1) {
        int l1_ptrs[PTRS_PER_BLOCK];
        read_block(fp, ino->double_indirect, l1_ptrs);

        for (int i = 0; i < PTRS_PER_BLOCK; i++) {
            if (l1_ptrs[i] != -1) {
                int l2_ptrs[PTRS_PER_BLOCK];
                read_block(fp, l1_ptrs[i], l2_ptrs);
                for (int j = 0; j < PTRS_PER_BLOCK; j++) {
                    if (l2_ptrs[j] != -1) {
                        free_block(sb, bitmap, l2_ptrs[j]);
                    }
                }
                free_block(sb, bitmap, l1_ptrs[i]);
            }
        }
        free_block(sb, bitmap, ino->double_indirect);
        ino->double_indirect = -1;
    }
}

static int find_in_root(FILE *fp, const Superblock *sb, uint8_t *bitmap, const char *name) {
    Inodo root;
    if (read_inode(fp, sb, 0, &root) != 0) return -1;

    int entries_per_block = BLOCK_SIZE / (int)sizeof(DirEntry);
    int total_blocks = (root.size + BLOCK_SIZE - 1) / BLOCK_SIZE;

    for (int lb = 0; lb < total_blocks; lb++) {
        int blk = get_data_block(fp, sb, bitmap, &root, lb, 0);
        if (blk < 0) break;
        uint8_t buf[BLOCK_SIZE];
        read_block(fp, blk, buf);
        DirEntry *entries = (DirEntry *)buf;
        for (int e = 0; e < entries_per_block; e++) {
            if (entries[e].used && strcmp(entries[e].name, name) == 0) {
                return entries[e].inode_num;
            }
        }
    }
    return -1;
}

static int add_to_root(FILE *fp, const Superblock *sb, uint8_t *bitmap, const char *name, int inum) {
    if (strlen(name) >= MAX_NAME) {
        fprintf(stderr, "Error: Nombre demasiado largo.\n");
        return -1;
    }
    if (find_in_root(fp, sb, bitmap, name) != -1) {
        fprintf(stderr, "Error: Ya existe '%s' en el disco.\n", name);
        return -1;
    }

    Inodo root;
    read_inode(fp, sb, 0, &root);

    int entries_per_block = BLOCK_SIZE / (int)sizeof(DirEntry);
    int max_entries = (root.size / (int)sizeof(DirEntry)) + 1;
    int free_slot = -1;

    int existing_slots = root.size / (int)sizeof(DirEntry);
    for (int s = 0; s < existing_slots; s++) {
        int lb = s / entries_per_block;
        int off = s % entries_per_block;
        int blk = get_data_block(fp, sb, bitmap, &root, lb, 0);
        if (blk < 0) continue;
        uint8_t buf[BLOCK_SIZE];
        read_block(fp, blk, buf);
        DirEntry *entries = (DirEntry *)buf;
        if (!entries[off].used) {
            free_slot = s;
            break;
        }
    }

    int target_slot = (free_slot != -1) ? free_slot : max_entries - 1;
    int lb = target_slot / entries_per_block;
    int off = target_slot % entries_per_block;

    int blk = get_data_block(fp, sb, bitmap, &root, lb, 1);
    if (blk < 0) {
        fprintf(stderr, "Error: Sin espacio en disco para entrada de directorio.\n");
        return -1;
    }

    uint8_t buf[BLOCK_SIZE];
    read_block(fp, blk, buf);
    DirEntry *entries = (DirEntry *)buf;
    entries[off].used = 1;
    entries[off].inode_num = inum;
    strncpy(entries[off].name, name, MAX_NAME - 1);
    entries[off].name[MAX_NAME - 1] = '\0';
    write_block(fp, blk, buf);

    if (free_slot == -1) {
        root.size += (int)sizeof(DirEntry);
    }
    write_inode(fp, sb, 0, &root);
    return 0;
}

static int remove_from_root(FILE *fp, const Superblock *sb, uint8_t *bitmap, const char *name) {
    Inodo root;
    read_inode(fp, sb, 0, &root);

    int entries_per_block = BLOCK_SIZE / (int)sizeof(DirEntry);
    int existing_slots = root.size / (int)sizeof(DirEntry);

    for (int s = 0; s < existing_slots; s++) {
        int lb = s / entries_per_block;
        int off = s % entries_per_block;
        int blk = get_data_block(fp, sb, bitmap, &root, lb, 0);
        if (blk < 0) continue;
        uint8_t buf[BLOCK_SIZE];
        read_block(fp, blk, buf);
        DirEntry *entries = (DirEntry *)buf;
        if (entries[off].used && strcmp(entries[off].name, name) == 0) {
            entries[off].used = 0;
            entries[off].inode_num = -1;
            entries[off].name[0] = '\0';
            write_block(fp, blk, buf);
            return 0;
        }
    }
    return -1;
}

// 1. Formatear disco de N megabytes y crear archivo root (inodo 0)
static int cmd_formatear(int size_mb, const char *disc_path) {
    if (size_mb <= 0) {
        fprintf(stderr, "Error: El tamano en MB debe ser mayor que 0.\n");
        return -1;
    }

    FILE *fp = fopen(disc_path, "wb+");
    if (!fp) {
        perror("Error al crear archivo de disco");
        return -1;
    }

    int total_blocks = size_mb * 1024;
    int bitmap_blocks = (total_blocks + (BLOCK_SIZE * 8) - 1) / (BLOCK_SIZE * 8);
    int inode_blocks = (MAX_INODES * (int)sizeof(Inodo) + BLOCK_SIZE - 1) / BLOCK_SIZE;
    int data_start = 1 + bitmap_blocks + inode_blocks;

    if (data_start >= total_blocks) {
        fprintf(stderr, "Error: Disco demasiado pequeno para metadatos.\n");
        fclose(fp);
        return -1;
    }

    uint8_t zero_blk[BLOCK_SIZE];
    memset(zero_blk, 0, BLOCK_SIZE);
    for (int b = 0; b < total_blocks; b++) {
        if (fwrite(zero_blk, 1, BLOCK_SIZE, fp) != BLOCK_SIZE) {
            perror("Error escribiendo espacio del disco");
            fclose(fp);
            return -1;
        }
    }

    Superblock sb;
    memset(&sb, 0, sizeof(sb));
    sb.magic = MAGIC_FS;
    sb.total_blocks = total_blocks;
    sb.block_size = BLOCK_SIZE;
    sb.num_inodes = MAX_INODES;
    sb.bitmap_start_block = 1;
    sb.bitmap_blocks = bitmap_blocks;
    sb.inode_start_block = 1 + bitmap_blocks;
    sb.inode_blocks = inode_blocks;
    sb.data_start_block = data_start;

    uint8_t *bitmap = NULL;
    if (load_bitmap(fp, &sb, &bitmap) != 0) {
        fclose(fp);
        return -1;
    }

    for (int b = 0; b < data_start; b++) {
        set_bit(bitmap, b, 1);
    }

    Inodo empty_ino;
    memset(&empty_ino, 0, sizeof(empty_ino));
    for (int k = 0; k < DIRECT_PTRS; k++) empty_ino.direct[k] = -1;
    empty_ino.double_indirect = -1;
    for (int i = 0; i < sb.num_inodes; i++) {
        write_inode(fp, &sb, i, &empty_ino);
    }

    Inodo root;
    memset(&root, 0, sizeof(root));
    root.used = 1;
    root.is_dir = 1;
    root.size = 0;
    for (int k = 0; k < DIRECT_PTRS; k++) root.direct[k] = -1;
    root.double_indirect = -1;
    write_inode(fp, &sb, 0, &root);

    save_bitmap(fp, &sb, bitmap);
    save_superblock(fp, &sb);
    fflush(fp);

    free(bitmap);
    fclose(fp);

    printf("Disco '%s' formateado: %d MB (%d bloques de %d bytes), directorio root creado (inodo 0 en bloque de nodos-i %d).\n",
           disc_path, size_mb, total_blocks, BLOCK_SIZE, sb.inode_start_block);
    return 0;
}

// 2a. Copiar archivo REAL -> DISCO VIRTUAL (de 1 KB en 1 KB)
static int cmd_copy_in(const char *real_path, const char *disc_path, const char *virtual_name) {
    FILE *src = fopen(real_path, "rb");
    if (!src) {
        perror("Error abriendo archivo origen real");
        return -1;
    }

    FILE *fp = fopen(disc_path, "rb+");
    if (!fp) {
        perror("Error abriendo archivo de disco");
        fclose(src);
        return -1;
    }

    Superblock sb;
    uint8_t *bitmap = NULL;
    if (load_superblock(fp, &sb) != 0 || load_bitmap(fp, &sb, &bitmap) != 0) {
        fclose(src);
        fclose(fp);
        free(bitmap);
        return -1;
    }

    int inum = alloc_inode(fp, &sb);
    if (inum < 0) {
        fprintf(stderr, "Error: No hay nodos-i disponibles.\n");
        fclose(src);
        fclose(fp);
        free(bitmap);
        return -1;
    }

    Inodo file_ino;
    memset(&file_ino, 0, sizeof(file_ino));
    file_ino.used = 1;
    file_ino.is_dir = 0;
    file_ino.size = 0;
    for (int k = 0; k < DIRECT_PTRS; k++) file_ino.direct[k] = -1;
    file_ino.double_indirect = -1;

    uint8_t chunk[BLOCK_SIZE];
    int logical_blk = 0;
    size_t bytes_read;

    while ((bytes_read = fread(chunk, 1, BLOCK_SIZE, src)) > 0) {
        int phys_blk = get_data_block(fp, &sb, bitmap, &file_ino, logical_blk, 1);
        if (phys_blk < 0) {
            fprintf(stderr, "Error: Disco lleno al copiar '%s'.\n", real_path);
            free_inode_blocks(fp, &sb, bitmap, &file_ino);
            fclose(src);
            fclose(fp);
            free(bitmap);
            return -1;
        }

        uint8_t blk_buf[BLOCK_SIZE];
        memset(blk_buf, 0, BLOCK_SIZE);
        memcpy(blk_buf, chunk, bytes_read);
        write_block(fp, phys_blk, blk_buf);

        file_ino.size += (int)bytes_read;
        logical_blk++;
    }

    write_inode(fp, &sb, inum, &file_ino);
    if (add_to_root(fp, &sb, bitmap, virtual_name, inum) != 0) {
        free_inode_blocks(fp, &sb, bitmap, &file_ino);
        file_ino.used = 0;
        write_inode(fp, &sb, inum, &file_ino);
        fclose(src);
        fclose(fp);
        free(bitmap);
        return -1;
    }

    save_bitmap(fp, &sb, bitmap);
    fflush(fp);

    int internal_frag = (file_ino.size % BLOCK_SIZE == 0) ? 0 : (BLOCK_SIZE - (file_ino.size % BLOCK_SIZE));
    printf("Copiado '%s' -> '%s:%s' (Inodo %d, %d bytes, %d bloques, frag. interna ultimo bloque: %d B).\n",
           real_path, disc_path, virtual_name, inum, file_ino.size, logical_blk, internal_frag);

    fclose(src);
    fclose(fp);
    free(bitmap);
    return 0;
}

// 2b. Copiar archivo DISCO VIRTUAL -> REAL (o a archivo .vhd de 1 KB en 1 KB)
static int cmd_copy_out(const char *disc_path, const char *virtual_name, const char *real_path, const char *label) {
    FILE *fp = fopen(disc_path, "rb");
    if (!fp) {
        perror("Error abriendo archivo de disco");
        return -1;
    }

    Superblock sb;
    uint8_t *bitmap = NULL;
    if (load_superblock(fp, &sb) != 0 || load_bitmap(fp, &sb, &bitmap) != 0) {
        fclose(fp);
        free(bitmap);
        return -1;
    }

    int inum = find_in_root(fp, &sb, bitmap, virtual_name);
    if (inum < 0) {
        fprintf(stderr, "Error: Archivo '%s' no encontrado en '%s'.\n", virtual_name, disc_path);
        fclose(fp);
        free(bitmap);
        return -1;
    }

    Inodo file_ino;
    read_inode(fp, &sb, inum, &file_ino);

    FILE *dst = fopen(real_path, "wb");
    if (!dst) {
        perror("Error creando archivo destino");
        fclose(fp);
        free(bitmap);
        return -1;
    }

    int remaining = file_ino.size;
    int logical_blk = 0;
    uint8_t blk_buf[BLOCK_SIZE];

    while (remaining > 0) {
        int phys_blk = get_data_block(fp, &sb, bitmap, &file_ino, logical_blk, 0);
        if (phys_blk < 0) break;
        read_block(fp, phys_blk, blk_buf);
        int to_write = (remaining < BLOCK_SIZE) ? remaining : BLOCK_SIZE;
        fwrite(blk_buf, 1, (size_t)to_write, dst);
        remaining -= to_write;
        logical_blk++;
    }

    printf("[%s] Extraido '%s:%s' -> '%s' (%d bytes en %d bloques de 1 KB).\n",
           label, disc_path, virtual_name, real_path, file_ino.size, logical_blk);

    fclose(dst);
    fclose(fp);
    free(bitmap);
    return 0;
}

// 3. Listar archivos del disco virtual
static int cmd_listar(const char *disc_path) {
    FILE *fp = fopen(disc_path, "rb");
    if (!fp) {
        perror("Error abriendo archivo de disco");
        return -1;
    }

    Superblock sb;
    uint8_t *bitmap = NULL;
    if (load_superblock(fp, &sb) != 0 || load_bitmap(fp, &sb, &bitmap) != 0) {
        fclose(fp);
        free(bitmap);
        return -1;
    }

    Inodo root;
    read_inode(fp, &sb, 0, &root);

    int entries_per_block = BLOCK_SIZE / (int)sizeof(DirEntry);
    int existing_slots = root.size / (int)sizeof(DirEntry);

    printf("Contenido de '%s' (Bloque: %d B | Total bloques: %d):\n",
           disc_path, sb.block_size, sb.total_blocks);
    printf("%-8s %-12s %-28s\n", "INODO", "TAMANO(B)", "NOMBRE");
    printf("--------------------------------------------------\n");

    int count = 0;
    for (int s = 0; s < existing_slots; s++) {
        int lb = s / entries_per_block;
        int off = s % entries_per_block;
        int blk = get_data_block(fp, &sb, bitmap, &root, lb, 0);
        if (blk < 0) continue;
        uint8_t buf[BLOCK_SIZE];
        read_block(fp, blk, buf);
        DirEntry *entries = (DirEntry *)buf;
        if (entries[off].used) {
            Inodo f;
            read_inode(fp, &sb, entries[off].inode_num, &f);
            printf("%-8d %-12d %-28s\n", entries[off].inode_num, f.size, entries[off].name);
            count++;
        }
    }

    if (count == 0) {
        printf("(Directorio raiz vacio)\n");
    }

    fclose(fp);
    free(bitmap);
    return 0;
}

// 4. Borrar archivo del disco virtual
static int cmd_borrar(const char *virtual_name, const char *disc_path) {
    FILE *fp = fopen(disc_path, "rb+");
    if (!fp) {
        perror("Error abriendo archivo de disco");
        return -1;
    }

    Superblock sb;
    uint8_t *bitmap = NULL;
    if (load_superblock(fp, &sb) != 0 || load_bitmap(fp, &sb, &bitmap) != 0) {
        fclose(fp);
        free(bitmap);
        return -1;
    }

    int inum = find_in_root(fp, &sb, bitmap, virtual_name);
    if (inum <= 0) {
        fprintf(stderr, "Error: Archivo '%s' no encontrado en '%s'.\n", virtual_name, disc_path);
        fclose(fp);
        free(bitmap);
        return -1;
    }

    Inodo f;
    read_inode(fp, &sb, inum, &f);
    free_inode_blocks(fp, &sb, bitmap, &f);

    f.used = 0;
    f.size = 0;
    write_inode(fp, &sb, inum, &f);
    remove_from_root(fp, &sb, bitmap, virtual_name);
    save_bitmap(fp, &sb, bitmap);
    fflush(fp);

    printf("Archivo '%s' (inodo %d) eliminado y bloques liberados en '%s'.\n",
           virtual_name, inum, disc_path);

    fclose(fp);
    free(bitmap);
    return 0;
}

static void print_usage(void) {
    printf("Uso:\n");
    printf("  1) Formatear:        ./vfs_vhd formatear -t <MB> <nombre.disc>\n");
    printf("  2a) Real -> Disco:   ./vfs_vhd cp_in <archivo_real> <nombre.disc> [nombre_virtual]\n");
    printf("  2b) Disco -> Real:   ./vfs_vhd cp_out <nombre.disc> <nombre_virtual> <archivo_real>\n");
    printf("  2c) Disco -> .vhd:   ./vfs_vhd cp_vhd <nombre.disc> <nombre_virtual> <salida.vhd>\n");
    printf("  3) Listar:           ./vfs_vhd listar <nombre.disc>\n");
    printf("  4) Borrar:           ./vfs_vhd borrar <nombre_archivo> <nombre.disc>\n");
}

int main(int argc, char *argv[]) {
    if (argc < 2) {
        print_usage();
        return 1;
    }

    if (strcmp(argv[1], "formatear") == 0) {
        if (argc == 5 && strcmp(argv[2], "-t") == 0) {
            return cmd_formatear(atoi(argv[3]), argv[4]) == 0 ? 0 : 1;
        }
        print_usage();
        return 1;
    } else if (strcmp(argv[1], "cp_in") == 0) {
        if (argc == 4) {
            return cmd_copy_in(argv[2], argv[3], argv[2]) == 0 ? 0 : 1;
        } else if (argc == 5) {
            return cmd_copy_in(argv[2], argv[3], argv[4]) == 0 ? 0 : 1;
        }
        print_usage();
        return 1;
    } else if (strcmp(argv[1], "cp_out") == 0) {
        if (argc == 5) {
            return cmd_copy_out(argv[2], argv[3], argv[4], "REAL") == 0 ? 0 : 1;
        }
        print_usage();
        return 1;
    } else if (strcmp(argv[1], "cp_vhd") == 0) {
        if (argc == 5) {
            return cmd_copy_out(argv[2], argv[3], argv[4], "VHD") == 0 ? 0 : 1;
        }
        print_usage();
        return 1;
    } else if (strcmp(argv[1], "listar") == 0) {
        if (argc == 3) {
            return cmd_listar(argv[2]) == 0 ? 0 : 1;
        }
        print_usage();
        return 1;
    } else if (strcmp(argv[1], "borrar") == 0) {
        if (argc == 4) {
            return cmd_borrar(argv[2], argv[3]) == 0 ? 0 : 1;
        }
        print_usage();
        return 1;
    }

    print_usage();
    return 1;
}