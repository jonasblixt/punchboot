/* The MCX N's load stub (stub.S): its vector table first, at STUB_BASE */
SECTIONS
{
    . = STUB_BASE;
    .stub : {
        KEEP(*(.stub_vectors))
        *(.text)
    }
    /DISCARD/ : { *(*) }
}
