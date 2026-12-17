# WinFromRust OS - build system
# Kernel: C + GAS assembly (clang --target=i686-elf, freestanding)
# WM:     Rust no_std staticlib (rust/)
# ISO:    grub-mkrescue (needs grub-pc-bin + xorriso + mtools)

BUILD   := build
DIST    := dist
ISO_ROOT:= iso_root
RUST_TGT:= i686-unknown-linux-gnu

ifeq ($(shell command -v clang 2>/dev/null),)
CC := gcc
else
CC := clang
endif
CARGO ?= cargo
LD      ?= ld
GRUB_MKRESCUE ?= grub-mkrescue
QEMU    ?= qemu-system-i386

ifeq ($(CC),gcc)
CFLAGS := -m32 -ffreestanding -fno-builtin -fno-stack-protector -fno-pic \
          -mno-sse -mno-mmx -std=gnu11 -O2 -Wall -Wextra -Iinclude
else
CFLAGS := --target=i686-elf -ffreestanding -fno-builtin -fno-stack-protector \
          -fno-pic -mno-sse -mno-mmx -std=gnu11 -O2 -Wall -Wextra -Iinclude
endif

ASMFLAGS := $(CFLAGS)

C_SRCS := kernel/kmain.c kernel/gdt.c kernel/idt.c kernel/pic.c \
          kernel/pit.c kernel/keyboard.c kernel/mouse.c kernel/vga.c \
          kernel/serial.c kernel/string.c kernel/panic.c kernel/e1000.c \
          kernel/net.c kernel/sha.c kernel/aes.c kernel/bigint.c \
          kernel/x25519.c kernel/x509.c kernel/tls.c
ASM_SRCS := boot/boot.S kernel/isr.S kernel/roots.S

OBJS := $(patsubst %.c,$(BUILD)/%.o,$(C_SRCS)) \
        $(patsubst %.S,$(BUILD)/%.o,$(ASM_SRCS))
RUST_LIB := $(BUILD)/libwinfromrust.a
KERNEL   := $(BUILD)/winfromrust.kernel
ISO      := $(DIST)/winfromrust.iso

.PHONY: all iso kernel rust run smoke clean

all: iso

iso: $(ISO)

$(ISO): $(KERNEL) boot/grub.cfg
	mkdir -p $(ISO_ROOT)/boot/grub $(DIST)
	cp $(KERNEL) $(ISO_ROOT)/boot/winfromrust.kernel
	cp boot/grub.cfg $(ISO_ROOT)/boot/grub/grub.cfg
	$(GRUB_MKRESCUE) -o $(ISO) $(ISO_ROOT)

kernel: $(KERNEL)

$(KERNEL): $(OBJS) $(RUST_LIB) linker.ld
	$(LD) -m elf_i386 -T linker.ld -o $@ $(OBJS) $(RUST_LIB)

rust: $(RUST_LIB)

$(RUST_LIB): $(wildcard rust/src/*.rs) rust/Cargo.toml \
             .cargo/config.toml rust-toolchain.toml
	mkdir -p $(BUILD)
	cd rust && $(CARGO) build --release --target $(RUST_TGT)
	cp rust/target/$(RUST_TGT)/release/libwinfromrust_wm.a $@ || \
		cp target/$(RUST_TGT)/release/libwinfromrust_wm.a $@
	test -f $@

$(BUILD)/%.o: %.c include/kernel.h include/wm.h
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/%.o: %.S
	mkdir -p $(dir $@)
	$(CC) $(ASMFLAGS) -c $< -o $@

run: iso
	QEMU_SYSTEM=$(QEMU) ./scripts/run-qemu.sh $(ISO)

smoke: iso
	./scripts/smoke-test.sh $(ISO)

clean:
	rm -rf $(BUILD) $(DIST) $(ISO_ROOT) rust/target
