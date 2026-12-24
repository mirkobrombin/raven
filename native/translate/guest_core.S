// The entries of the guest core (guest_core.h), one branch each, at the start of the image.

	.section .text.entry, "ax"
	b raven_guest_x87
	b raven_guest_string_compare
	// x0 is the CpuState: CpuState::core_return, whose offset cpu_state.h checks.
	str x30, [x0, #944]
	b raven_guest_x87
