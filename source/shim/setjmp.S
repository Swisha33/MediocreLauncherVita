@ setjmp/longjmp with a fixed, small layout.  The game allocates jmp_buf with
@ bionic's size (256 bytes); this needs 108, whatever libc we are linked to.
	.syntax unified
	.arch armv7-a
	.fpu vfpv3-d16
	.arm
	.text

	.global gs_setjmp
	.type gs_setjmp, %function
gs_setjmp:
	stmia	r0!, {r4-r11, sp, lr}
	vstmia	r0, {d8-d15}
	mov	r0, #0
	bx	lr
	.size gs_setjmp, .-gs_setjmp

	.global gs_longjmp
	.type gs_longjmp, %function
gs_longjmp:
	ldmia	r0!, {r4-r11, sp, lr}
	vldmia	r0, {d8-d15}
	movs	r0, r1
	moveq	r0, #1
	bx	lr
	.size gs_longjmp, .-gs_longjmp
