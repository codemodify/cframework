#include "switch.h"

// One routine per CPU: push the registers the calling convention says a callee must keep, store the stack pointer,
// load the other one, pop its registers, return into it. A fresh context's stack is laid out as if it had been
// switched away from at the start of cframeworkTaskBoot, which calls the entry with its argument. The layouts below and
// cframeworkTaskStack's must match: each lists the saved registers from the stack pointer up.

#if !defined(cframework_os_windows)

#if defined(__APPLE__)
#define cframeworkAsmBegin(name) ".text\n.globl _" name "\n.private_extern _" name "\n.p2align 4\n_" name ":\n"
#define cframeworkAsmEnd(name)	  ""
#define cframeworkAsmName(name)  "_" name
#else
#define cframeworkAsmBegin(name) ".text\n.globl " name "\n.hidden " name "\n.type " name ", %function\n.p2align 4\n" name ":\n"
#define cframeworkAsmEnd(name)	  ".size " name ", . - " name "\n"
#define cframeworkAsmName(name)  name
#endif

[[gnu::visibility("hidden")]] void cframeworkTaskBoot(void);

// the highest address 16-aligned, less `slack` bytes kept free above the first frame
static uintptr cframeworkTaskTop(pointer top, usize slack) { return ((uintptr)top & ~(uintptr)15) - slack; }

#if defined(__x86_64__)

// rbx, rbp, r12-r15 (System V; Windows uses fibers)
__asm__(cframeworkAsmBegin("cframeworkTaskSwitch")
		"	pushq %rbp\n"
		"	pushq %rbx\n"
		"	pushq %r12\n"
		"	pushq %r13\n"
		"	pushq %r14\n"
		"	pushq %r15\n"
		"	movq %rsp, (%rdi)\n"
		"	movq %rsi, %rsp\n"
		"	popq %r15\n"
		"	popq %r14\n"
		"	popq %r13\n"
		"	popq %r12\n"
		"	popq %rbx\n"
		"	popq %rbp\n"
		"	retq\n" cframeworkAsmEnd("cframeworkTaskSwitch")
		cframeworkAsmBegin("cframeworkTaskBoot")
		"	movq %rbx, %rdi\n"
		"	callq *%r12\n"
		"	ud2\n" cframeworkAsmEnd("cframeworkTaskBoot"));

pointer cframeworkTaskStack(pointer top, void (*entry)(pointer), pointer argument) {
	uintptr* slots = (uintptr*)(cframeworkTaskTop(top, 16) - 7 * sizeof(uintptr));	 // the boot starts 16-aligned
	slots[0] = slots[1] = slots[2] = 0;													// r15, r14, r13
	slots[3] = (uintptr)entry;															// r12
	slots[4] = (uintptr)argument;														// rbx
	slots[5] = 0;																		// rbp
	slots[6] = (uintptr)cframeworkTaskBoot;												// the return address
	return slots;
}

#elif defined(__i386__)

// ebx, esi, edi, ebp (cdecl); the arguments are on the stack
__asm__(cframeworkAsmBegin("cframeworkTaskSwitch")
		"	movl 4(%esp), %eax\n"
		"	movl 8(%esp), %edx\n"
		"	pushl %ebp\n"
		"	pushl %ebx\n"
		"	pushl %esi\n"
		"	pushl %edi\n"
		"	movl %esp, (%eax)\n"
		"	movl %edx, %esp\n"
		"	popl %edi\n"
		"	popl %esi\n"
		"	popl %ebx\n"
		"	popl %ebp\n"
		"	ret\n" cframeworkAsmEnd("cframeworkTaskSwitch")
		cframeworkAsmBegin("cframeworkTaskBoot")
		"	subl $12, %esp\n"  // 16-aligned at the call, as the i386 System V ABI asks
		"	pushl %ebx\n"
		"	call *%esi\n"
		"	ud2\n" cframeworkAsmEnd("cframeworkTaskBoot"));

