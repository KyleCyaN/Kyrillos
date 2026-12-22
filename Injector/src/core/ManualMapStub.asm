OPTION CASEMAP:NONE

STUB_PARAMETERS STRUCT
    tlsAlloc         QWORD ?
    getProcessHeap   QWORD ?
    heapAlloc        QWORD ?
    tlsSetValue      QWORD ?
    module           QWORD ?
    entryPoint       QWORD ?
    addressOfIndex   QWORD ?
    templateStart    QWORD ?
    templateEnd      QWORD ?
    zeroFill         QWORD ?
    callbacks        QWORD ?
    hasTls           DWORD ?
    phase            DWORD ?
    entryResult      DWORD ?
    tlsAllocResult   DWORD ?
    tlsSetResult     DWORD ?
    reserved         DWORD ?
    originMagic      DWORD ?
    originVersion    DWORD ?
    originHeap       QWORD ?
    originBuffer     QWORD ?
    originBytes      QWORD ?
    heapFree         QWORD ?
STUB_PARAMETERS ENDS

PHASE_STARTED       EQU 1
PHASE_TLS_INDEX     EQU 2
PHASE_TLS_DATA      EQU 3
PHASE_TLS_SET       EQU 4
PHASE_CALLBACKS     EQU 5
PHASE_ENTRY         EQU 6
PHASE_COMPLETE      EQU 7

.code
StubEntry PROC FRAME
    push rbx
    .pushreg rbx
    push rsi
    .pushreg rsi
    push rdi
    .pushreg rdi
    push r12
    .pushreg r12
    push r13
    .pushreg r13
    push r14
    .pushreg r14
    push r15
    .pushreg r15
    sub rsp, 20h
    .allocstack 20h
    .endprolog

    mov r15, rcx
    mov DWORD PTR [r15 + STUB_PARAMETERS.phase], PHASE_STARTED
    cmp DWORD PTR [r15 + STUB_PARAMETERS.hasTls], 0
    je check_callbacks

    call QWORD PTR [r15 + STUB_PARAMETERS.tlsAlloc]
    mov DWORD PTR [r15 + STUB_PARAMETERS.tlsAllocResult], eax
    cmp eax, 0FFFFFFFFh
    je stub_failed
    mov rcx, QWORD PTR [r15 + STUB_PARAMETERS.addressOfIndex]
    mov DWORD PTR [rcx], eax
    mov ebx, eax
    mov DWORD PTR [r15 + STUB_PARAMETERS.phase], PHASE_TLS_INDEX

    mov rax, QWORD PTR [r15 + STUB_PARAMETERS.templateEnd]
    sub rax, QWORD PTR [r15 + STUB_PARAMETERS.templateStart]
    jc stub_failed
    add rax, QWORD PTR [r15 + STUB_PARAMETERS.zeroFill]
    jc stub_failed
    mov r12, rax
    test r12, r12
    jz check_callbacks

    call QWORD PTR [r15 + STUB_PARAMETERS.getProcessHeap]
    mov r13, rax
    test rax, rax
    jz stub_failed
    mov QWORD PTR [r15 + STUB_PARAMETERS.originHeap], rax
    mov QWORD PTR [r15 + STUB_PARAMETERS.originBytes], r12
    mov rcx, r13
    xor edx, edx
    mov r8, r12
    call QWORD PTR [r15 + STUB_PARAMETERS.heapAlloc]
    mov r14, rax
    test rax, rax
    jz stub_failed
    mov QWORD PTR [r15 + STUB_PARAMETERS.originBuffer], rax

    mov rsi, QWORD PTR [r15 + STUB_PARAMETERS.templateStart]
    mov rcx, QWORD PTR [r15 + STUB_PARAMETERS.templateEnd]
    sub rcx, rsi
    mov rdi, r14
    rep movsb
    mov rcx, QWORD PTR [r15 + STUB_PARAMETERS.zeroFill]
    test rcx, rcx
    jz tls_set
    xor al, al
    rep stosb
tls_set:
    mov DWORD PTR [r15 + STUB_PARAMETERS.phase], PHASE_TLS_DATA
    mov ecx, ebx
    mov rdx, r14
    call QWORD PTR [r15 + STUB_PARAMETERS.tlsSetValue]
    mov DWORD PTR [r15 + STUB_PARAMETERS.tlsSetResult], eax
    test eax, eax
    jz tls_publish_failed
    mov DWORD PTR [r15 + STUB_PARAMETERS.phase], PHASE_TLS_SET

check_callbacks:
    mov DWORD PTR [r15 + STUB_PARAMETERS.phase], PHASE_CALLBACKS
    mov r14, QWORD PTR [r15 + STUB_PARAMETERS.callbacks]
    test r14, r14
    jz call_entry
callback_loop:
    mov r10, QWORD PTR [r14]
    test r10, r10
    jz call_entry
    mov rcx, QWORD PTR [r15 + STUB_PARAMETERS.module]
    mov edx, 1
    xor r8d, r8d
    call r10
    add r14, 8
    jmp callback_loop

call_entry:
    mov DWORD PTR [r15 + STUB_PARAMETERS.phase], PHASE_ENTRY
    mov rcx, QWORD PTR [r15 + STUB_PARAMETERS.module]
    mov edx, 1
    lea r8, [r15 + STUB_PARAMETERS.originMagic]
    call QWORD PTR [r15 + STUB_PARAMETERS.entryPoint]
    mov DWORD PTR [r15 + STUB_PARAMETERS.entryResult], eax
    mov DWORD PTR [r15 + STUB_PARAMETERS.phase], PHASE_COMPLETE
    jmp stub_return
tls_publish_failed:
    ; No slot published this buffer: release using the paired process heap.
    mov rcx, r13
    xor edx, edx
    mov r8, r14
    call QWORD PTR [r15 + STUB_PARAMETERS.heapFree]
    test eax, eax
    jz stub_failed
    mov QWORD PTR [r15 + STUB_PARAMETERS.originBuffer], 0
stub_failed:
    ; Failure retains allocations/index; no callback or entry is invoked.
    xor eax, eax
stub_return:
    ; Preserve the baseline DWORD thread result: the DLL entry's EAX.
    add rsp, 20h
    pop r15
    pop r14
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
StubEntry ENDP
END
