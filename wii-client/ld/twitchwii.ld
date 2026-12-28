/* TwitchWii: official rvl.ld + libogc_common.ld with FFmpeg TX
   tables placed in a MEM2 NOLOAD section that is NOT part of the :bss PHDR.
   Do not fold this section into MEM1 __bss_start/__bss_end. */
/*--------------------------------------------------------------------------------
	** Linker script for Wii homebrew **
--------------------------------------------------------------------------------*/

PHDRS {
	stub PT_LOAD FLAGS(5);
}

SECTIONS {

	/* stub is loaded at physical address 0x00003400 (though both 0x80003400 and 0x00003400 are equivalent for IOS) */
	/* This can also be used to load an arbitrary standalone stub at an arbitrary address in memory, for any purpose */
	/* Use -Wl,--section-start,.stub=0xADDRESS to change */
	. = 0x00003400;

	.stub : {
		KEEP(*(.stub))
	} :stub = 0

	/* Default base address */
	/* Use -Wl,--section-start,.init=0xADDRESS to change */
	. = 0x80003f00;

}

PROVIDE_HIDDEN( __Arena2Lo    = 0x90002000 );
PROVIDE_HIDDEN( __Arena2Hi    = 0x933e0000 );
PROVIDE_HIDDEN( __ipcbufferLo = 0x933e0000 );
PROVIDE_HIDDEN( __ipcbufferHi = 0x93400000 );

/* inlined twitchwii_common.ld below */

/*--------------------------------------------------------------------------------
	** Common linker script logic for GameCube/Wii homebrew **
--------------------------------------------------------------------------------*/

OUTPUT_ARCH(powerpc:common)
ENTRY(__app_start)

PROVIDE_HIDDEN( __isIPL = 0 );

PROVIDE_HIDDEN( __ppc_excpt_buf   = 0x800000d0 );
PROVIDE_HIDDEN( __ppc_excpt_table = 0x80003000 );

PHDRS {
	text PT_LOAD FLAGS(5);
	data PT_LOAD FLAGS(6);
	bss  PT_LOAD;
}

