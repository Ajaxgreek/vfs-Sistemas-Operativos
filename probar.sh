#!/bin/bash
set -e

echo "=== 1. Compilando proyecto ==="
make clean && make

echo "=== 2. Formateando disco virtual de 8 MB ==="
./vfs formatear sistema.vfs 8 -f

echo "=== 3. Generando archivos de prueba (8 KB, 50 KB, 600 KB) ==="
dd if=/dev/urandom of=test_pequeno.bin bs=1024 count=8 status=none
dd if=/dev/urandom of=test_mediano.bin bs=1024 count=50 status=none
dd if=/dev/urandom of=test_grande.bin  bs=1024 count=600 status=none

echo "=== 4. Copiando archivos al VFS (rv) ==="
./vfs copiar rv sistema.vfs test_pequeno.bin f_peq.bin
./vfs copiar rv sistema.vfs test_mediano.bin f_med.bin
./vfs copiar rv sistema.vfs test_grande.bin  f_gra.bin

echo "=== 5. Listando contenido del VFS ==="
./vfs listar sistema.vfs

echo "=== 6. Extrayendo archivos del VFS (vr) ==="
./vfs copiar vr sistema.vfs f_peq.bin out_peq.bin
./vfs copiar vr sistema.vfs f_med.bin out_med.bin
./vfs copiar vr sistema.vfs f_gra.bin out_gra.bin

echo "=== 7. Verificando integridad SHA-256 ==="
sha256sum test_pequeno.bin out_peq.bin
sha256sum test_mediano.bin out_med.bin
sha256sum test_grande.bin  out_gra.bin

echo "=== 8. Borrando archivos y verificando liberacion ==="
./vfs borrar sistema.vfs f_peq.bin
./vfs borrar sistema.vfs f_med.bin
./vfs borrar sistema.vfs f_gra.bin
./vfs listar sistema.vfs

rm -f out_peq.bin out_med.bin out_gra.bin
echo "=== Pruebas completadas exitosamente ==="
