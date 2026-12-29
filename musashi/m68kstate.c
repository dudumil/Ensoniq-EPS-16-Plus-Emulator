/* Save states: the 68000's state (registers, flags, interrupt and cycle state) without the
   pointers of the core (cycle tables, callbacks), which belong to the running program. */
#include "m68kcpu.h"
#include <string.h>

unsigned int m68k_state_size(void) { return (unsigned int)sizeof(m68ki_cpu_core); }

void m68k_state_save(const m68k_state *M68, void *dst) { memcpy(dst, &M68->cpu, sizeof(m68ki_cpu_core)); }

void m68k_state_load(m68k_state *M68, const void *src) {
	m68ki_cpu_core keep = M68->cpu;
	memcpy(&M68->cpu, src, sizeof(m68ki_cpu_core));
	M68->cpu.cyc_instruction = keep.cyc_instruction;
	M68->cpu.cyc_exception = keep.cyc_exception;
	M68->cpu.int_ack_callback = keep.int_ack_callback;
	M68->cpu.bkpt_ack_callback = keep.bkpt_ack_callback;
	M68->cpu.reset_instr_callback = keep.reset_instr_callback;
	M68->cpu.cmpild_instr_callback = keep.cmpild_instr_callback;
	M68->cpu.rte_instr_callback = keep.rte_instr_callback;
	M68->cpu.tas_instr_callback = keep.tas_instr_callback;
	M68->cpu.illg_instr_callback = keep.illg_instr_callback;
	M68->cpu.trap_instr_callback = keep.trap_instr_callback;
	M68->cpu.pc_changed_callback = keep.pc_changed_callback;
	M68->cpu.set_fc_callback = keep.set_fc_callback;
	M68->cpu.instr_hook_callback = keep.instr_hook_callback;
}
