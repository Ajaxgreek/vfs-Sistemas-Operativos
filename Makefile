CC = gcc
CFLAGS = -Wall -Wextra -std=c11 -O2
TARGET = vfs
SRCS = main.c disk_io.c ops_format.c ops_copy.c ops_delete.c ops_list.c
OBJS = $(SRCS:.c=.o)

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $(TARGET) $(OBJS)

%.o: %.c vfs.h
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f $(OBJS) $(TARGET) *.vfs test_*.bin

.PHONY: all clean
