//
//  AngelCode Scripting Library
//  Copyright (c) 2020-2024 Andreas Jonsson
//
//  This software is provided 'as-is', without any express or implied
//  warranty. In no event will the authors be held liable for any
//  damages arising from the use of this software.
//
//  Permission is granted to anyone to use this software for any
//  purpose, including commercial applications, and to alter it and
//  redistribute it freely, subject to the following restrictions:
//
//  1. The origin of this software must not be misrepresented// you
//     must not claim that you wrote the original software. If you use
//     this software in a product, an acknowledgment in the product
//     documentation would be appreciated but is not required.
//
//  2. Altered source versions must be plainly marked as such, and
//     must not be misrepresented as being the original software.
//
//  3. This notice may not be removed or altered from any source
//     distribution.
//
//  The original version of this library can be located at:
//  http://www.angelcode.com/angelscript/
//
//  Andreas Jonsson
//  andreas@angelcode.com
//


// Assembly routines for the ARM64/AArch64 call convention used for Apple
// platforms (macOS on Apple Silicon, iOS).
//
// Written by Max Waine in July 2020, based on as_callfunc_arm_msvc.asm,
// with assistance & guidance provided by Sir Kane.
// Adapted for Apple M1/M2 by Sam Tupy in Jan 2024.
//
// ALTERED SOURCE VERSION: backported from AngelScript 2.38.0 to the older
// AngelScript release vendored in this repository. Changes from upstream:
//  - the stack arguments are copied above the final stack pointer instead
//    of below it (upstream briefly wrote below sp while copying),
//  - the HFA return helpers GetHFAReturnDouble/GetHFAReturnFloat were
//    replaced by CallARM64RetHFA which stores v0-v3 immediately after the
//    call, so the compiler cannot clobber them in between,
//  - x19 is used as callee-saved scratch register in the wrappers.

// Compile with Apple clang (Xcode)

#if !defined(AS_MAX_PORTABILITY)

#if defined(__aarch64__) || defined(__arm64__)

.text

.globl _CallARM64Ret128
.globl _CallARM64RetInMemory
.globl _CallARM64RetHFA
.globl _CallARM64Double
.globl _CallARM64Float
.globl _CallARM64

//[returnType] CallARM64[type](
//    const asQWORD *gpRegArgs,    asQWORD numGPRegArgs,     x0, x1
//    const asQWORD *floatRegArgs, asQWORD numFloatRegArgs,  x2, x3
//    const asQWORD *stackArgs,    asQWORD numStackArgs,     x4, x5
//    asFUNCTION_t func                                      x6
//)
.p2align 2
_CallARM64Double:
_CallARM64Float:
_CallARM64:
    .cfi_startproc
    stp     x29, x30, [sp, #-0x20]!
    .cfi_def_cfa_offset 0x20
    .cfi_offset w30, -0x18
    .cfi_offset w29, -0x20
    str     x20, [sp, #0x10]
    .cfi_offset w20, -0x10
    mov     x29, sp
    .cfi_def_cfa w29, 0x20

    mov     x15, x6                 // x15 = function to call

    // Reserve the space for the stack arguments, keeping sp 16 byte aligned
    lsl     x20, x5, #3
    add     x20, x20, #15
    and     x20, x20, #-0x10
    sub     sp, sp, x20

    cbz     x5, LBL_stackArgsLoopEnd
    mov     x9, sp
LBL_stackArgsLoopStart:
    ldr     x10, [x4], #8
    str     x10, [x9], #8
    subs    x5, x5, #1
    b.ne    LBL_stackArgsLoopStart
LBL_stackArgsLoopEnd:

    // Calculate amount to jump forward, avoiding pointless instructions
    adr     x9, LBL_populateFloatRegisterArgsEnd
    sub     x9, x9, x3, lsl #2      // x9 -= numFloatRegArgs * 4
    br      x9

    ldr     d7, [x2, #0x38]
    ldr     d6, [x2, #0x30]
    ldr     d5, [x2, #0x28]
    ldr     d4, [x2, #0x20]
    ldr     d3, [x2, #0x18]
    ldr     d2, [x2, #0x10]
    ldr     d1, [x2, #0x08]
    ldr     d0, [x2]
LBL_populateFloatRegisterArgsEnd:

    // Calculate amount to jump forward, avoiding pointless instructions
    adr     x9, LBL_populateGPRegisterArgsEnd
    sub     x9, x9, x1, lsl #2      // x9 -= numGPRegArgs * 4
    br      x9

    ldr     x7, [x0, #0x38]
    ldr     x6, [x0, #0x30]
    ldr     x5, [x0, #0x28]
    ldr     x4, [x0, #0x20]
    ldr     x3, [x0, #0x18]
    ldr     x2, [x0, #0x10]
    ldr     x1, [x0, #0x08]
    ldr     x0, [x0]
LBL_populateGPRegisterArgsEnd:

    // Actually call function (x8 is passed through untouched for return in memory)
    blr     x15

    mov     sp, x29
    ldr     x20, [sp, #0x10]
    ldp     x29, x30, [sp], #0x20
    ret
    .cfi_endproc

// asQWORD CallARM64Ret128(..., asQWORD *higherQWORD /*x6*/, asFUNCTION_t func /*x7*/)
.p2align 2
_CallARM64Ret128:
    .cfi_startproc
    stp     x29, x30, [sp, #-0x20]!
    .cfi_def_cfa_offset 0x20
    .cfi_offset w30, -0x18
    .cfi_offset w29, -0x20
    str     x19, [sp, #0x10]
    .cfi_offset w19, -0x10
    mov     x29, sp
    .cfi_def_cfa w29, 0x20

    mov     x19, x6
    mov     x6, x7
    bl      _CallARM64

    str     x1, [x19]

    ldr     x19, [sp, #0x10]
    ldp     x29, x30, [sp], #0x20
    ret
    .cfi_endproc

// asQWORD CallARM64RetInMemory(..., void *retPointer /*x6*/, asFUNCTION_t func /*x7*/)
.p2align 2
_CallARM64RetInMemory:
    .cfi_startproc
    stp     x29, x30, [sp, #-0x10]!
    .cfi_def_cfa_offset 0x10
    .cfi_offset w30, -0x08
    .cfi_offset w29, -0x10
    mov     x29, sp
    .cfi_def_cfa w29, 0x10

    mov     x8, x6                  // indirect result location register
    mov     x6, x7
    bl      _CallARM64

    ldp     x29, x30, [sp], #0x10
    ret
    .cfi_endproc

// void CallARM64RetHFA(..., asQWORD *hfaOut /*x6, 4 qwords*/, asFUNCTION_t func /*x7*/)
// Stores d0-d3 (s0-s3 are the low halves) right after the call.
.p2align 2
_CallARM64RetHFA:
    .cfi_startproc
    stp     x29, x30, [sp, #-0x20]!
    .cfi_def_cfa_offset 0x20
    .cfi_offset w30, -0x18
    .cfi_offset w29, -0x20
    str     x19, [sp, #0x10]
    .cfi_offset w19, -0x10
    mov     x29, sp
    .cfi_def_cfa w29, 0x20

    mov     x19, x6
    mov     x6, x7
    bl      _CallARM64

    stp     d0, d1, [x19]
    stp     d2, d3, [x19, #0x10]

    ldr     x19, [sp, #0x10]
    ldp     x29, x30, [sp], #0x20
    ret
    .cfi_endproc

.subsections_via_symbols

#endif /* __aarch64__ */

#endif /* !AS_MAX_PORTABILITY */