pointer cframeworkTaskStack(pointer top, void (*entry)(pointer), pointer argument) {
	uintptr* slots = (uintptr*)(cframeworkTaskTop(top, 16) - 5 * sizeof(uintptr));
	slots[0] = 0;					  // edi
	slots[1] = (uintptr)entry;		  // esi
	slots[2] = (uintptr)argument;	  // ebx
	slots[3] = 0;					  // ebp
	slots[4] = (uintptr)cframeworkTaskBoot;
	return slots;
}

#elif defined(__aarch64__)

// x19-x28, x29 (the frame pointer), x30 (the return address), d8-d15 (AAPCS64); x18 is the platform's, untouched
__asm__(cframeworkAsmBegin("cframeworkTaskSwitch")
		"	sub sp, sp, #160\n"
		"	stp x19, x20, [sp, #0]\n"
		"	stp x21, x22, [sp, #16]\n"
		"	stp x23, x24, [sp, #32]\n"
		"	stp x25, x26, [sp, #48]\n"
		"	stp x27, x28, [sp, #64]\n"
		"	stp x29, x30, [sp, #80]\n"
		"	stp d8, d9, [sp, #96]\n"
		"	stp d10, d11, [sp, #112]\n"
		"	stp d12, d13, [sp, #128]\n"
		"	stp d14, d15, [sp, #144]\n"
		"	mov x2, sp\n"
		"	str x2, [x0]\n"
		"	mov sp, x1\n"
		"	ldp x19, x20, [sp, #0]\n"
		"	ldp x21, x22, [sp, #16]\n"
		"	ldp x23, x24, [sp, #32]\n"
		"	ldp x25, x26, [sp, #48]\n"
		"	ldp x27, x28, [sp, #64]\n"
		"	ldp x29, x30, [sp, #80]\n"
		"	ldp d8, d9, [sp, #96]\n"
		"	ldp d10, d11, [sp, #112]\n"
		"	ldp d12, d13, [sp, #128]\n"
		"	ldp d14, d15, [sp, #144]\n"
		"	add sp, sp, #160\n"
		"	ret\n" cframeworkAsmEnd("cframeworkTaskSwitch")
		cframeworkAsmBegin("cframeworkTaskBoot")
		"	mov x0, x19\n"
		"	blr x20\n"
		"	brk #0\n" cframeworkAsmEnd("cframeworkTaskBoot"));

pointer cframeworkTaskStack(pointer top, void (*entry)(pointer), pointer argument) {
	uintptr* slots = (uintptr*)(cframeworkTaskTop(top, 0) - 160);
	for (usize i = 0; i < 20; i++) {
		slots[i] = 0;
	}
	slots[0] = (uintptr)argument;  // x19
	slots[1] = (uintptr)entry;	   // x20
	slots[11] = (uintptr)cframeworkTaskBoot;  // x30
	return slots;
}

#elif defined(__arm__)

// r4-r11 and lr, with r3 as padding to keep 8-byte alignment (AAPCS); d8-d15 when the CPU has a floating-point unit.
// In ARM mode, which every ARM CPU since ARMv4T runs; Thumb callers reach it through the linker's interworking.
#if defined(__SOFTFP__)
#define cframeworkArmFloats(instruction) ""
enum { cframeworkArmFloatBytes = 0 };
#else
#define cframeworkArmFloats(instruction) "	" instruction " {d8-d15}\n"
enum { cframeworkArmFloatBytes = 64 };
#endif
#if defined(__thumb__)
#define cframeworkArmModeAfter ".thumb\n"
#else
#define cframeworkArmModeAfter ".arm\n"
#endif

__asm__(".syntax unified\n.arm\n" cframeworkAsmBegin("cframeworkTaskSwitch")
		"	push {r3-r11, lr}\n"
		cframeworkArmFloats("vpush")
		"	str sp, [r0]\n"
		"	mov sp, r1\n"
		cframeworkArmFloats("vpop")
		"	pop {r3-r11, lr}\n"
		"	bx lr\n" cframeworkAsmEnd("cframeworkTaskSwitch")
		cframeworkAsmBegin("cframeworkTaskBoot")
		"	mov r0, r4\n"
		"	blx r5\n"
		"	bkpt #0\n" cframeworkAsmEnd("cframeworkTaskBoot") cframeworkArmModeAfter);

