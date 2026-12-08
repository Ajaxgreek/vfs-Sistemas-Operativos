#ifndef VFS_H
#define VFS_H

#include <stdint.h>
#include <stdio.h>
#include <stdbool.h>
#include <time.h>

/* Constantes fundamentales del VFS */
#define BLOCK_SIZE 1024
#define MAGIC_STR "VFS_INODE_ESCOM"
#define MAGIC_LEN 16

#define NUM_INODES 128
#define DIRECT_PTRS 10
#define PTRS_PER_BLOCK (BLOCK_SIZE / sizeof(uint32_t)) /* 256 apuntadores */

#define MAX_FILENAME_LEN 28 /* 27 caracteres + '\0' */
#define DIR_ENTRY_SIZE 32   /* 28 bytes nombre + 4 bytes uint32_t inodo */
#define DIR_ENTRIES_PER_BLOCK (BLOCK_SIZE / DIR_ENTRY_SIZE) /* 32 entradas por bloque */
#define DIR_BLOCKS 4        /* 4 bloques * 32 entradas = 128 entradas totales */

#define INVALID_BLOCK 0     /* El bloque 0 es el Superbloque, nunca es bloque de datos */

/* Asegurar empaquetamiento exacto de estructuras en disco */
#pragma pack(push, 1)

/* Región 1: Superbloque (Ocupa 1 bloque = 1024 bytes) */
typedef struct {
    char magic[MAGIC_LEN];       /* "VFS_INODE_ESCOM" */
    uint32_t block_size;         /* 1024 */
    uint32_t total_blocks;       /* N */
    uint32_t total_inodes;       /* 128 */
    uint32_t free_blocks;        /* Bloques libres en el área de datos */
    uint32_t free_inodes;        /* Nodos-i libres */
    
    /* Desplazamientos (número de bloque de inicio) de cada región */
    uint32_t start_inode_bitmap; /* Bloque 1 */
    uint32_t start_data_bitmap;  /* Bloque 2 */
    uint32_t start_inode_table;  /* Bloque k + 1 */
    uint32_t start_root_dir;     /* Bloque m + 1 */
    uint32_t start_data_area;    /* Bloque r + 1 */
    
    uint8_t padding[BLOCK_SIZE - (MAGIC_LEN + 10 * sizeof(uint32_t))];
} Superbloque;

/* Región 4: Nodo-i (Exactamente 64 bytes -> 16 nodos-i por bloque -> 8 bloques para 128) */
typedef struct {
    uint8_t ocupado;                  /* 0 = libre, 1 = ocupado */
    uint8_t padding[3];               /* Alineación a 4 bytes */
    uint32_t tam_bytes;               /* Tamaño exacto del archivo en bytes */
    uint32_t bloques_datos;           /* Cantidad de bloques de datos asignados */
    int64_t fecha_creacion;           /* Timestamp UNIX (time_t) */
    uint32_t directos[DIRECT_PTRS];   /* 10 apuntadores directos */
    uint32_t indirecto_simple;        /* 1 apuntador indirecto simple */
    uint32_t indirecto_doble;         /* 1 apuntador indirecto doble */
} Inodo;

/* Región 5: Entrada de Directorio Raíz Plano (Exactamente 32 bytes) */
typedef struct {
    char nombre[MAX_FILENAME_LEN];    /* Máx 27 chars + '\0' */
    uint32_t num_inodo;               /* Índice en la tabla de nodos-i (0 a 127) */
} EntradaDir;

#pragma pack(pop)

/* --- Funciones de Entrada/Salida a Nivel de Bloque (disk_io.c) --- */
int read_block(FILE *fp, uint32_t block_num, void *buffer);
int write_block(FILE *fp, uint32_t block_num, const void *buffer);

int read_superblock(FILE *fp, Superbloque *sb);
int write_superblock(FILE *fp, const Superbloque *sb);

int read_inode(FILE *fp, const Superbloque *sb, uint32_t inode_idx, Inodo *inodo);
int write_inode(FILE *fp, const Superbloque *sb, uint32_t inode_idx, const Inodo *inodo);

int alloc_inode(FILE *fp, Superbloque *sb, uint32_t *out_idx);
int free_inode(FILE *fp, Superbloque *sb, uint32_t inode_idx);

int alloc_data_block(FILE *fp, Superbloque *sb, uint32_t *out_block);
int free_data_block(FILE *fp, Superbloque *sb, uint32_t block_num);

int find_dir_entry(FILE *fp, const Superbloque *sb, const char *filename, uint32_t *out_inode_idx, uint32_t *out_entry_idx);
int add_dir_entry(FILE *fp, const Superbloque *sb, const char *filename, uint32_t inode_idx);
int remove_dir_entry(FILE *fp, const Superbloque *sb, uint32_t entry_idx);

/* --- Operaciones Principales --- */
int cmd_formatear(const char *disk_path, uint32_t size_mb, bool force);
int cmd_copiar(const char *mode, const char *disk_path, const char *src, const char *dst);
int cmd_borrar(const char *disk_path, const char *virtual_filename);
int cmd_listar(const char *disk_path);

#endif /* VFS_H */
