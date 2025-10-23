// plic.c - RISC-V PLIC
//
// Copyright (c) 2024-2025 University of Illinois
// SPDX-License-identifier: NCSA
//

#ifdef PLIC_TRACE
#define TRACE
#endif

#ifdef PLIC_DEBUG
#define DEBUG
#endif

#include "conf.h"
#include "plic.h"
#include "misc.h"

#include <stdint.h>

// INTERNAL MACRO DEFINITIONS
//

// CTX(i,0) is hartid /i/ M-mode context
// CTX(i,1) is hartid /i/ S-mode context

#define CTX(i,s) (2*(i)+(s))

// INTERNAL TYPE DEFINITIONS
// 


struct plic_regs {
	union {
		uint32_t priority[PLIC_SRC_CNT]; /**< Interrupt Priorities registers */
		char _reserved_priority[0x1000];
	};

	union {
		uint32_t pending[PLIC_SRC_CNT/32]; /**< Interrupt Pending Bits registers */
		char _reserved_pending[0x1000];
	};

	union {
		uint32_t enable[PLIC_CTX_CNT][32]; /**< Interrupt Enables registers */
		char _reserved_enable[0x200000-0x2000];
	};

	struct {
		union {
			struct {
				uint32_t threshold;	/**< Priority Thresholds registers */
				uint32_t claim;	/**< Interrupt Claim/Completion registers */
			};
			
			char _reserved_ctxctl[0x1000];
		};
	} ctx[PLIC_CTX_CNT];
};

#define PLIC (*(volatile struct plic_regs*)PLIC_MMIO_BASE)

// INTERNAL FUNCTION DECLARATIONS
//

static void plic_set_source_priority (
	uint_fast32_t srcno, uint_fast32_t level);

static int plic_source_pending(uint_fast32_t srcno);

static void plic_enable_source_for_context (
	uint_fast32_t ctxno, uint_fast32_t srcno);

static void plic_disable_source_for_context (
	uint_fast32_t ctxno, uint_fast32_t srcno);

static void plic_set_context_threshold (
	uint_fast32_t ctxno, uint_fast32_t level);

static uint_fast32_t plic_claim_context_interrupt (
	uint_fast32_t ctxno);

static void plic_complete_context_interrupt (
	uint_fast32_t ctxno, uint_fast32_t srcno);


static void plic_enable_all_sources_for_context(uint_fast32_t ctxno);

static void plic_disable_all_sources_for_context(uint_fast32_t ctxno);

// We currently only support single-hart operation, sending interrupts to S mode
// on hart 0 (context 0). The low-level PLIC functions already understand
// contexts, so we only need to modify the high-level functions (plit_init,
// plic_claim_request, plic_finish_request)to add support for multiple harts.

// EXPORTED FUNCTION DEFINITIONS
// 

void plic_init(void) {
	int i;

	// Disable all sources by setting priority to 0

	for (i = 0; i < PLIC_SRC_CNT; i++)
		plic_set_source_priority(i, 0);
	
	// Route all sources to S mode on hart 0 only

	for (int i = 0; i < PLIC_CTX_CNT; i++)
		plic_disable_all_sources_for_context(i);
	
	plic_enable_all_sources_for_context(CTX(0,1));
}

extern void plic_enable_source(int srcno, int prio) {
	trace("%s(srcno=%d,prio=%d)", __func__, srcno, prio);
	assert (0 < srcno && srcno <= PLIC_SRC_CNT);
	assert (prio > 0);

	plic_set_source_priority(srcno, prio);
}

extern void plic_disable_source(int irqno) {
	if (0 < irqno)
		plic_set_source_priority(irqno, 0);
	else
		debug("plic_disable_irq called with irqno = %d", irqno);
}

extern int plic_claim_interrupt(void) {
	trace("%s()", __func__);
	return plic_claim_context_interrupt(CTX(0,1));
}

extern void plic_finish_interrupt(int irqno) {
	trace("%s(irqno=%d)", __func__, irqno);
	plic_complete_context_interrupt(CTX(0,1), irqno);
}

// INTERNAL FUNCTION DEFINITIONS
//

/*
static inline void plic_set_source_priority(uint_fast32_t srcno, uint_fast32_t level)
Inputs: uint_fast32_t srcno - source number
		uint_fast32_t level - priority level
Outpust: no return
Description: changes the priority array to set priority level of a interrupt source
Side Effects: priority array changed
*/
static inline void plic_set_source_priority(uint_fast32_t srcno, uint_fast32_t level) {
	// FIXME your code goes here
	//set priority of the given srcno to level
	PLIC.priority[srcno] = level;
}