pointer cframeworkTaskStack(pointer top, void (*entry)(pointer), pointer argument) {
	uintptr base = cframeworkTaskTop(top, 0) - 40 - cframeworkArmFloatBytes;
	uintptr* floats = (uintptr*)base;
	for (usize i = 0; i < cframeworkArmFloatBytes / sizeof(uintptr); i++) {
		floats[i] = 0;
	}
	uintptr* slots = (uintptr*)(base + cframeworkArmFloatBytes);  // r3 to r11, then lr
	for (usize i = 0; i < 10; i++) {
		slots[i] = 0;
	}
	slots[1] = (uintptr)argument;  // r4
	slots[2] = (uintptr)entry;	   // r5
	slots[9] = (uintptr)cframeworkTaskBoot;
	return (pointer)base;
}

#elif defined(__mips__) && _MIPS_SIM == _ABIO32

// s0-s7, fp, gp and ra; f20-f30 (the even ones, as doubles) with a floating-point unit (o32)
#if defined(__mips_hard_float)
#define cframeworkMipsFloats(instruction)                                                                             \
	"	" instruction " $f20, 48($sp)\n	" instruction " $f22, 56($sp)\n	" instruction " $f24, 64($sp)\n	" instruction \
	" $f26, 72($sp)\n	" instruction " $f28, 80($sp)\n	" instruction " $f30, 88($sp)\n"
#else
#define cframeworkMipsFloats(instruction) ""
#endif

__asm__(".set push\n.set noreorder\n.set nomacro\n" cframeworkAsmBegin("cframeworkTaskSwitch")
		"	addiu $sp, $sp, -96\n"
		"	sw $s0, 0($sp)\n"
		"	sw $s1, 4($sp)\n"
		"	sw $s2, 8($sp)\n"
		"	sw $s3, 12($sp)\n"
		"	sw $s4, 16($sp)\n"
		"	sw $s5, 20($sp)\n"
		"	sw $s6, 24($sp)\n"
		"	sw $s7, 28($sp)\n"
		"	sw $fp, 32($sp)\n"
		"	sw $gp, 36($sp)\n"
		"	sw $ra, 40($sp)\n"
		cframeworkMipsFloats("sdc1")
		"	sw $sp, 0($a0)\n"
		"	move $sp, $a1\n"
		"	lw $s0, 0($sp)\n"
		"	lw $s1, 4($sp)\n"
		"	lw $s2, 8($sp)\n"
		"	lw $s3, 12($sp)\n"
		"	lw $s4, 16($sp)\n"
		"	lw $s5, 20($sp)\n"
		"	lw $s6, 24($sp)\n"
		"	lw $s7, 28($sp)\n"
		"	lw $fp, 32($sp)\n"
		"	lw $gp, 36($sp)\n"
		"	lw $ra, 40($sp)\n"
		cframeworkMipsFloats("ldc1")
		"	jr $ra\n"
		"	addiu $sp, $sp, 96\n" cframeworkAsmEnd("cframeworkTaskSwitch")
		cframeworkAsmBegin("cframeworkTaskBoot")
		"	move $a0, $s0\n"
		"	move $t9, $s1\n"
		"	jalr $t9\n"
		"	addiu $sp, $sp, -16\n"	// the callee's four argument words (o32)
		"	break\n" cframeworkAsmEnd("cframeworkTaskBoot") ".set pop\n");

pointer cframeworkTaskStack(pointer top, void (*entry)(pointer), pointer argument) {
	uintptr gp;
	__asm__("move %0, $gp" : "=r"(gp));
	uintptr* slots = (uintptr*)(cframeworkTaskTop(top, 16) - 96);
	for (usize i = 0; i < 24; i++) {
		slots[i] = 0;
	}
	slots[0] = (uintptr)argument;  // s0
	slots[1] = (uintptr)entry;	   // s1
	slots[9] = gp;
	slots[10] = (uintptr)cframeworkTaskBoot;  // ra
	return slots;
}

#elif defined(__mips__) && _MIPS_SIM == _ABI64

