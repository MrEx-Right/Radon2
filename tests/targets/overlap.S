/* A function symbol ("inner") that starts inside main's movabs immediate.
 * A trap planted there would change %rax: exit 9 instead of 0. */
	.text
	.globl	main
	.type	main, @function
main:
	movabsq	$0x0807060504030201, %rax
inner = main + 2
	.globl	inner
	.type	inner, @function
	.size	inner, 8
	movabsq	$0x0807060504030201, %rcx
	cmpq	%rcx, %rax
	jne	1f
	xorl	%eax, %eax
	ret
1:	movl	$9, %eax
	ret
	.size	main, .-main
	.section .note.GNU-stack,"",@progbits
