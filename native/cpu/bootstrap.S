.section .text
/* The guest without a C library: it goes straight to the gate. */
.global _start
_start:
	jmp raven_gate

.section .note.GNU-stack,"",@progbits