// s0-s7, fp, gp and ra; f24-f31 with a floating-point unit (n64)
#if defined(__mips_hard_float)
#define cframeworkMipsFloats(instruction)                                                                                     \
	"	" instruction " $f24, 88($sp)\n	" instruction " $f25, 96($sp)\n	" instruction " $f26, 104($sp)\n	" instruction \
	" $f27, 112($sp)\n	" instruction " $f28, 120($sp)\n	" instruction " $f29, 128($sp)\n	" instruction                \
	" $f30, 136($sp)\n	" instruction " $f31, 144($sp)\n"
#else
#define cframeworkMipsFloats(instruction) ""
#endif

__asm__(".set push\n.set noreorder\n.set nomacro\n" cframeworkAsmBegin("cframeworkTaskSwitch")
		"	daddiu $sp, $sp, -160\n"
		"	sd $s0, 0($sp)\n"
		"	sd $s1, 8($sp)\n"
		"	sd $s2, 16($sp)\n"
		"	sd $s3, 24($sp)\n"
		"	sd $s4, 32($sp)\n"
		"	sd $s5, 40($sp)\n"
		"	sd $s6, 48($sp)\n"
		"	sd $s7, 56($sp)\n"
		"	sd $fp, 64($sp)\n"
		"	sd $gp, 72($sp)\n"
		"	sd $ra, 80($sp)\n"
		cframeworkMipsFloats("sdc1")
		"	sd $sp, 0($a0)\n"
		"	move $sp, $a1\n"
		"	ld $s0, 0($sp)\n"
		"	ld $s1, 8($sp)\n"
		"	ld $s2, 16($sp)\n"
		"	ld $s3, 24($sp)\n"
		"	ld $s4, 32($sp)\n"
		"	ld $s5, 40($sp)\n"
		"	ld $s6, 48($sp)\n"
		"	ld $s7, 56($sp)\n"
		"	ld $fp, 64($sp)\n"
		"	ld $gp, 72($sp)\n"
		"	ld $ra, 80($sp)\n"
		cframeworkMipsFloats("ldc1")
		"	jr $ra\n"
		"	daddiu $sp, $sp, 160\n" cframeworkAsmEnd("cframeworkTaskSwitch")
		cframeworkAsmBegin("cframeworkTaskBoot")
		"	move $a0, $s0\n"
		"	move $t9, $s1\n"
		"	jalr $t9\n"
		"	nop\n"
		"	break\n" cframeworkAsmEnd("cframeworkTaskBoot") ".set pop\n");

pointer cframeworkTaskStack(pointer top, void (*entry)(pointer), pointer argument) {
	uintptr gp;
	__asm__("move %0, $gp" : "=r"(gp));
	uintptr* slots = (uintptr*)(cframeworkTaskTop(top, 0) - 160);
	for (usize i = 0; i < 20; i++) {
		slots[i] = 0;
	}
	slots[0] = (uintptr)argument;  // s0
	slots[1] = (uintptr)entry;	   // s1
	slots[9] = gp;
	slots[10] = (uintptr)cframeworkTaskBoot;  // ra
	return slots;
}

#elif defined(__powerpc__) && !defined(__powerpc64__)

// r14-r31, cr and lr; f14-f31 with a floating-point unit (System V); r2 (the thread pointer) and r13 are untouched
#if defined(__SPE__)
#error "tasks: PowerPC's SPE keeps the upper halves of r14-r31 too, which cframeworkTaskSwitch does not save yet"
#endif
#if defined(_SOFT_FLOAT) || defined(__NO_FPRS__)
#define cframeworkPpcFloats(instruction) ""
#define cframeworkPpcFrame				  "96"
enum { cframeworkPpcFrameBytes = 96 };
#else
#define cframeworkPpcFloats(instruction)                                                                                    \
	"	" instruction " 14, 96(1)\n	" instruction " 15, 104(1)\n	" instruction " 16, 112(1)\n	" instruction          \
	" 17, 120(1)\n	" instruction " 18, 128(1)\n	" instruction " 19, 136(1)\n	" instruction " 20, 144(1)\n	" instruction \
	" 21, 152(1)\n	" instruction " 22, 160(1)\n	" instruction " 23, 168(1)\n	" instruction " 24, 176(1)\n	" instruction \
	" 25, 184(1)\n	" instruction " 26, 192(1)\n	" instruction " 27, 200(1)\n	" instruction " 28, 208(1)\n	" instruction \
	" 29, 216(1)\n	" instruction " 30, 224(1)\n	" instruction " 31, 232(1)\n"
#define cframeworkPpcFrame "240"
enum { cframeworkPpcFrameBytes = 240 };
#endif

__asm__(cframeworkAsmBegin("cframeworkTaskSwitch")
		"	stwu 1, -" cframeworkPpcFrame "(1)\n"
		"	mflr 0\n"
		"	stw 0, 92(1)\n"
		"	mfcr 0\n"
		"	stw 0, 88(1)\n"
		"	stmw 14, 16(1)\n"
		cframeworkPpcFloats("stfd")
		"	stw 1, 0(3)\n"
		"	mr 1, 4\n"
		"	lmw 14, 16(1)\n"
		cframeworkPpcFloats("lfd")
		"	lwz 0, 88(1)\n"
		"	mtcr 0\n"
		"	lwz 0, 92(1)\n"
		"	mtlr 0\n"
		"	addi 1, 1, " cframeworkPpcFrame "\n"
		"	blr\n" cframeworkAsmEnd("cframeworkTaskSwitch")
		cframeworkAsmBegin("cframeworkTaskBoot")
		"	mr 3, 14\n"
		"	mtctr 15\n"
		"	li 0, 0\n"
		"	stwu 1, -16(1)\n"
		"	bctrl\n"
		"	trap\n" cframeworkAsmEnd("cframeworkTaskBoot"));

pointer cframeworkTaskStack(pointer top, void (*entry)(pointer), pointer argument) {
	uintptr* slots = (uintptr*)(cframeworkTaskTop(top, 32) - cframeworkPpcFrameBytes);
	for (usize i = 0; i < cframeworkPpcFrameBytes / sizeof(uintptr); i++) {
		slots[i] = 0;
	}
	slots[4] = (uintptr)argument;  // r14, at 16
	slots[5] = (uintptr)entry;	   // r15
	slots[23] = (uintptr)cframeworkTaskBoot;  // lr, at 92
	return slots;
}

#elif defined(__powerpc64__) && defined(_CALL_ELF) && _CALL_ELF == 2

// r14-r31, r2 (the TOC), cr, lr, f14-f31 and v20-v31 (ELFv2); r13, the thread pointer, is untouched
#define cframeworkPpc64Vector(number, offset) "	li 0, " #offset "\n	stvx " #number ", 1, 0\n"
#define cframeworkPpc64VectorLoad(number, offset) "	li 0, " #offset "\n	lvx " #number ", 1, 0\n"

__asm__(cframeworkAsmBegin("cframeworkTaskSwitch")
		"	stdu 1, -544(1)\n"
		"	mflr 0\n"
		"	std 0, 192(1)\n"
		"	mfcr 0\n"
		"	std 0, 184(1)\n"
		"	std 2, 176(1)\n"
		"	std 14, 32(1)\n	std 15, 40(1)\n	std 16, 48(1)\n	std 17, 56(1)\n	std 18, 64(1)\n	std 19, 72(1)\n"
		"	std 20, 80(1)\n	std 21, 88(1)\n	std 22, 96(1)\n	std 23, 104(1)\n	std 24, 112(1)\n	std 25, 120(1)\n"
		"	std 26, 128(1)\n	std 27, 136(1)\n	std 28, 144(1)\n	std 29, 152(1)\n	std 30, 160(1)\n	std 31, 168(1)\n"
		"	stfd 14, 200(1)\n	stfd 15, 208(1)\n	stfd 16, 216(1)\n	stfd 17, 224(1)\n	stfd 18, 232(1)\n	stfd 19, 240(1)\n"
		"	stfd 20, 248(1)\n	stfd 21, 256(1)\n	stfd 22, 264(1)\n	stfd 23, 272(1)\n	stfd 24, 280(1)\n	stfd 25, 288(1)\n"
		"	stfd 26, 296(1)\n	stfd 27, 304(1)\n	stfd 28, 312(1)\n	stfd 29, 320(1)\n	stfd 30, 328(1)\n	stfd 31, 336(1)\n"
		cframeworkPpc64Vector(20, 352) cframeworkPpc64Vector(21, 368) cframeworkPpc64Vector(22, 384) cframeworkPpc64Vector(23, 400)
		cframeworkPpc64Vector(24, 416) cframeworkPpc64Vector(25, 432) cframeworkPpc64Vector(26, 448) cframeworkPpc64Vector(27, 464)
		cframeworkPpc64Vector(28, 480) cframeworkPpc64Vector(29, 496) cframeworkPpc64Vector(30, 512) cframeworkPpc64Vector(31, 528)
		"	std 1, 0(3)\n"
		"	mr 1, 4\n"
		cframeworkPpc64VectorLoad(20, 352) cframeworkPpc64VectorLoad(21, 368) cframeworkPpc64VectorLoad(22, 384) cframeworkPpc64VectorLoad(23, 400)
		cframeworkPpc64VectorLoad(24, 416) cframeworkPpc64VectorLoad(25, 432) cframeworkPpc64VectorLoad(26, 448) cframeworkPpc64VectorLoad(27, 464)
		cframeworkPpc64VectorLoad(28, 480) cframeworkPpc64VectorLoad(29, 496) cframeworkPpc64VectorLoad(30, 512) cframeworkPpc64VectorLoad(31, 528)
		"	lfd 14, 200(1)\n	lfd 15, 208(1)\n	lfd 16, 216(1)\n	lfd 17, 224(1)\n	lfd 18, 232(1)\n	lfd 19, 240(1)\n"
		"	lfd 20, 248(1)\n	lfd 21, 256(1)\n	lfd 22, 264(1)\n	lfd 23, 272(1)\n	lfd 24, 280(1)\n	lfd 25, 288(1)\n"
		"	lfd 26, 296(1)\n	lfd 27, 304(1)\n	lfd 28, 312(1)\n	lfd 29, 320(1)\n	lfd 30, 328(1)\n	lfd 31, 336(1)\n"
		"	ld 14, 32(1)\n	ld 15, 40(1)\n	ld 16, 48(1)\n	ld 17, 56(1)\n	ld 18, 64(1)\n	ld 19, 72(1)\n"
		"	ld 20, 80(1)\n	ld 21, 88(1)\n	ld 22, 96(1)\n	ld 23, 104(1)\n	ld 24, 112(1)\n	ld 25, 120(1)\n"
		"	ld 26, 128(1)\n	ld 27, 136(1)\n	ld 28, 144(1)\n	ld 29, 152(1)\n	ld 30, 160(1)\n	ld 31, 168(1)\n"
		"	ld 2, 176(1)\n"
		"	ld 0, 184(1)\n"
		"	mtcr 0\n"
		"	ld 0, 192(1)\n"
		"	mtlr 0\n"
		"	addi 1, 1, 544\n"
		"	blr\n" cframeworkAsmEnd("cframeworkTaskSwitch")
		cframeworkAsmBegin("cframeworkTaskBoot")
		"	mr 3, 14\n"
		"	mr 12, 15\n"  // ELFv2: a function's global entry finds its TOC from r12
		"	mtctr 12\n"
		"	stdu 1, -32(1)\n"
		"	bctrl\n"
		"	trap\n" cframeworkAsmEnd("cframeworkTaskBoot"));

pointer cframeworkTaskStack(pointer top, void (*entry)(pointer), pointer argument) {
	uintptr toc;
	__asm__("mr %0, 2" : "=r"(toc));
	uintptr* slots = (uintptr*)(cframeworkTaskTop(top, 64) - 544);
	for (usize i = 0; i < 544 / sizeof(uintptr); i++) {
		slots[i] = 0;
	}
	slots[4] = (uintptr)argument;  // r14, at 32
	slots[5] = (uintptr)entry;	   // r15
	slots[22] = toc;			   // r2, at 176
	slots[24] = (uintptr)cframeworkTaskBoot;  // lr, at 192
	return slots;
}

#elif defined(__riscv) && __riscv_xlen == 64

