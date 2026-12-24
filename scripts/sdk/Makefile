CC ?= clang
LD ?= ld.lld
OUT_DIR ?= .

CFLAGS := --target=x86_64-unknown-none-elf -ffreestanding -fno-stack-protector \
          -mno-red-zone -fno-pic -fno-pie -fno-asynchronous-unwind-tables \
          -Wall -Wextra -O2 -I.

LDFLAGS := -m elf_x86_64 -T user.ld --build-id=none -nostdlib

all: $(OUT_DIR)/hello.elf

$(OUT_DIR)/crt0.o: crt0.c myos_sdk.h
	$(CC) $(CFLAGS) -c crt0.c -o $@

$(OUT_DIR)/hello.o: hello.c myos_sdk.h
	$(CC) $(CFLAGS) -c hello.c -o $@

$(OUT_DIR)/hello.elf: $(OUT_DIR)/crt0.o $(OUT_DIR)/hello.o user.ld
	$(LD) $(LDFLAGS) $(OUT_DIR)/crt0.o $(OUT_DIR)/hello.o -o $@

clean:
	rm -f $(OUT_DIR)/crt0.o $(OUT_DIR)/hello.o $(OUT_DIR)/hello.elf
