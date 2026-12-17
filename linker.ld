/* WinFromRust OS - linker script (kernel loaded by GRUB at 1 MiB) */
ENTRY(_start)

SECTIONS
{
	. = 1M;

	.text : ALIGN(4K)
	{
		*(.multiboot)
		*(.text)
		*(.text.*)
		*(.gnu.linkonce.t.*)
	}

	.rodata : ALIGN(4K)
	{
		*(.rodata)
		*(.rodata.*)
		*(.gnu.linkonce.r.*)
	}

	.data : ALIGN(4K)
	{
		*(.data)
		*(.data.*)
		*(.gnu.linkonce.d.*)
	}

	.bss : ALIGN(4K)
	{
		*(COMMON)
		*(.bss)
		*(.bss.*)
		*(.sbss)
		*(.gnu.linkonce.b.*)
	}

	/DISCARD/ :
	{
		*(.note*)
		*(.comment)
		*(.eh_frame)
		*(.eh_frame_hdr)
	}
}
