/* Reset sequence adapted from the GD32VW55x SDK. See LICENSE.GigaDevice. */
    .section .init,"ax",@progbits
    .align  2
    .globl  _start
    .type   _start,@function

/* The loader jumps to the first byte of this image. Keep the
 * 116-entry ECLIC table at that same, naturally aligned address.
 */
vector_base:
    j       _start
    .align  2
    .rept   115
    .word   trap_entry
    .endr

_start:
    /* Disable global machine interrupts before installing the trap bases. */
    csrc    mstatus, 8

    /* Establish the linker-provided global pointer and stack. */
    .option push
    .option norelax
    la      gp, __global_pointer$
    .option pop
    la      sp, _sp

    /* Nuclei ECLIC/NMI setup used by the vendor startup. */
    li      t0, (1 << 9)              /* MMISC_CTL_NMI_CAUSE_FFF */
    csrs    0x7d0, t0                 /* CSR_MMISC_CTL */
    la      t0, vector_base
    csrw    0x307, t0                 /* CSR_MTVT */
    la      t0, trap_entry
    csrw    0x7ec, t0                 /* CSR_MTVT2 */
    csrs    0x7ec, 1                  /* enable MTVT2 */
    ori     t0, t0, 3               /* ECLIC exception mode */
    csrw    mtvec, t0

    /* Enable the floating-point unit and instruction-retirement counters. */
    li      t0, 0x6000                /* MSTATUS_FS */
    csrs    mstatus, t0
    csrw    fcsr, zero
    csrci   0x320, 5                  /* CSR_MCOUNTINHIBIT: cycle + instret */

    /* Copy any RAM-resident code region, then initialized data into SRAM. */
    la      a0, _sicode
    la      a1, _scode
    la      a2, _ecode
    bgeu    a1, a2, 2f
1:
    lw      t0, 0(a0)
    sw      t0, 0(a1)
    addi    a0, a0, 4
    addi    a1, a1, 4
    bltu    a1, a2, 1b
2:
    la      a0, _data_lma
    la      a1, _data
    la      a2, _edata
    bgeu    a1, a2, 4f
3:
    lw      t0, 0(a0)
    sw      t0, 0(a1)
    addi    a0, a0, 4
    addi    a1, a1, 4
    bltu    a1, a2, 3b
4:
    /* The linker aligns this range to a word for the reset loop below. */
    la      a0, __bss_start
    la      a1, _end
    bgeu    a0, a1, 6f
5:
    sw      zero, 0(a0)
    addi    a0, a0, 4
    bltu    a0, a1, 5b
6:
    call    SystemInit
    call    _premain_init
    li      a0, 0
    li      a1, 0
    call    main
    /* Preserve main's status in a0 for the established HAL contract. */
    call    _postmain_fini
7:
    j       7b
    .size   _start, .-_start

    /* Interrupts are masked, so a trap stops the stub. Align the
     * exception entry for ECLIC mode (mtvec uses the low six bits).
     */
    .balign 64
trap_entry:
    j       trap_entry
