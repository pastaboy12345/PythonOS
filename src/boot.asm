BITS 32

SECTION .multiboot
ALIGN 8
mb2_header_start:
    dd 0xE85250D6
    dd 0
    dd mb2_header_end - mb2_header_start
    dd -(0xE85250D6 + 0 + (mb2_header_end - mb2_header_start))

    dw 5
    dw 0
    dd 20
    ; Request any available framebuffer mode (width/height/depth = 0).
    ; Some UEFI/OVMF setups fail if we hard-require a specific resolution.
    dd 0
    dd 0
    dd 0
    align 8, db 0

    dw 0
    dw 0
    dd 8
mb2_header_end:

SECTION .text
global start
extern kernel_main

start:
    cli

    mov [mb2_magic], eax
    mov [mb2_info_ptr], ebx

    mov esp, stack_top
    xor ebp, ebp

    mov eax, pdpt_table
    or eax, 0x03
    mov [pml4_table], eax
    mov dword [pml4_table + 4], 0

    xor ecx, ecx
.map_pdpt_entries:
    mov eax, pd_tables
    mov edx, ecx
    shl edx, 12
    add eax, edx
    or eax, 0x03
    mov [pdpt_table + ecx * 8], eax
    mov dword [pdpt_table + ecx * 8 + 4], 0
    inc ecx
    cmp ecx, 4
    jne .map_pdpt_entries

    xor ecx, ecx
.map_identity_2m:
    mov eax, ecx
    shl eax, 21
    or eax, 0x83
    mov [pd_tables + ecx * 8], eax
    mov dword [pd_tables + ecx * 8 + 4], 0
    inc ecx
    cmp ecx, 2048
    jne .map_identity_2m

    mov eax, cr0
    and eax, ~(1 << 2)          ; clear EM
    or eax, (1 << 1)            ; set MP
    mov cr0, eax

    mov eax, cr4
    or eax, (1 << 5) | (1 << 9) | (1 << 10)   ; PAE + OSFXSR + OSXMMEXCPT
    mov cr4, eax

    fninit

    mov eax, pml4_table
    mov cr3, eax

    mov ecx, 0xC0000080
    rdmsr
    or eax, (1 << 8)
    wrmsr

    mov eax, cr0
    or eax, (1 << 31)
    mov cr0, eax

    lgdt [gdt64_ptr]
    jmp 0x08:long_mode_start

BITS 64
long_mode_start:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax

    mov rsp, stack_top
    xor rbp, rbp

    mov edi, dword [rel mb2_magic]
    mov esi, dword [rel mb2_info_ptr]

    call kernel_main

.hang:
    hlt
    jmp .hang

SECTION .rodata
ALIGN 8
gdt64:
    dq 0x0000000000000000
    dq 0x00AF9A000000FFFF
    dq 0x00AF92000000FFFF
gdt64_end:

gdt64_ptr:
    dw gdt64_end - gdt64 - 1
    dq gdt64

SECTION .bss
ALIGN 4096
pml4_table:
    resq 512

ALIGN 4096
pdpt_table:
    resq 512

ALIGN 4096
pd_tables:
    resq (512 * 4)

ALIGN 8
mb2_magic:
    resd 1

mb2_info_ptr:
    resd 1

alignb 16
stack_bottom:
    resb 16384
stack_top:
