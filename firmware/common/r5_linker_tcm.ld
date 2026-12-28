/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/* NEXUS-RT — Cortex-R5F Split-Mode Zero-Wait-State TCM Linker Script */
ENTRY(_boot)

MEMORY
{
    ATCM (rx)  : ORIGIN = 0x00000000, LENGTH = 64K
    BTCM (rwx) : ORIGIN = 0x00020000, LENGTH = 60K
    MBOX (rw)  : ORIGIN = 0x0002F000, LENGTH = 4K
}

PHDRS
{
    atcm PT_LOAD FLAGS(5);
    btcm PT_LOAD FLAGS(6);
}

SECTIONS
{
    .vectors 0x00000000 : {
        _stext = .;
        KEEP(*(.vectors))
    } > ATCM :atcm

    .text : {
        *(.boot)
        *(.text .text.*)
        . = ALIGN(4);
        _etext = .;
    } > ATCM :atcm

    .rodata : {
        . = ALIGN(4);
        _srodata = .;
        KEEP(*(.rodata.rsc_table))
        *(.rodata .rodata.*)
        . = ALIGN(4);
        _erodata = .;
    } > ATCM :atcm

    .init_array : {
        . = ALIGN(4);
        __init_array_start = .;
        KEEP(*(SORT(.init_array.*)))
        KEEP(*(.init_array))
        __init_array_end = .;
    } > ATCM :atcm

    .data : {
        . = ALIGN(8);
        _sdata = .;
        *(.data .data.*)
        . = ALIGN(8);
        _edata = .;
    } > BTCM :btcm

    .bss (NOLOAD) : {
        . = ALIGN(8);
        _sbss = .;
        *(.bss .bss.*)
        *(COMMON)
        . = ALIGN(8);
        _ebss = .;
    } > BTCM :btcm

    .stack (NOLOAD) : {
        . = ALIGN(16);
        _stack_bottom = .;
        . += 4K;
        _stack_top = .;
        . += 2K;
        _svc_stack_top = .;
        . += 2K;
        _irq_stack_top = .;
        . += 1K;
        _fiq_stack_top = .;
        _btcm_used_end = .;
    } > BTCM :btcm

    _free_btcm_bytes = (ORIGIN(BTCM) + LENGTH(BTCM)) - _btcm_used_end;

    .nexus_mbox 0x0002F000 (NOLOAD) : {
        KEEP(*(.nexus_mbox))
    } > MBOX :NONE

    /DISCARD/ : {
        *(.comment)
        *(.ARM.exidx*)
        *(.ARM.extab*)
        *(.eh_frame*)
    }
}