// ra, s0-s11; fs0-fs11 with the D extension (LP64D); gp and tp are the program's and the thread's, untouched
#if defined(__riscv_flen) && __riscv_flen == 64
#define cframeworkRiscvFloats(instruction)                                                                                   \
	"	" instruction " fs0, 104(sp)\n	" instruction " fs1, 112(sp)\n	" instruction " fs2, 120(sp)\n	" instruction       \
	" fs3, 128(sp)\n	" instruction " fs4, 136(sp)\n	" instruction " fs5, 144(sp)\n	" instruction " fs6, 152(sp)\n	" \
	instruction " fs7, 160(sp)\n	" instruction " fs8, 168(sp)\n	" instruction " fs9, 176(sp)\n	" instruction           \
	" fs10, 184(sp)\n	" instruction " fs11, 192(sp)\n"
#else
#define cframeworkRiscvFloats(instruction) ""
#endif

__asm__(cframeworkAsmBegin("cframeworkTaskSwitch")
		"	addi sp, sp, -208\n"
		"	sd ra, 0(sp)\n"
		"	sd s0, 8(sp)\n	sd s1, 16(sp)\n	sd s2, 24(sp)\n	sd s3, 32(sp)\n	sd s4, 40(sp)\n	sd s5, 48(sp)\n"
		"	sd s6, 56(sp)\n	sd s7, 64(sp)\n	sd s8, 72(sp)\n	sd s9, 80(sp)\n	sd s10, 88(sp)\n	sd s11, 96(sp)\n"
		cframeworkRiscvFloats("fsd")
		"	sd sp, 0(a0)\n"
		"	mv sp, a1\n"
		"	ld ra, 0(sp)\n"
		"	ld s0, 8(sp)\n	ld s1, 16(sp)\n	ld s2, 24(sp)\n	ld s3, 32(sp)\n	ld s4, 40(sp)\n	ld s5, 48(sp)\n"
		"	ld s6, 56(sp)\n	ld s7, 64(sp)\n	ld s8, 72(sp)\n	ld s9, 80(sp)\n	ld s10, 88(sp)\n	ld s11, 96(sp)\n"
		cframeworkRiscvFloats("fld")
		"	addi sp, sp, 208\n"
		"	ret\n" cframeworkAsmEnd("cframeworkTaskSwitch")
		cframeworkAsmBegin("cframeworkTaskBoot")
		"	mv a0, s0\n"
		"	jalr s1\n"
		"	ebreak\n" cframeworkAsmEnd("cframeworkTaskBoot"));

pointer cframeworkTaskStack(pointer top, void (*entry)(pointer), pointer argument) {
	uintptr* slots = (uintptr*)(cframeworkTaskTop(top, 0) - 208);
	for (usize i = 0; i < 26; i++) {
		slots[i] = 0;
	}
	slots[0] = (uintptr)cframeworkTaskBoot; // ra
	slots[1] = (uintptr)argument;           // s0
	slots[2] = (uintptr)entry;              // s1
	return slots;
}

#elif defined(__s390x__)

// r6-r14 (r14 is the return address) into the 160-byte area the caller keeps for them at 48, then f8-f15 below the
// stack pointer (the s390x ELF ABI)
__asm__(cframeworkAsmBegin("cframeworkTaskSwitch")
		"	stmg %r6, %r14, 48(%r15)\n"
		"	aghi %r15, -64\n"
		"	std %f8, 0(%r15)\n	std %f9, 8(%r15)\n	std %f10, 16(%r15)\n	std %f11, 24(%r15)\n"
		"	std %f12, 32(%r15)\n	std %f13, 40(%r15)\n	std %f14, 48(%r15)\n	std %f15, 56(%r15)\n"
		"	stg %r15, 0(%r2)\n"
		"	lgr %r15, %r3\n"
		"	ld %f8, 0(%r15)\n	ld %f9, 8(%r15)\n	ld %f10, 16(%r15)\n	ld %f11, 24(%r15)\n"
		"	ld %f12, 32(%r15)\n	ld %f13, 40(%r15)\n	ld %f14, 48(%r15)\n	ld %f15, 56(%r15)\n"
		"	aghi %r15, 64\n"
		"	lmg %r6, %r14, 48(%r15)\n"
		"	br %r14\n" cframeworkAsmEnd("cframeworkTaskSwitch")
		cframeworkAsmBegin("cframeworkTaskBoot")
		"	lgr %r2, %r6\n"
		"	basr %r14, %r7\n"
		"	.long 0\n" cframeworkAsmEnd("cframeworkTaskBoot"));

