; fuzz -- calling x87 code with a set FPU state, and taking what it leaves (test/fuzz.h's X87Io)
;   void __cdecl x87_call(X87Io* io)
; FNINIT, the case's control word, its inputs pushed so in[0] ends up in ST0, its stack words pushed
; (in[0] lowest), the registers set; the call; then the registers, how far ESP moved, and FNSAVE's image.
bits 32
section .text
global _x87_call

%define IO_CW      0
%define IO_NST     4
%define IO_ST      8
%define IO_REGS    88       ; eax edx ebx ecx esi edi ebp
%define IO_NSTACK  116
%define IO_STACK   120      ; 8 words
%define IO_OUT     152      ; eax edx ebx ecx esi edi ebp
%define IO_ESPD    180
%define IO_FPU     184      ; 108 bytes
%define IO_TARGET  292

_x87_call:
    pushad
    mov ebx, [esp + 36]
    mov [io], ebx
    mov [saved_esp], esp
    mov eax, [ebx + IO_TARGET]
    mov [target], eax
    fninit
    fldcw [ebx + IO_CW]
    mov ecx, [ebx + IO_NST]
.load:
    test ecx, ecx
    jz .loaded
    dec ecx
    imul eax, ecx, 10
    fld tword [ebx + IO_ST + eax]
    jmp .load
.loaded:
    mov ecx, [ebx + IO_NSTACK]
.push:
    test ecx, ecx
    jz .pushed
    dec ecx
    push dword [ebx + IO_STACK + ecx*4]
    jmp .push
.pushed:
    mov [before], esp
    mov eax, [ebx + IO_REGS]
    mov edx, [ebx + IO_REGS + 4]
    mov ecx, [ebx + IO_REGS + 12]
    mov esi, [ebx + IO_REGS + 16]
    mov edi, [ebx + IO_REGS + 20]
    mov ebp, [ebx + IO_REGS + 24]
    mov ebx, [ebx + IO_REGS + 8]
    call [target]
    mov [tmp], ebx
    mov ebx, [io]
    mov [ebx + IO_OUT], eax
    mov [ebx + IO_OUT + 4], edx
    mov eax, [tmp]
    mov [ebx + IO_OUT + 8], eax
    mov [ebx + IO_OUT + 12], ecx
    mov [ebx + IO_OUT + 16], esi
    mov [ebx + IO_OUT + 20], edi
    mov [ebx + IO_OUT + 24], ebp
    mov eax, esp
    sub eax, [before]
    mov [ebx + IO_ESPD], eax
    fnsave [ebx + IO_FPU]
    mov esp, [saved_esp]
    popad
    ret

section .bss
io:        resd 1
saved_esp: resd 1
before:    resd 1
target:    resd 1
tmp:       resd 1
