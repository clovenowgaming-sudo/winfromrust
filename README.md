# WinFromRust OS

Sistem operasi **dibuat dari nol** (bukan Windows Microsoft) yang terinspirasi
Windows: kernel **C + Assembly** yang di-boot GRUB, plus **window manager
Rust `no_std`** yang digambar ke layar VGA. Setiap push ke `main` otomatis
dibangun GitHub Actions menjadi file **`winfromrust.iso`** yang bisa langsung
di-boot di QEMU/VirtualBox/PC fisik (BIOS).

> Nama "WinFromRust" cuma nama proyek edukasi — bukan produk Microsoft,
> dan tidak ada kode Windows di sini. Semua ditulis dari nol.

## Cara mendapatkan .iso

1. Buka tab **Actions** → run terbaru → download artifact **`winfromrust-iso`**, atau
2. Buka halaman **Releases** (tag `v*`) → download `winfromrust.iso`.

## Menjalankan

```bash
# Boot ISO (butuh qemu-system-i386)
make run

# Build ISO saja
make iso        # hasil: dist/winfromrust.iso

# Smoke test headless (boot 15 detik, cek log serial)
make smoke
```

Butuh di sistem: `clang` (atau gcc), `cargo`/rustup, GNU `ld`, `grub-mkrescue`,
`xorriso`, `mtools`. Di Ubuntu:

```bash
sudo apt install clang lld make grub-pc-bin grub-common xorriso mtools qemu-system-x86
rustup target add i686-unknown-linux-gnu
```

Di Termux (Android) cukup edit kode & push — build ISO-nya dikerjakan
GitHub Actions.

## Kontrol keyboard

| Tombol | Fungsi |
|---|---|
| `TAB` | Fokus ke window berikutnya |
| Panah (↑↓←→) | Gerakkan window / pilih item di Start menu |
| `F1` | Buka/tutup Start menu |
| `F2` | Tutup window yang fokus |
| `F3` | Buat window baru (Notepad → Terminal → Explorer → About) |
| `F4` | Ganti aplikasi window yang fokus |
| `F5` / `F6` | Kecilkan / besarkan window |
| Typing | Ketik di Notepad/Terminal yang fokus |

Di Terminal coba: `HELP`, `VER`, `DATE`, `ECHO halo`, `CLEAR`.
Dari Start menu juga bisa **Shut Down** (layar shutdown + kernel halt).

## Struktur proyek

```
boot/boot.S          Multiboot header + entry point + stack (Assembly)
kernel/
  kmain.c            Entry kernel, inisialisasi, event loop
  gdt.c  idt.c  isr.S  pic.c   Segmen, interupsi, ISR stub, PIC 8259
  pit.c keyboard.c    Timer 100 Hz, driver keyboard PS/2
  vga.c serial.c      Output teks awal VGA + COM1/debugcon
  string.c panic.c    Helper mem/string freestanding, kernel panic
rust/                Window manager Rust (no_std staticlib)
  src/lib.rs         FFI: wm_init / wm_handle_key / wm_tick / wm_state
  src/desktop.rs     Desktop, Start menu, taskbar, jam
  src/window.rs      Window: Notepad, Terminal, Explorer, About
  src/vga.rs         Driver VGA text-mode 80x25
linker.ld            Kernel dimuat GRUB di alamat 1 MiB
.github/workflows/   Build ISO + smoke test QEMU di setiap push
scripts/             run-qemu.sh, smoke-test.sh
```

## Cara kerjanya

GRUB membaca header Multiboot di `boot/boot.S`, menjalankan `_start` dalam
protected mode 32-bit. Kernel C menginisialisasi GDT, IDT (32 exception +
16 IRQ), me-remap PIC, menyalakan PIT 100 Hz dan keyboard PS/2, lalu
memanggil `wm_init()` dari Rust. Rust menggambar desktop (ikon, window,
Start menu, taskbar, jam) ke VGA text memory `0xB8000`. Event loop
`kmain` meneruskan scancode keyboard dan tick timer ke Rust.
Rust dikompilasi sebagai `staticlib` i686 dengan `panic=abort` dan
`relocation-model=static`. Baseline target-nya SSE2 (wajib di ABI
`i686-unknown-linux-gnu`), jadi kernel mengaktifkan SSE lebih dulu
(`CR4.OSFXSR`, lihat `sse_init` di `kmain.c`) sebelum `wm_init()`.
Library Rust lalu di-link bersama objek C/Assembly menjadi satu ELF.

## Lisensi

MIT — lihat [LICENSE](LICENSE).