pointer cframeworkTaskStack(pointer top, void (*entry)(pointer), pointer argument) {
	uintptr frame = cframeworkTaskTop(top, 160); // the stack pointer the boot starts with; the callee saves at 48 to 160
	uintptr* slots = (uintptr*)(frame - 64);     // f8-f15, then the area of the frame above
	for (usize i = 0; i < (64 + 160) / sizeof(uintptr); i++) {
		slots[i] = 0;
	}
	uintptr* saved = (uintptr*)(frame + 48);  // r6 to r14
	saved[0] = (uintptr)argument;				// r6
	saved[1] = (uintptr)entry;					// r7
	saved[8] = (uintptr)cframeworkTaskBoot;		// r14
	return slots;
}

#elif defined(__loongarch64)

// ra, fp, s0-s8; fs0-fs7 with double floats (LP64D); tp and r21 are untouched
__asm__(cframeworkAsmBegin("cframeworkTaskSwitch")
		"	addi.d $sp, $sp, -160\n"
		"	st.d $ra, $sp, 0\n"
		"	st.d $fp, $sp, 8\n"
		"	st.d $s0, $sp, 16\n	st.d $s1, $sp, 24\n	st.d $s2, $sp, 32\n	st.d $s3, $sp, 40\n	st.d $s4, $sp, 48\n"
		"	st.d $s5, $sp, 56\n	st.d $s6, $sp, 64\n	st.d $s7, $sp, 72\n	st.d $s8, $sp, 80\n"
		"	fst.d $fs0, $sp, 88\n	fst.d $fs1, $sp, 96\n	fst.d $fs2, $sp, 104\n	fst.d $fs3, $sp, 112\n"
		"	fst.d $fs4, $sp, 120\n	fst.d $fs5, $sp, 128\n	fst.d $fs6, $sp, 136\n	fst.d $fs7, $sp, 144\n"
		"	st.d $sp, $a0, 0\n"
		"	move $sp, $a1\n"
		"	ld.d $ra, $sp, 0\n"
		"	ld.d $fp, $sp, 8\n"
		"	ld.d $s0, $sp, 16\n	ld.d $s1, $sp, 24\n	ld.d $s2, $sp, 32\n	ld.d $s3, $sp, 40\n	ld.d $s4, $sp, 48\n"
		"	ld.d $s5, $sp, 56\n	ld.d $s6, $sp, 64\n	ld.d $s7, $sp, 72\n	ld.d $s8, $sp, 80\n"
		"	fld.d $fs0, $sp, 88\n	fld.d $fs1, $sp, 96\n	fld.d $fs2, $sp, 104\n	fld.d $fs3, $sp, 112\n"
		"	fld.d $fs4, $sp, 120\n	fld.d $fs5, $sp, 128\n	fld.d $fs6, $sp, 136\n	fld.d $fs7, $sp, 144\n"
		"	addi.d $sp, $sp, 160\n"
		"	jr $ra\n" cframeworkAsmEnd("cframeworkTaskSwitch")
		cframeworkAsmBegin("cframeworkTaskBoot")
		"	move $a0, $s0\n"
		"	jirl $ra, $s1, 0\n"
		"	break 0\n" cframeworkAsmEnd("cframeworkTaskBoot"));

pointer cframeworkTaskStack(pointer top, void (*entry)(pointer), pointer argument) {
	uintptr* slots = (uintptr*)(cframeworkTaskTop(top, 0) - 160);
	for (usize i = 0; i < 20; i++) {
		slots[i] = 0;
	}
	slots[0] = (uintptr)cframeworkTaskBoot; // ra
	slots[2] = (uintptr)argument;           // s0
	slots[3] = (uintptr)entry;              // s1
	return slots;
}

#else
#error "tasks: no stack switch for this CPU yet; switch.c has one per CPU"
#endif

#endif
