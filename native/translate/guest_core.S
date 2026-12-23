// The entries of the guest core (guest_core.h), one branch each, at the start of the image.

	.section .text.entry, "ax"
	b raven_guest_x87
	b raven_guest_string_compare
