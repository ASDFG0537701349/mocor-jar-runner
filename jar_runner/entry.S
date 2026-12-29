/* Tools-menu hook trampoline for JAR Runner (0x000B0F90 / label 0x4000F009).
 * Chains onto the firmware menu/label hook heads (0x88E6811C / 0x88EF40C4);
 * build_jar.py patches .Lmenu_orig_addr and .Llabel_orig_addr to the previous heads. */
    .syntax unified
    .thumb
    .section .text.hooks, "ax", %progbits

    .global JarMenuHook
    .type   JarMenuHook, %function
    .thumb_func
JarMenuHook:
    movw  ip, #0x0f90
    movt  ip, #0x000b
    cmp   r2, ip
    bne   .Lmenu_orig
    push  {r4, lr}
    bl    JarRunner_Open
    movs  r0, #1
    pop   {r4, pc}
.Lmenu_orig:
    ldr.w ip, .Lmenu_orig_addr
    bx    ip
    .align 2
    .global JarMenuOrig
JarMenuOrig:
.Lmenu_orig_addr:
    .word 0x00000000

    .global JarLabelHook
    .type   JarLabelHook, %function
    .thumb_func
JarLabelHook:
    ldr.w ip, .Llabel_id_val
    cmp   r0, ip
    beq   .Llabel_ours
    ldr.w ip, .Llabel_orig_addr
    bx    ip
.Llabel_ours:
    push  {r4, lr}
    mov   r0, r1
    bl    JarLabel_Fill
    movs  r0, #1
    pop   {r4, pc}
    .align 2
.Llabel_id_val:
    .word 0x4000F009
    .global JarLabelOrig
JarLabelOrig:
.Llabel_orig_addr:
    .word 0x00000000
