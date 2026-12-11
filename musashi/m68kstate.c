/* Save states: the 68000's state (registers, flags, interrupt and cycle state) without the
   pointers of the core (cycle tables, callbacks), which belong to the running program. */
#include "m68kcpu.h"
#include <string.h>

unsigned int m68k_state_size(void) { return (unsigned int)sizeof(m68ki_cpu_core); }

void m68k_state_save(void *dst) { memcpy(dst, &m68ki_cpu, sizeof(m68ki_cpu_core)); }

void m68k_state_load(const void *src) {
	m68ki_cpu_core keep = m68ki_cpu;
	memcpy(&m68ki_cpu, src, sizeof(m68ki_cpu_core));
	m68ki_cpu.cyc_instruction = keep.cyc_instruction;
	m68ki_cpu.cyc_exception = keep.cyc_exception;
	m68ki_cpu.int_ack_callback = keep.int_ack_callback;
	m68ki_cpu.bkpt_ack_callback = keep.bkpt_ack_callback;
	m68ki_cpu.reset_instr_callback = keep.reset_instr_callback;
	m68ki_cpu.cmpild_instr_callback = keep.cmpild_instr_callback;
	m68ki_cpu.rte_instr_callback = keep.rte_instr_callback;
	m68ki_cpu.tas_instr_callback = keep.tas_instr_callback;
	m68ki_cpu.illg_instr_callback = keep.illg_instr_callback;
	m68ki_cpu.trap_instr_callback = keep.trap_instr_callback;
	m68ki_cpu.pc_changed_callback = keep.pc_changed_callback;
	m68ki_cpu.set_fc_callback = keep.set_fc_callback;
	m68ki_cpu.instr_hook_callback = keep.instr_hook_callback;
}
