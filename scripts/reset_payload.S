// Tiny one-shot test payload: reset the SoC via PSCI so a RAM boot returns to recovery.
// Carries a minimal arm64 Linux Image header (branch over the header, magic at 56).
.section .text
.global _start
_start:
	b 1f
	.word 0
	.quad 0
	.quad 0
	.quad 0
	.quad 0
	.quad 0
	.quad 0
	.word 0x644d5241
	.word 0
1:
	// PSCI 0.2 SYSTEM_RESET (SMC64, then SMC32)
	movz x0, #0x0009
	movk x0, #0xc400, lsl #16
	smc #0
	movz x0, #0x0009
	movk x0, #0x8400, lsl #16
	smc #0
	// HVC fallback
	movz x0, #0x0009
	movk x0, #0x8400, lsl #16
	hvc #0
2:
	wfe
	b 2b