SECTIONS {

	.init : {
		*(.crt0 .crt0.*)
	} :text = 0

	/* Code */
	.text : ALIGN_WITH_INPUT {
		KEEP( *(SORT_NONE(.init)) )
		*(.text.unlikely .text.*_unlikely .text.unlikely.*)
		*(.text.exit .text.exit.*)
		*(.text.startup .text.startup.*)
		*(.text.hot .text.hot.*)
		*(SORT(.text.sorted.*))
		*(.text .iplt .stub .text.* .gnu.linkonce.t.*)
		KEEP( *(SORT_NONE(.fini)) )

		/* Ensure segment size is 32-byte aligned */
		. = ALIGN(32);
	} :text = 0

	/* Read-only data */
	.rodata : {
		KEEP( *(.rodata.__sys_versioninfo) )

		*(.rodata .rodata.* .gnu.linkonce.r.*)
		*(.rodata1)

		*(.fixup)
		*(.got1)
		*(.got2)
		*(.branch_lt)
		*(.got)
		*(.plt)
	} :data = 0

	/* Small read-only data */
	.sdata2 : ALIGN_WITH_INPUT {
		*(.sdata2 .sdata2.* .gnu.linkonce.s2.*)
		*(.sbss2 .sbss2.* .gnu.linkonce.sb2.*)
	} :data = 0

	/* v1.8.6: pure C project (no C++ exceptions/unwinding): keep only crtbegin/crtend 4-byte sentinels, drop 470 KB of library .eh_frame */
	.eh_frame : ALIGN_WITH_INPUT {
		KEEP( *crtbegin*.o(.eh_frame) )
		KEEP( *crtend*.o(.eh_frame) )
	} :data = 0

	/DISCARD/ : {
		*(.eh_frame_hdr)
		*(.eh_frame_entry .eh_frame_entry.*)
		*(.eh_frame)
		*(.eh_frame.*)
	}

	/* GCC language agnostic exception table */
	.gcc_except_table : ALIGN_WITH_INPUT {
		*(.gcc_except_table .gcc_except_table.*)
	} :data = 0

	/* GNU exception table */
	.gnu_extab : ALIGN_WITH_INPUT {
		*(.gnu_extab*)
	} :data = 0

	/* Table of global constructors */
	.ctors : ALIGN_WITH_INPUT {
		KEEP( *ecrti.o(.ctors) )
		KEEP( *crtbegin.o(.ctors) )
		KEEP( *crtbegin?.o(.ctors) )
		KEEP( *(EXCLUDE_FILE(*ecrtn.o *crtend.o *crtend?.o) .ctors) )
		KEEP( *(SORT_BY_NAME(.ctors.*)) )
		KEEP( *(SORT_NONE(.ctors)) )
	} :data = 0

	/* Table of global destructors */
	.dtors : ALIGN_WITH_INPUT {
		KEEP( *ecrti.o(.dtors) )
		KEEP( *crtbegin.o(.dtors) )
		KEEP( *crtbegin?.o(.dtors) )
		KEEP( *(EXCLUDE_FILE(*ecrtn.o *crtend.o *crtend?.o) .dtors) )
		KEEP( *(SORT_BY_NAME(.dtors.*)) )
		KEEP( *(SORT_NONE(.dtors)) )
	} :data = 0

	.data : ALIGN_WITH_INPUT {
		*(.data .data.* .gnu.linkonce.d.*)
		*(.data1)
		SORT(CONSTRUCTORS)
	} :data = 0

	.sdata : ALIGN_WITH_INPUT {
		*(.sdata .sdata.* .gnu.linkonce.s.*)
		*(.lit8)
		*(.lit4)

		/* Ensure segment size is 32-byte aligned */
		. = ALIGN(32);
	} :data = 0

	__twitchwii_mem1_dot = .;
	/* TwitchWii: huge FFmpeg ff_tx_tab_* live in MEM2, not MEM1.
	   Placed before .sbss so it wins the input-section match; the MEM1
	   location counter is saved and restored around it. NOLOAD and no :bss PHDR: the DOL
	   loader and crt0 zeroing stay inside MEM1. Startup
	   (twitchwii_mem2_init) zeros this range and lowers Arena2Hi. */
	.bss_mem2 0x92000000 (NOLOAD) : {
		PROVIDE_HIDDEN(__bss_mem2_start = .);
		/* r20: tablas de FFT de 16384 a 2097152 puntos (15,9 MB). Ningun decodificador de esta compilacion (AAC/AAC-LATM,
		   MP3, H.264) pide transformadas de ese tamano (AAC: MDCT de 1024/960/128/120 -> tablas <= 512), asi que nunca se
		   escriben: van primero y mem2.c deja ese rango dentro de Arena2 (heap). Las chicas, que si se usan, quedan arriba
		   y fuera del heap. Verificado con -DTEST_TXCANARY (patron intacto tras vivo + VOD). */
		*(.bss.ff_tx_tab_2097152_*)
		*(.bss.ff_tx_tab_1048576_*)
		*(.bss.ff_tx_tab_524288_*)
		*(.bss.ff_tx_tab_262144_*)
		*(.bss.ff_tx_tab_131072_*)
		*(.bss.ff_tx_tab_65536_*)
		*(.bss.ff_tx_tab_32768_*)
		*(.bss.ff_tx_tab_16384_*)
		. = ALIGN(32);
		PROVIDE_HIDDEN(__bss_mem2_used_start = .);
		*(.bss.ff_tx_tab_*)
		*(.mem2bss .mem2bss.*)
		. = ALIGN(32);
		PROVIDE_HIDDEN(__bss_mem2_end = .);
		ASSERT(. <= 0x933e0000, "MEM2 FFmpeg TX tables overflow into IPC");
	}

	. = __twitchwii_mem1_dot;

	.sbss . (NOLOAD) : {
		*(.dynsbss)
		*(.sbss .sbss.* .gnu.linkonce.sb.*)
		*(.scommon)
	} :bss

	PROVIDE_HIDDEN( __sbss_start = ADDR(.sbss)                 );
	PROVIDE_HIDDEN( __sbss_end   = ADDR(.sbss) + SIZEOF(.sbss) );

	.bss . (NOLOAD) : {
		*(.dynbss)
		*(.bss .bss.* .gnu.linkonce.b.*)
		*(COMMON)

		/* Ensure segment size is 32-byte aligned */
		. = ALIGN(32);
	} :bss

	PROVIDE_HIDDEN( __bss_start = ADDR(.bss)                );
	PROVIDE_HIDDEN( __bss_end   = ADDR(.bss) + SIZEOF(.bss) );

	. = .;

	PROVIDE_HIDDEN( __Arena1Lo = (. + 0x1f) &~ 0x1f );
	PROVIDE_HIDDEN( __Arena1Hi = 0x81800000         );

	/* ====================== */
	/*   Debugging metadata   */
	/* ====================== */

	/* Stabs debugging sections.  */
	.stab           0 : { *(.stab) }
	.stabstr        0 : { *(.stabstr) }
	.stab.excl      0 : { *(.stab.excl) }
	.stab.exclstr   0 : { *(.stab.exclstr) }
	.stab.index     0 : { *(.stab.index) }
	.stab.indexstr  0 : { *(.stab.indexstr) }
	.comment 0 (INFO) : { *(.comment); LINKER_VERSION; }
	.gnu.build.attributes : { *(.gnu.build.attributes .gnu.build.attributes.*) }

	/* DWARF debug sections.
	   Symbols in the DWARF debugging sections are relative to the beginning
	   of the section so we begin them at 0. */
	/* DWARF 1 */
	.debug          0 : { *(.debug) }
	.line           0 : { *(.line) }
	/* GNU DWARF 1 extensions */
	.debug_srcinfo  0 : { *(.debug_srcinfo) }
	.debug_sfnames  0 : { *(.debug_sfnames) }
	/* DWARF 1.1 and DWARF 2 */
	.debug_aranges  0 : { *(.debug_aranges) }
	.debug_pubnames 0 : { *(.debug_pubnames) }
	/* DWARF 2 */
	.debug_info     0 : { *(.debug_info .gnu.linkonce.wi.*) }
	.debug_abbrev   0 : { *(.debug_abbrev) }
	.debug_line     0 : { *(.debug_line .debug_line.* .debug_line_end) }
	.debug_frame    0 : { *(.debug_frame) }
	.debug_str      0 : { *(.debug_str) }
	.debug_loc      0 : { *(.debug_loc) }
	.debug_macinfo  0 : { *(.debug_macinfo) }
	/* SGI/MIPS DWARF 2 extensions */
	.debug_weaknames 0 : { *(.debug_weaknames) }
	.debug_funcnames 0 : { *(.debug_funcnames) }
	.debug_typenames 0 : { *(.debug_typenames) }
	.debug_varnames  0 : { *(.debug_varnames) }
	/* DWARF 3 */
	.debug_pubtypes 0 : { *(.debug_pubtypes) }
	.debug_ranges   0 : { *(.debug_ranges) }
	/* DWARF Extension.  */
	.debug_macro    0 : { *(.debug_macro) }
	.debug_addr     0 : { *(.debug_addr) }
	/* DWARF 5.  */
	.debug_addr     0 : { *(.debug_addr) }
	.debug_line_str 0 : { *(.debug_line_str) }
	.debug_loclists 0 : { *(.debug_loclists) }
	.debug_macro    0 : { *(.debug_macro) }
	.debug_names    0 : { *(.debug_names) }
	.debug_rnglists 0 : { *(.debug_rnglists) }
	.debug_str_offsets 0 : { *(.debug_str_offsets) }
	.debug_sup      0 : { *(.debug_sup) }

	/DISCARD/ : { *(.note.GNU-stack) *(.gnu_debuglink) *(.gnu.lto_*) }

}