/*
static inline int plic_source_pending(uint_fast32_t srcno)
Inputs: uint_fast32_t srcno
Outpust: return 1 for pending interrupt, 0 otherwise
Description: check the given interrupt source is pending by calculating index
Side Effects: no
*/
static inline int plic_source_pending(uint_fast32_t srcno) {
	// FIXME your code goes here
	//calculate index from srcno
	uint_fast32_t word_index = srcno / 32;//calculate which reg
	uint_fast32_t bit_index = srcno % 32;//find which bit in that reg
	//return the pending signal of given srcno
	return (PLIC.pending[word_index] >> bit_index) & 1U;
}

/*
static inline void plic_enable_source_for_context(uint_fast32_t ctxno, uint_fast32_t srcno)
Inputs: uint_fast32_t ctxno - context number
		uint_fast32_t srcno
Outpust: no return
Description: enable the interrupt source of given source number for given context
Side Effects: change enable array
*/
static inline void plic_enable_source_for_context(uint_fast32_t ctxno, uint_fast32_t srcno) {
	// FIXME your code goes here
	//calculate index from srcno
	uint_fast32_t word_index = srcno / 32;//calculate which reg
	uint_fast32_t bit_index = srcno % 32;//calculate which bit in that reg
	//enable interrupt for given source to given context
	PLIC.enable[ctxno][word_index] |= (1U << bit_index);
}

/*
static inline void plic_disable_source_for_context(uint_fast32_t ctxno, uint_fast32_t srcid)
Inputs: uint_fast32_t ctxno
		uint_fast32_t srcid - source id
Outpust: no return
Description: diables interrupt source of given id for given contest
Side Effects: change enable array
*/
static inline void plic_disable_source_for_context(uint_fast32_t ctxno, uint_fast32_t srcid) {
	// FIXME your code goes here
	//calculate index from srcid
	uint_fast32_t word_index = srcid / 32;//calculate which reg
	uint_fast32_t bit_index = srcid % 32;//calculate which bit in that reg
	//disable interrupt for given source to given context
	PLIC.enable[ctxno][word_index] &= ~(1U << bit_index);
}

/*
static inline void plic_set_context_threshold(uint_fast32_t ctxno, uint_fast32_t level)
Inputs: uint_fast32_t ctxno
		uint_fast32_t level - priority level
Outpust: no return
Description: set given context's threshold to level
Side Effects: change threshold level of given context
*/
static inline void plic_set_context_threshold(uint_fast32_t ctxno, uint_fast32_t level) {
	// FIXME your code goes here
	//set given context's threshole to level
	PLIC.ctx[ctxno].threshold = level;
}

/*
static inline uint_fast32_t plic_claim_context_interrupt(uint_fast32_t ctxno)
Inputs: uint_fast32_t ctxno
Outpust: return source number of intterrupt claimed
Description: return the highest priority intterrupt id of the given context
Side Effects: no
*/
static inline uint_fast32_t plic_claim_context_interrupt(uint_fast32_t ctxno) {
	// FIXME your code goes here
	//return claim value of given context
	return PLIC.ctx[ctxno].claim;
}

/*
static inline void plic_complete_context_interrupt(uint_fast32_t ctxno, uint_fast32_t srcno)
Inputs: uint_fast32_t ctxno
		uint_fast32_t srcno
Outpust: no return
Description: write the srcno back to claim to finish the intterrupt
Side Effects: write srcno to claim will let the PLIC finish the intterrupt
*/
static inline void plic_complete_context_interrupt(uint_fast32_t ctxno, uint_fast32_t srcno) {
	// FIXME your code goes here
	//set claim value to the srcno that finish interrupt process
	PLIC.ctx[ctxno].claim = srcno;
}

/*
static void plic_enable_all_sources_for_context(uint_fast32_t ctxno)
Inputs: uint_fast32_t ctxno
Outpust: no return
Description: enable every interrupt source for the context
Side Effects: enable array changed to all 1
*/
static void plic_enable_all_sources_for_context(uint_fast32_t ctxno) {
	// FIXME your code goes here
	//for every reg
	for(int i = 0; i < 32; i++){
		//turn one every source for given context
		PLIC.enable[ctxno][i] = -1;//-1 is 1 for every bit
	}
}

/*
static void plic_disable_all_sources_for_context(uint_fast32_t ctxno)
Inputs: uint_fast32_t ctxno
Outpust: no return
Description: disable very interrupt source for the context
Side Effects: enable array changed to all 0
*/
static void plic_disable_all_sources_for_context(uint_fast32_t ctxno) {
	// FIXME your code goes here
	//for every reg
	for(int i = 0; i < 32; i++){
		//turn of every source for given context
		PLIC.enable[ctxno][i] = 0;
	}
}
