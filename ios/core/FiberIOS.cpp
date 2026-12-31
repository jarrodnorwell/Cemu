// Replaces src/util/Fiber/FiberUnix.cpp

#include "util/Fiber/Fiber.h"
#include <atomic>
#include <cstdint>
#include <cstdlib>

// makecontext/swapcontext are only functional on macOS. On iOS they exist as stubs which always fail with ENOTSUP
// so fibers are switched manually here. Only the registers that are callee-saved under AAPCS64 need to be preserved

#ifdef __APPLE__
#define CEMU_ASM_SYM(_name) "_" #_name
#else
#define CEMU_ASM_SYM(_name) #_name // to test this file on ARM64 Linux
#endif

extern "C" void cemuFiberSwitch(void** currentSP, void* targetSP);
extern "C" void cemuFiberEntry();

__asm__(
	".text\n"
	".p2align 2\n"
	".globl " CEMU_ASM_SYM(cemuFiberSwitch) "\n"
	CEMU_ASM_SYM(cemuFiberSwitch) ":\n"
	"sub sp, sp, #160\n"
	"stp x19, x20, [sp, #0]\n"
	"stp x21, x22, [sp, #16]\n"
	"stp x23, x24, [sp, #32]\n"
	"stp x25, x26, [sp, #48]\n"
	"stp x27, x28, [sp, #64]\n"
	"stp x29, x30, [sp, #80]\n"
	"stp d8, d9, [sp, #96]\n"
	"stp d10, d11, [sp, #112]\n"
	"stp d12, d13, [sp, #128]\n"
	"stp d14, d15, [sp, #144]\n"
	"mov x9, sp\n"
	"str x9, [x0]\n"
	"mov sp, x1\n"
	"ldp x19, x20, [sp, #0]\n"
	"ldp x21, x22, [sp, #16]\n"
	"ldp x23, x24, [sp, #32]\n"
	"ldp x25, x26, [sp, #48]\n"
	"ldp x27, x28, [sp, #64]\n"
	"ldp x29, x30, [sp, #80]\n"
	"ldp d8, d9, [sp, #96]\n"
	"ldp d10, d11, [sp, #112]\n"
	"ldp d12, d13, [sp, #128]\n"
	"ldp d14, d15, [sp, #144]\n"
	"add sp, sp, #160\n"
	"ret\n"
	// first switch to a new fiber returns to here, with x19 = entry point, x20 and x21 = arguments
	".p2align 2\n"
	".globl " CEMU_ASM_SYM(cemuFiberEntry) "\n"
	CEMU_ASM_SYM(cemuFiberEntry) ":\n"
	"mov x0, x20\n"
	"mov x1, x21\n"
	"blr x19\n"
	"brk #1\n" // fiber entry points never return
);

// m_implData holds the saved stack pointer
thread_local Fiber* sCurrentFiber{};

Fiber::Fiber(void(*FiberEntryPoint)(void* userParam), void* userParam, void* privateData) : m_privateData(privateData)
{
	constexpr size_t stackSize = 2 * 1024 * 1024;
	constexpr size_t frameSize = 160;
	m_stackPtr = malloc(stackSize);
	uintptr_t sp = ((uintptr_t)m_stackPtr + stackSize) & ~(uintptr_t)15;
	sp -= frameSize;
	uint64_t* frame = (uint64_t*)sp;
	for (size_t i = 0; i < frameSize / sizeof(uint64_t); i++)
		frame[i] = 0;
	frame[0] = (uint64_t)(uintptr_t)FiberEntryPoint; // x19
	// Cemu's entry points on ARM Macs expect the pointer in two halves, because makecontext can only pass 32bit arguments
	frame[1] = (uint64_t)(uintptr_t)userParam >> 32; // x20
	frame[2] = (uint32_t)(uintptr_t)userParam; // x21
	frame[11] = (uint64_t)(uintptr_t)&cemuFiberEntry; // x30
	m_implData = (void*)sp;
}

Fiber::Fiber(void* privateData) : m_privateData(privateData)
{
	// the stack pointer is filled in when switching away from this fiber
	m_implData = nullptr;
	m_stackPtr = nullptr;
}

Fiber::~Fiber()
{
	if (m_stackPtr)
		free(m_stackPtr);
}

Fiber* Fiber::PrepareCurrentThread(void* privateData)
{
	cemu_assert_debug(sCurrentFiber == nullptr);
	sCurrentFiber = new Fiber(privateData);
	return sCurrentFiber;
}

// not inlined because a fiber can resume on another thread and callers must not cache the address of the thread_local
__attribute__((noinline)) void Fiber::Switch(Fiber& targetFiber)
{
	Fiber* leavingFiber = sCurrentFiber;
	if (leavingFiber == &targetFiber)
		return;
	sCurrentFiber = &targetFiber;
	std::atomic_thread_fence(std::memory_order_seq_cst);
	cemuFiberSwitch(&leavingFiber->m_implData, targetFiber.m_implData);
	std::atomic_thread_fence(std::memory_order_seq_cst);
}

__attribute__((noinline)) void* Fiber::GetFiberPrivateData()
{
	return sCurrentFiber->m_privateData;
}
