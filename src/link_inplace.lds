/**
 * Punch BOOT
 *
 * Copyright (C) 2026 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * pb in place (platform.md 5.1): its code and its constants where the ROM
 * starts it, in the platform's region 'rom', and what it writes in 'ram'.
 * .data is linked for 'ram' and loaded after the constants in 'rom': the
 * arch's entry copies it. pb.bin is what is in 'rom'.
 */

/* The ELF's segments (src/link.lds): the code and the constants, the data
 * with its load address in 'rom', the buffers */
PHDRS
{
    text PT_LOAD;
    data PT_LOAD;
    buffers PT_LOAD;
}

SECTIONS
{
    . = PB_ENTRY;

    .text :
    {
        . = ALIGN(PB_SECTION_ALIGNMENT);
        PROVIDE (_code_start = .);
        KEEP(*(.vectors .vectors.*))
        *(.text .text.*)
        *(.glue_7 .glue_7t .vfp11_veneer .v4_bx)
        . = ALIGN(PB_SECTION_ALIGNMENT);
        _etext = .;
        PROVIDE (_code_end = .);
    } > rom :text

    .vector_handlers :
    {
        *(.vector_handlers .vector_handlers.*)
    } > rom

    .ARM.extab :
    {
        *(.ARM.extab .ARM.extab.* .gnu.linkonce.armextab.*)
    } > rom

    .ARM.exidx :
    {
        *(.ARM.exidx .ARM.exidx.* .gnu.linkonce.armexidx.*)
    } > rom

    .iplt :
    {
        *(.iplt)
    } > rom

    .rel.dyn :
    {
        *(.rel.dyn .rel.iplt)
    } > rom

    .rela.dyn :
    {
        *(.rela.dyn .rela.iplt .rela.got .rela.data .rela.data.*)
        *(.rela.text .rela.text.* .rela.rodata .rela.rodata.*)
    } > rom

    .ro_data :
    {
        . = ALIGN(PB_SECTION_ALIGNMENT);
        PROVIDE (_ro_data_region_start = .);
        *(.rodata)
        *(.igot.plt)
        *(.got .got.*)
        *(.rodata .rodata.*)
        /* The tasks and the named commands, kept as in src/link.lds */
        . = ALIGN(8);
        PROVIDE (__start_pb_tasks = .);
        KEEP(*(pb_tasks))
        PROVIDE (__stop_pb_tasks = .);
        . = ALIGN(8);
        PROVIDE (__start_pb_commands = .);
        KEEP(*(pb_commands))
        PROVIDE (__stop_pb_commands = .);
        . = ALIGN(PB_SECTION_ALIGNMENT);
        PROVIDE (_ro_data_region_end = .);
    } > rom

    /* pb, what of it is in RAM: from here to the end of the RAM log
     * (platform.md 5.1). .ramfunc: code that runs while the flash can't be
     * read (a flash command's end), copied with the data */
    .data :
    {
        . = ALIGN(PB_SECTION_ALIGNMENT);
        PROVIDE (_pb_start = .);
        PROVIDE (_data_region_start = .);
        *(.data .data.*)
        . = ALIGN(4);
        *(.ramfunc .ramfunc.*)
        . = ALIGN(PB_SECTION_ALIGNMENT);
        _edata = .;
        PROVIDE (_data_region_end = .);
    } > ram AT> rom :data

    PROVIDE (_data_load_start = LOADADDR(.data));
    PROVIDE (_rom_end = LOADADDR(.data) + SIZEOF(.data));

    .stack (NOLOAD):
    {
        . = ALIGN(PB_SECTION_ALIGNMENT);
        PROVIDE(_stack_start = .);
        . = . + PB_STACK_SIZE_KiB*1024 ;
        . = ALIGN(PB_SECTION_ALIGNMENT);
        PROVIDE(_stack_end = .);
    } > ram :data

    .bss (NOLOAD):
    {
        . = ALIGN(PB_SECTION_ALIGNMENT);
        PROVIDE (_zero_region_start = .);
        *(.bss)
        *(.bss .bss.*)
        . = ALIGN(PB_SECTION_ALIGNMENT);
        PROVIDE (_zero_region_end = .);
    } > ram :data

    .ramlog (NOLOAD):
    {
        . = ALIGN(PB_SECTION_ALIGNMENT);
        *(.ramlog)
        . = ALIGN(PB_SECTION_ALIGNMENT);
        PROVIDE(_pb_end = .);
    } > ram :data

    PROVIDE(_buffers_start = ORIGIN(buffers));

    .no_init PB_BUFFERS_BASE (NOLOAD):
    {
        . = ALIGN(PB_SECTION_ALIGNMENT);
        PROVIDE(_no_init_start = .);
        *(.no_init .no_init*)
        . = ALIGN(PB_SECTION_ALIGNMENT);
        *(xlat_table)
        . = ALIGN(PB_SECTION_ALIGNMENT);
        PROVIDE(_no_init_end = .);
        PROVIDE(_buffers_end = .);
    } > buffers :buffers

    PROVIDE(end = .);

    .comment 0 : { *(.comment) }
    .ARM.attributes 0 : { KEEP(*(.ARM.attributes)) KEEP(*(.gnu.attributes)) }
    .debug_aranges 0 : { *(.debug_aranges) }
    .debug_pubnames 0 : { *(.debug_pubnames) }
    .debug_info 0 : { *(.debug_info .gnu.linkonce.wi.*) }
    .debug_abbrev 0 : { *(.debug_abbrev) }
    .debug_line 0 : { *(.debug_line .debug_line.* .debug_line_end) }
    .debug_frame 0 : { *(.debug_frame) }
    .debug_str 0 : { *(.debug_str) }
    .debug_loc 0 : { *(.debug_loc) }
    .debug_macinfo 0 : { *(.debug_macinfo) }
    .debug_pubtypes 0 : { *(.debug_pubtypes) }
    .debug_ranges 0 : { *(.debug_ranges) }
    .debug_addr 0 : { *(.debug_addr) }
    .debug_line_str 0 : { *(.debug_line_str) }
    .debug_loclists 0 : { *(.debug_loclists) }
    .debug_macro 0 : { *(.debug_macro) }
    .debug_names 0 : { *(.debug_names) }
    .debug_rnglists 0 : { *(.debug_rnglists) }
    .debug_str_offsets 0 : { *(.debug_str_offsets) }
    /DISCARD/ : { *(.note.GNU-stack) }
}

ASSERT(SIZEOF(.iplt) == 0 && SIZEOF(.rel.dyn) == 0 && SIZEOF(.rela.dyn) == 0,
       "pb has an ifunc or a run time relocation (.iplt, .rel.dyn, .rela.dyn), which nothing in pb applies")

ASSERT(_rom_end <= ORIGIN(rom) + LENGTH(rom), "pb doesn't fit its place in the flash (PB_SIZE)")
