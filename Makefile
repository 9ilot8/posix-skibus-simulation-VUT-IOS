CC=cc
CFLAGS=-std=c11 -Wall -Wextra -Wpedantic
TARGET=proj2

all: $(TARGET)

$(TARGET): proj2.c
	$(CC) $(CFLAGS) $< -o $@

clean:
	rm -f $(TARGET) *.o
