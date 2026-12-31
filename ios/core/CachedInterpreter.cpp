#include "Cafe/HW/Espresso/Interpreter/PPCInterpreterInternal.h"
#include "Cafe/HW/Espresso/Interpreter/PPCInterpreterHelper.h"
#include "CachedInterpreter.h"
#include "Cafe/HW/Espresso/Recompiler/PPCRecompiler.h"
#include "Cafe/HW/Latte/Core/LatteBufferCache.h"
#include "Cafe/OS/libs/coreinit/coreinit_CodeGen.h"
#include "util/MemMapper/MemMapper.h"
#include "util/helpers/fspinlock.h"

/*
	How it works:

	There is one 8 byte slot for every PPC instruction in the code area:
		bits 0-31	operands. This is the unmodified opcode
		bits 32-63	address of the handler, relative to Op_Decode
	A zeroed slot therefore points to Op_Decode, which decodes the instruction, fills in the slot and executes it.
	Slots are read and written with single 64bit accesses, so cores can execute and decode the same code at the same time without locks.

	Handlers end with a guaranteed tail call to the handler of the next instruction. This means there is no central loop or switch, each handler
	has its own indirect jump (which the CPU can predict well) and the interpreter state stays in registers.

	The position in the table is the instruction pointer, hCPU->instructionPointer is only updated when leaving to code that can see it.
	Cycles are not counted per instruction either. "end" is the slot at which the timeslice would run out if there were no more branches.
	Taken branches shift it by the branch distance and compare it once. This counts every instruction, but a timeslice can overshoot until the next taken branch.
*/

#define CEMU_MUSTTAIL [[clang::musttail]]
#define NOINLINE __attribute__((noinline))

namespace PPCCachedItp
{

// the implementations of less performance sensitive instructions are shared with the regular interpreter
// but here the instruction pointer is implicit and memory accesses are inlined
#define PPCInterpreter_nextInstruction(__hCPU) ((void)0)
#define fcmpu_espresso cached_fcmpu_espresso
#define ppc_update_cr0 cached_update_cr0

FORCE_INLINE void WriteCRField(PPCInterpreter_t* hCPU, uint32 crField, uint32 v)
{
	// cr is an array with one byte per bit. Write the four bytes of a field at once
	memcpy(hCPU->cr + crField * 4, &v, sizeof(uint32));
}

template<typename T>
FORCE_INLINE uint32 GetCompareResult(PPCInterpreter_t* hCPU, T a, T b)
{
	const uint32 r = a < b ? (1u << (CR_BIT_LT * 8)) : (a > b ? (1u << (CR_BIT_GT * 8)) : (1u << (CR_BIT_EQ * 8)));
	return r | ((uint32)hCPU->xer_so << (CR_BIT_SO * 8));
}

FORCE_INLINE void cached_update_cr0(PPCInterpreter_t* hCPU, uint32 r)
{
	WriteCRField(hCPU, 0, GetCompareResult<sint32>(hCPU, (sint32)r, 0));
}

#include "Cafe/HW/Espresso/Interpreter/PPCInterpreterFPU.cpp"
#include "Cafe/HW/Espresso/Interpreter/PPCInterpreterPS.cpp"

struct MemoryAccess
{
	static const bool allowSupervisorMode = false;
	static const bool allowDSI = false;

	template<typename T> FORCE_INLINE static T Read(uint32 address)
	{
		T v;
		memcpy(&v, memory_base + address, sizeof(T));
		return v;
	}

	template<typename T> FORCE_INLINE static void Write(uint32 address, T v)
	{
		memcpy(memory_base + address, &v, sizeof(T));
	}

	static void ppcMem_writeDataDouble(PPCInterpreter_t* hCPU, uint32 address, double v) { Write<uint64>(address, _swapEndianU64(std::bit_cast<uint64>(v))); }
	static void ppcMem_writeDataU32(PPCInterpreter_t* hCPU, uint32 address, uint32 v) { Write<uint32>(address, _swapEndianU32(v)); }
	static void ppcMem_writeDataU16(PPCInterpreter_t* hCPU, uint32 address, uint16 v) { Write<uint16>(address, _swapEndianU16(v)); }
	static void ppcMem_writeDataU8(PPCInterpreter_t* hCPU, uint32 address, uint8 v) { Write<uint8>(address, v); }
	static void ppcMem_writeDataFloatEx(PPCInterpreter_t* hCPU, uint32 address, uint64 v) { Write<uint32>(address, _swapEndianU32(ConvertToSingleNoFTZ(v))); }
	static double ppcMem_readDataDouble(PPCInterpreter_t* hCPU, uint32 address) { return std::bit_cast<double>(_swapEndianU64(Read<uint64>(address))); }
	static uint32 ppcMem_readDataU32(PPCInterpreter_t* hCPU, uint32 address) { return _swapEndianU32(Read<uint32>(address)); }
	static uint16 ppcMem_readDataU16(PPCInterpreter_t* hCPU, uint32 address) { return _swapEndianU16(Read<uint16>(address)); }
	static uint8 ppcMem_readDataU8(PPCInterpreter_t* hCPU, uint32 address) { return Read<uint8>(address); }
	static uint64 ppcMem_readDataFloatEx(PPCInterpreter_t* hCPU, uint32 address) { return ConvertToDoubleNoFTZ(_swapEndianU32(Read<uint32>(address))); }
};

template<typename ppcItpCtrl>
class SharedInstructions
{
public:
	#include "Cafe/HW/Espresso/Interpreter/PPCInterpreterLoadStore.hpp"
	#include "Cafe/HW/Espresso/Interpreter/PPCInterpreterALU.hpp"
};
using Shared = SharedInstructions<MemoryAccess>;

#undef PPCInterpreter_nextInstruction
#undef fcmpu_espresso
#undef ppc_update_cr0

// slot table

using Slot = std::atomic<uint64>;
static_assert(sizeof(Slot) == 8 && Slot::is_always_lock_free);

static constexpr uint32 CODE_AREA_END = 0x10000000; // the same limit as for the recompiler. Code above it is not cached
static constexpr size_t TABLE_SIZE = (size_t)CODE_AREA_END / 4 * sizeof(Slot);
static constexpr uint32 DECODE_PAGE_SIZE = 0x1000;
static constexpr uint32 MAX_FUSED_INSTRUCTIONS = 2;

static void* s_reservation{};
static Slot* s_table{}; // aligned to its own size, which allows to calculate PPC addresses from slot pointers without knowing the base
static FSpinlock s_decodeLock; // protects modifications of the table
static std::vector<uint8> s_pageHasCode; // for each page of PPC code, whether anything in it was decoded

#define HANDLER_PARAMS PPCInterpreter_t* hCPU, Slot* ip, uint64 op, uint8* mem, uint64 end, uint8* base
#define HANDLER_ARGS hCPU, ip, op, mem, end, base
using Handler = void(*)(HANDLER_PARAMS);

#define DISPATCH_CURRENT() \
	do { \
		CEMU_MUSTTAIL return ((Handler)(base + ((sint64)op >> 32)))(HANDLER_ARGS); \
	} while (false)

#define NEXT() \
	do { \
		ip++; \
		op = ip->load(std::memory_order_relaxed); \
		DISPATCH_CURRENT(); \
	} while (false)

// __target is the slot to continue at
#define JUMP(__target) \
	do { \
		const sint64 remaining = (sint64)(end - (uint64)(ip + 1)); \
		ip = (__target); \
		if (remaining <= 0) [[unlikely]] \
			return LeaveInterpreter(hCPU, ip, remaining); \
		end = (uint64)ip + (uint64)remaining; \
		op = ip->load(std::memory_order_relaxed); \
		DISPATCH_CURRENT(); \
	} while (false)

#define JUMP_ADDRESS(__address) \
	do { \
		const uint32 jumpAddress = (__address); \
		if (jumpAddress >= CODE_AREA_END) [[unlikely]] \
			return LeaveToAddress(hCPU, jumpAddress, (sint64)(end - (uint64)(ip + 1))); \
		JUMP(GetSlot(ip, jumpAddress)); \
	} while (false)

FORCE_INLINE uint32 GetAddress(const Slot* ip)
{
	return (uint32)((uint64)ip & (TABLE_SIZE - 1)) / (sizeof(Slot) / 4);
}

FORCE_INLINE Slot* GetSlot(const Slot* ip, uint32 address)
{
	return (Slot*)(((uint64)ip & ~(uint64)(TABLE_SIZE - 1)) + (uint64)address * (sizeof(Slot) / 4));
}

NOINLINE void LeaveToAddress(PPCInterpreter_t* hCPU, uint32 address, sint64 remaining)
{
	hCPU->instructionPointer = address;
	hCPU->remainingCycles = (sint32)(remaining / (sint64)sizeof(Slot));
}

NOINLINE void LeaveInterpreter(PPCInterpreter_t* hCPU, Slot* ip, sint64 remaining)
{
	LeaveToAddress(hCPU, GetAddress(ip), remaining);
}

// operands

#define OP_D ((uint32)(op >> 21) & 0x1F)
#define OP_A ((uint32)(op >> 16) & 0x1F)
#define OP_B ((uint32)(op >> 11) & 0x1F)
#define OP_CRF ((uint32)(op >> 23) & 0x7)
#define OP_SIMM ((uint32)(sint32)(sint16)op)
#define OP_UIMM ((uint32)(uint16)op)

// call the implementation of the regular interpreter. TMask selects opcode bits whose value is known when decoding, which lets the compiler drop checks for them
template<void(*TFunc)(PPCInterpreter_t*, uint32), uint32 TMask = 0, uint32 TValue = 0>
void Op_Shared(HANDLER_PARAMS)
{
	TFunc(hCPU, ((uint32)op & ~TMask) | TValue);
	NEXT();
}

// for everything that is rare or can access the instruction pointer and cycle counter: HLE calls, system instructions, debugger traps, unknown opcodes
void Op_Slow(HANDLER_PARAMS)
{
	hCPU->instructionPointer = GetAddress(ip);
	hCPU->remainingCycles = (sint32)((sint64)(end - (uint64)(ip + 1)) / (sint64)sizeof(Slot));
	if (((uint32)op >> 26) == 1)
		PPCInterpreter_virtualHLE(hCPU, (uint32)op);
	else
		PPCInterpreterSlim_executeInstruction(hCPU);
	const uint32 address = hCPU->instructionPointer;
	if (hCPU->remainingCycles <= 0 || address >= CODE_AREA_END)
		return;
	ip = GetSlot(ip, address);
	end = (uint64)ip + (uint64)hCPU->remainingCycles * sizeof(Slot);
	op = ip->load(std::memory_order_relaxed);
	DISPATCH_CURRENT();
}

uint64 DecodeAt(Slot* ip);

void Op_Decode(HANDLER_PARAMS)
{
	op = DecodeAt(ip);
	DISPATCH_CURRENT();
}

void Op_Nop(HANDLER_PARAMS)
{
	NEXT();
}

// integer

void Op_LI(HANDLER_PARAMS)
{
	hCPU->gpr[OP_D] = OP_SIMM;
	NEXT();
}

void Op_LIS(HANDLER_PARAMS)
{
	hCPU->gpr[OP_D] = (uint32)op << 16;
	NEXT();
}

void Op_ADDI(HANDLER_PARAMS)
{
	hCPU->gpr[OP_D] = hCPU->gpr[OP_A] + OP_SIMM;
	NEXT();
}

void Op_ADDIS(HANDLER_PARAMS)
{
	hCPU->gpr[OP_D] = hCPU->gpr[OP_A] + ((uint32)op << 16);
	NEXT();
}

void Op_MR(HANDLER_PARAMS)
{
	hCPU->gpr[OP_A] = hCPU->gpr[OP_D];
	NEXT();
}

// rlwinm without wraparound of the mask (MB <= ME)
template<bool TRc>
void Op_RLWINM_Linear(HANDLER_PARAMS)
{
	const uint32 mb = (uint32)(op >> 6) & 0x1F;
	const uint32 me = (uint32)(op >> 1) & 0x1F;
	const uint32 r = OP_B;
	const uint32 v = ((hCPU->gpr[OP_D] << r) | (hCPU->gpr[OP_D] >> (-r & 31))) & (0xFFFFFFFFu >> mb) & (0xFFFFFFFFu << (31 - me));
	hCPU->gpr[OP_A] = v;
	if constexpr (TRc)
		cached_update_cr0(hCPU, v);
	NEXT();
}

// slwi
void Op_RLWINM_ShiftLeft(HANDLER_PARAMS)
{
	hCPU->gpr[OP_A] = hCPU->gpr[OP_D] << OP_B;
	NEXT();
}

// srwi, MB is the shift
template<bool TRc>
void Op_RLWINM_ShiftRight(HANDLER_PARAMS)
{
	const uint32 v = hCPU->gpr[OP_D] >> ((uint32)(op >> 6) & 0x1F);
	hCPU->gpr[OP_A] = v;
	if constexpr (TRc)
		cached_update_cr0(hCPU, v);
	NEXT();
}

// clrlwi
template<bool TRc>
void Op_RLWINM_ClearLeft(HANDLER_PARAMS)
{
	const uint32 v = hCPU->gpr[OP_D] & (0xFFFFFFFFu >> ((uint32)(op >> 6) & 0x1F));
	hCPU->gpr[OP_A] = v;
	if constexpr (TRc)
		cached_update_cr0(hCPU, v);
	NEXT();
}

void Op_SRAWI(HANDLER_PARAMS)
{
	const uint32 v = hCPU->gpr[OP_D];
	const uint32 r = (uint32)((sint32)v >> OP_B);
	hCPU->xer_ca = (v >> 31) & ((v & ~(0xFFFFFFFFu << OP_B)) != 0 ? 1 : 0);
	hCPU->gpr[OP_A] = r;
	if (op & PPC_OPC_RC)
		cached_update_cr0(hCPU, r);
	NEXT();
}

void Op_CNTLZW(HANDLER_PARAMS)
{
	const uint32 r = (uint32)std::countl_zero(hCPU->gpr[OP_D]);
	hCPU->gpr[OP_A] = r;
	if (op & PPC_OPC_RC)
		cached_update_cr0(hCPU, r);
	NEXT();
}

template<bool TUnsigned, bool TImmediate>
FORCE_INLINE uint32 Compare(PPCInterpreter_t* hCPU, uint64 op)
{
	const uint32 a = hCPU->gpr[OP_A];
	const uint32 b = TImmediate ? (TUnsigned ? OP_UIMM : OP_SIMM) : hCPU->gpr[OP_B];
	if constexpr (TUnsigned)
		return GetCompareResult<uint32>(hCPU, a, b);
	else
		return GetCompareResult<sint32>(hCPU, (sint32)a, (sint32)b);
}

template<bool TUnsigned, bool TImmediate>
void Op_Compare(HANDLER_PARAMS)
{
	WriteCRField(hCPU, OP_CRF, Compare<TUnsigned, TImmediate>(hCPU, op));
	NEXT();
}

// compare followed by a conditional branch which uses the result. The slot of the branch remains valid by itself in case it is a jump target
template<bool TUnsigned, bool TImmediate, uint32 TCRBit, bool TBranchIfSet>
void Op_CompareAndBranch(HANDLER_PARAMS)
{
	const uint64 branchOp = ip[1].load(std::memory_order_relaxed);
	if ((uint32)branchOp == 0) [[unlikely]]
	{
		// other core is currently decoding this and we got to see the first slot before the second
		CEMU_MUSTTAIL return Op_Compare<TUnsigned, TImmediate>(HANDLER_ARGS);
	}
	const uint32 r = Compare<TUnsigned, TImmediate>(hCPU, op);
	WriteCRField(hCPU, OP_CRF, r);
	ip++;
	if (((r >> (TCRBit * 8)) & 1) == (TBranchIfSet ? 1 : 0))
	{
		op = branchOp;
		JUMP(ip + ((sint32)(sint16)(op & 0xFFFC) >> 2));
	}
	NEXT();
}

// same result as the shared implementation, but numbers are handled without checking for NaN bit patterns first
void Op_FCMPU(HANDLER_PARAMS)
{
	const double a = hCPU->fpr[OP_A].fp0;
	const double b = hCPU->fpr[OP_B].fp0;
	uint32 fpcc, r;
	if (a < b)
	{
		fpcc = 8;
		r = 1u << (CR_BIT_LT * 8);
	}
	else if (a > b)
	{
		fpcc = 4;
		r = 1u << (CR_BIT_GT * 8);
	}
	else if (a == b)
	{
		fpcc = 2;
		r = 1u << (CR_BIT_EQ * 8);
	}
	else
	{
		CEMU_MUSTTAIL return Op_Shared<PPCCachedItp::PPCInterpreter_FCMPU>(HANDLER_ARGS);
	}
	WriteCRField(hCPU, OP_CRF, r);
	hCPU->fpscr = (hCPU->fpscr & 0xffff0fff) | (fpcc << 12);
	NEXT();
}

// CR

void Op_MFCR(HANDLER_PARAMS)
{
	uint32 cr = 0;
	for (uint32 i = 0; i < 4; i++)
	{
		// gather the lowest bit of eight bytes, the first one ends up in the MSB
		uint64 v;
		memcpy(&v, hCPU->cr + i * 8, sizeof(v));
		cr = (cr << 8) | (uint32)((v * 0x8040201008040201ULL) >> 56);
	}
	hCPU->gpr[OP_D] = cr;
	NEXT();
}

void Op_MTCRF(HANDLER_PARAMS)
{
	const uint32 v = hCPU->gpr[OP_D];
	for (uint32 crField = 0; crField < 8; crField++)
	{
		if ((op >> (12 + 7 - crField)) & 1)
		{
			const uint32 n = v >> (28 - crField * 4);
			WriteCRField(hCPU, crField, ((n >> 3) & 1) | ((n & 4) << 6) | ((n & 2) << 15) | ((n & 1) << 24));
		}
	}
	NEXT();
}

void Op_MCRF(HANDLER_PARAMS)
{
	uint32 v;
	memcpy(&v, hCPU->cr + (OP_A >> 2) * 4, sizeof(v));
	WriteCRField(hCPU, OP_CRF, v);
	NEXT();
}

// SPR

void Op_MFLR(HANDLER_PARAMS)
{
	hCPU->gpr[OP_D] = hCPU->spr.LR;
	NEXT();
}

void Op_MTLR(HANDLER_PARAMS)
{
	hCPU->spr.LR = hCPU->gpr[OP_D];
	NEXT();
}

void Op_MFCTR(HANDLER_PARAMS)
{
	hCPU->gpr[OP_D] = hCPU->spr.CTR;
	NEXT();
}

void Op_MTCTR(HANDLER_PARAMS)
{
	hCPU->spr.CTR = hCPU->gpr[OP_D];
	NEXT();
}

// cache

void Op_DCFlush(HANDLER_PARAMS)
{
	LatteBufferCache_notifyDCFlush((OP_A ? hCPU->gpr[OP_A] : 0) + hCPU->gpr[OP_B], 32);
	NEXT();
}

// branches

FORCE_INLINE sint64 GetDisplacementI(uint64 op)
{
	return (sint64)((sint32)((uint32)op << 6) >> 8); // in instructions
}

void Op_B(HANDLER_PARAMS)
{
	JUMP(ip + GetDisplacementI(op));
}

void Op_BL(HANDLER_PARAMS)
{
	hCPU->spr.LR = GetAddress(ip) + 4;
	JUMP(ip + GetDisplacementI(op));
}

void Op_BLR(HANDLER_PARAMS)
{
	JUMP_ADDRESS(hCPU->spr.LR & 0xFFFFFFFC);
}

// bctr, bctrl
template<bool TLink>
void Op_BCTR(HANDLER_PARAMS)
{
	const uint32 address = hCPU->spr.CTR & 0xFFFFFFFC;
	if constexpr (TLink)
		hCPU->spr.LR = GetAddress(ip) + 4;
	JUMP_ADDRESS(address);
}

// branch on a CR bit, without CTR
template<bool TBranchIfSet>
void Op_BC_CR(HANDLER_PARAMS)
{
	if (hCPU->cr[OP_A] == (TBranchIfSet ? 1 : 0))
		JUMP(ip + ((sint32)(sint16)(op & 0xFFFC) >> 2));
	NEXT();
}

void Op_BDNZ(HANDLER_PARAMS)
{
	if (--hCPU->spr.CTR != 0)
		JUMP(ip + ((sint32)(sint16)(op & 0xFFFC) >> 2));
	NEXT();
}

FORCE_INLINE bool CheckBranchCondition(PPCInterpreter_t* hCPU, uint64 op)
{
	const uint32 BO = OP_D;
	if (!(BO & 4))
		hCPU->spr.CTR--;
	return ((BO & 4) || ((hCPU->spr.CTR != 0) != ((BO & 2) != 0))) &&
		((BO & 16) || ((hCPU->cr[OP_A] != 0) == ((BO & 8) != 0)));
}

void Op_BC_Generic(HANDLER_PARAMS)
{
	if (CheckBranchCondition(hCPU, op))
	{
		if (op & PPC_OPC_LK)
			hCPU->spr.LR = GetAddress(ip) + 4;
		JUMP(ip + ((sint32)(sint16)(op & 0xFFFC) >> 2));
	}
	NEXT();
}

void Op_BCLR_Generic(HANDLER_PARAMS)
{
	if (CheckBranchCondition(hCPU, op))
	{
		const uint32 address = hCPU->spr.LR & 0xFFFFFFFC;
		if (op & PPC_OPC_LK)
			hCPU->spr.LR = GetAddress(ip) + 4;
		JUMP_ADDRESS(address);
	}
	NEXT();
}

void Op_BCCTR_Generic(HANDLER_PARAMS)
{
	const uint32 BO = OP_D;
	if ((BO & 16) || ((hCPU->cr[OP_A] != 0) == ((BO & 8) != 0)))
	{
		if (op & PPC_OPC_LK)
			hCPU->spr.LR = GetAddress(ip) + 4;
		JUMP_ADDRESS(hCPU->spr.CTR & 0xFFFFFFFC);
	}
	NEXT();
}

// load/store

enum class EA
{
	Imm, // rA + imm
	ImmNoBase, // imm, rA is zero
	Index, // rA + rB
	IndexNoBase, // rB, rA is zero
};

template<EA TMode>
FORCE_INLINE uint32 GetEA(PPCInterpreter_t* hCPU, uint64 op)
{
	if constexpr (TMode == EA::Imm)
		return hCPU->gpr[OP_A] + OP_SIMM;
	else if constexpr (TMode == EA::ImmNoBase)
		return OP_SIMM;
	else if constexpr (TMode == EA::Index)
		return hCPU->gpr[OP_A] + hCPU->gpr[OP_B];
	else
		return hCPU->gpr[OP_B];
}

struct LoadU8 { static constexpr bool isFloat = false; using T = uint8; static void Set(PPCInterpreter_t* hCPU, uint32 r, T v) { hCPU->gpr[r] = v; } };
struct LoadU16 { static constexpr bool isFloat = false; using T = uint16; static void Set(PPCInterpreter_t* hCPU, uint32 r, T v) { hCPU->gpr[r] = std::rotl<uint16>(v, 8); } };
struct LoadS16 { static constexpr bool isFloat = false; using T = uint16; static void Set(PPCInterpreter_t* hCPU, uint32 r, T v) { hCPU->gpr[r] = (uint32)(sint32)(sint16)std::rotl<uint16>(v, 8); } };
struct LoadU32 { static constexpr bool isFloat = false; using T = uint32; static void Set(PPCInterpreter_t* hCPU, uint32 r, T v) { hCPU->gpr[r] = _swapEndianU32(v); } };
struct LoadF32
{
	static constexpr bool isFloat = true;
	using T = uint32;
	static void Set(PPCInterpreter_t* hCPU, uint32 r, T v)
	{
		const uint64 d = ConvertToDoubleNoFTZ(_swapEndianU32(v));
		hCPU->fpr[r].fp0int = d;
		hCPU->fpr[r].fp1int = d;
	}
};
struct LoadF64 { static constexpr bool isFloat = true; using T = uint64; static void Set(PPCInterpreter_t* hCPU, uint32 r, T v) { hCPU->fpr[r].fp0int = _swapEndianU64(v); } };

struct StoreU8 { using T = uint8; static T Get(PPCInterpreter_t* hCPU, uint32 r) { return (uint8)hCPU->gpr[r]; } };
struct StoreU16 { using T = uint16; static T Get(PPCInterpreter_t* hCPU, uint32 r) { return std::rotl<uint16>((uint16)hCPU->gpr[r], 8); } };
struct StoreU32 { using T = uint32; static T Get(PPCInterpreter_t* hCPU, uint32 r) { return _swapEndianU32(hCPU->gpr[r]); } };
struct StoreF32 { using T = uint32; static T Get(PPCInterpreter_t* hCPU, uint32 r) { return _swapEndianU32(ConvertToSingleNoFTZ(hCPU->fpr[r].fp0int)); } };
struct StoreF64 { using T = uint64; static T Get(PPCInterpreter_t* hCPU, uint32 r) { return _swapEndianU64(hCPU->fpr[r].fp0int); } };

template<typename TType, EA TMode, bool TUpdate>
void Op_Load(HANDLER_PARAMS)
{
	const uint32 ea = GetEA<TMode>(hCPU, op);
	typename TType::T v;
	memcpy(&v, mem + ea, sizeof(v));
	if constexpr (TUpdate)
		hCPU->gpr[OP_A] = ea; // never the same register as the destination, see GetLoadHandler
	TType::Set(hCPU, OP_D, v);
	NEXT();
}

template<typename TType, EA TMode, bool TUpdate>
void Op_Store(HANDLER_PARAMS)
{
	const uint32 ea = GetEA<TMode>(hCPU, op);
	const typename TType::T v = TType::Get(hCPU, OP_D);
	memcpy(mem + ea, &v, sizeof(v));
	if constexpr (TUpdate)
		hCPU->gpr[OP_A] = ea;
	NEXT();
}

// paired single load and store without quantization, which is what nearly all code uses. Other formats are handled by the shared implementation
#define OP_PSQ_IMM ((uint32)((sint32)((uint32)op << 20) >> 20))
#define OP_PSQ_GQR ((uint32)(op >> 12) & 7)

template<bool TUpdate>
void Op_PSQ_L(HANDLER_PARAMS)
{
	if (((hCPU->spr.UGQR[OP_PSQ_GQR] >> 16) & 7) != 0) [[unlikely]]
	{
		if constexpr (TUpdate)
			CEMU_MUSTTAIL return Op_Shared<Shared::PPCInterpreter_PSQ_LU>(HANDLER_ARGS);
		else
			CEMU_MUSTTAIL return Op_Shared<Shared::PPCInterpreter_PSQ_L>(HANDLER_ARGS);
	}
	const uint32 ea = (OP_A ? hCPU->gpr[OP_A] : 0) + OP_PSQ_IMM;
	if constexpr (TUpdate)
	{
		if (OP_A)
			hCPU->gpr[OP_A] = ea;
	}
	uint32 v0, v1;
	memcpy(&v0, mem + ea, sizeof(v0));
	FPR_t& fpr = hCPU->fpr[OP_D];
	if (op & 0x8000)
	{
		fpr.fp1 = 1.0;
	}
	else
	{
		memcpy(&v1, mem + (uint32)(ea + 4), sizeof(v1));
		fpr.fp1 = (double)std::bit_cast<float>(_swapEndianU32(v1));
	}
	fpr.fp0 = (double)std::bit_cast<float>(_swapEndianU32(v0));
	NEXT();
}

template<bool TUpdate>
void Op_PSQ_ST(HANDLER_PARAMS)
{
	if ((hCPU->spr.UGQR[OP_PSQ_GQR] & 7) != 0) [[unlikely]]
	{
		if constexpr (TUpdate)
			CEMU_MUSTTAIL return Op_Shared<Shared::PPCInterpreter_PSQ_STU>(HANDLER_ARGS);
		else
			CEMU_MUSTTAIL return Op_Shared<Shared::PPCInterpreter_PSQ_ST>(HANDLER_ARGS);
	}
	const uint32 ea = (OP_A ? hCPU->gpr[OP_A] : 0) + OP_PSQ_IMM;
	if constexpr (TUpdate)
	{
		if (OP_A)
			hCPU->gpr[OP_A] = ea;
	}
	const FPR_t& fpr = hCPU->fpr[OP_D];
	const uint32 v0 = _swapEndianU32(std::bit_cast<uint32>((float)fpr.fp0));
	memcpy(mem + ea, &v0, sizeof(v0));
	if (!(op & 0x8000))
	{
		const uint32 v1 = _swapEndianU32(std::bit_cast<uint32>((float)fpr.fp1));
		memcpy(mem + (uint32)(ea + 4), &v1, sizeof(v1));
	}
	NEXT();
}

// decoder

template<void(*TFunc)(PPCInterpreter_t*, uint32)>
Handler GetRcHandler(uint32 opcode)
{
	return (opcode & PPC_OPC_RC) ? Op_Shared<TFunc, PPC_OPC_RC, PPC_OPC_RC> : Op_Shared<TFunc, PPC_OPC_RC, 0>;
}

#define SHARED(__name) Op_Shared<Shared::PPCInterpreter_##__name>
#define SHARED_RC(__name) GetRcHandler<Shared::PPCInterpreter_##__name>(opcode)
#define SHARED_FP(__name) Op_Shared<PPCCachedItp::PPCInterpreter_##__name>

template<typename TType, bool TIndexed>
Handler GetLoadHandler(uint32 opcode)
{
	const bool noBase = ((opcode >> 16) & 0x1F) == 0;
	if constexpr (TIndexed)
		return noBase ? Op_Load<TType, EA::IndexNoBase, false> : Op_Load<TType, EA::Index, false>;
	else
		return noBase ? Op_Load<TType, EA::ImmNoBase, false> : Op_Load<TType, EA::Imm, false>;
}

template<typename TType, bool TIndexed>
Handler GetStoreHandler(uint32 opcode)
{
	const bool noBase = ((opcode >> 16) & 0x1F) == 0;
	if constexpr (TIndexed)
		return noBase ? Op_Store<TType, EA::IndexNoBase, false> : Op_Store<TType, EA::Index, false>;
	else
		return noBase ? Op_Store<TType, EA::ImmNoBase, false> : Op_Store<TType, EA::Imm, false>;
}

// invalid forms (rA is zero or the destination register) are left to the shared implementation
template<typename TType, bool TIndexed>
Handler GetLoadUpdateHandler(uint32 opcode, Handler invalidFormHandler)
{
	const uint32 rA = (opcode >> 16) & 0x1F;
	const uint32 rD = (opcode >> 21) & 0x1F;
	if (rA == 0 || (!TType::isFloat && rA == rD))
		return invalidFormHandler;
	return Op_Load<TType, TIndexed ? EA::Index : EA::Imm, true>;
}

template<typename TType, bool TIndexed>
Handler GetStoreUpdateHandler(uint32 opcode, Handler invalidFormHandler)
{
	if (((opcode >> 16) & 0x1F) == 0)
		return invalidFormHandler;
	return Op_Store<TType, TIndexed ? EA::Index : EA::Imm, true>;
}

Handler GetHandlerRLWINM(uint32 opcode)
{
	const uint32 sh = (opcode >> 11) & 0x1F;
	const uint32 mb = (opcode >> 6) & 0x1F;
	const uint32 me = (opcode >> 1) & 0x1F;
	const bool rc = (opcode & PPC_OPC_RC) != 0;
	if (mb > me)
		return SHARED_RC(RLWINM);
	if (sh == 0 && me == 31)
		return rc ? Op_RLWINM_ClearLeft<true> : Op_RLWINM_ClearLeft<false>;
	if (mb == 0 && me == 31 - sh && !rc)
		return Op_RLWINM_ShiftLeft;
	if (me == 31 && sh == 32 - mb)
		return rc ? Op_RLWINM_ShiftRight<true> : Op_RLWINM_ShiftRight<false>;
	return rc ? Op_RLWINM_Linear<true> : Op_RLWINM_Linear<false>;
}

bool IsBranchTargetInRange(uint32 address, sint64 displacement)
{
	const sint64 target = (sint64)address + displacement;
	return target >= 0 && target < (sint64)CODE_AREA_END;
}

Handler GetHandlerBC(uint32 opcode, uint32 address)
{
	if ((opcode & PPC_OPC_AA) || !IsBranchTargetInRange(address, (sint16)(opcode & 0xFFFC)))
		return Op_Slow;
	if (opcode & PPC_OPC_LK)
		return Op_BC_Generic;
	switch ((opcode >> 21) & 0x1E) // the lowest bit is a hint
	{
	case 4:
		return Op_BC_CR<false>;
	case 12:
		return Op_BC_CR<true>;
	case 16:
		return Op_BDNZ;
	default:
		return Op_BC_Generic;
	}
}

Handler GetHandler31(uint32 opcode)
{
	switch (PPC_getBits(opcode, 30, 10))
	{
	case 0: return Op_Compare<false, false>;
	case 8: return SHARED_RC(SUBFC);
	case 10: return SHARED_RC(ADDC);
	case 11: return SHARED_RC(MULHWU_);
	case 19: return Op_MFCR;
	case 20: return SHARED(LWARX);
	case 23: return GetLoadHandler<LoadU32, true>(opcode);
	case 24: return SHARED_RC(SLWX);
	case 26: return Op_CNTLZW;
	case 28: return SHARED_RC(ANDX);
	case 32: return Op_Compare<true, false>;
	case 40: return SHARED_RC(SUBF);
	case 54: return Op_DCFlush; // DCBST
	case 55: return GetLoadUpdateHandler<LoadU32, true>(opcode, SHARED(LWZXU));
	case 60: return SHARED_RC(ANDCX);
	case 75: return SHARED_RC(MULHW_);
	case 86: return Op_DCFlush; // DCBF
	case 87: return GetLoadHandler<LoadU8, true>(opcode);
	case 104: return SHARED_RC(NEG);
	case 119: return GetLoadUpdateHandler<LoadU8, true>(opcode, SHARED(LBZXU));
	case 124: return SHARED_RC(NORX);
	case 136: return SHARED_RC(SUBFE);
	case 138: return SHARED_RC(ADDE);
	case 144: return Op_MTCRF;
	case 150: return SHARED(STWCX);
	case 151: return GetStoreHandler<StoreU32, true>(opcode);
	case 183: return GetStoreUpdateHandler<StoreU32, true>(opcode, SHARED(STWUX));
	case 200: return SHARED_RC(SUBFZE);
	case 202: return SHARED_RC(ADDZE);
	case 215: return GetStoreHandler<StoreU8, true>(opcode);
	case 232: return SHARED_RC(SUBFME);
	case 234: return SHARED_RC(ADDME);
	case 235: return SHARED_RC(MULLW);
	case 247: return GetStoreUpdateHandler<StoreU8, true>(opcode, SHARED(STBUX));
	case 266: return SHARED_RC(ADD);
	case 278: return Op_Nop; // DCBT
	case 279: return GetLoadHandler<LoadU16, true>(opcode);
	case 284: return SHARED_RC(EQV);
	case 311: return GetLoadUpdateHandler<LoadU16, true>(opcode, SHARED(LHZUX));
	case 316: return SHARED_RC(XOR);
	case 339:
	case 467:
	{
		const bool isRead = PPC_getBits(opcode, 30, 10) == 339;
		const uint32 spr = ((opcode >> 16) & 0x1F) | (((opcode >> 11) & 0x1F) << 5);
		if (spr == SPR_LR)
			return isRead ? Op_MFLR : Op_MTLR;
		if (spr == SPR_CTR)
			return isRead ? Op_MFCTR : Op_MTCTR;
		return Op_Slow;
	}
	case 343: return GetLoadHandler<LoadS16, true>(opcode);
	case 375: return GetLoadUpdateHandler<LoadS16, true>(opcode, SHARED(LHAUX));
	case 407: return GetStoreHandler<StoreU16, true>(opcode);
	case 412: return SHARED_RC(ORC);
	case 439: return GetStoreUpdateHandler<StoreU16, true>(opcode, SHARED(STHUX));
	case 444:
		if (((opcode >> 21) & 0x1F) == ((opcode >> 11) & 0x1F) && !(opcode & PPC_OPC_RC))
			return Op_MR;
		return SHARED_RC(OR);
	case 459: return SHARED_RC(DIVWU);
	case 470: return Op_Nop; // DCBI
	case 476: return SHARED_RC(NANDX);
	case 491: return SHARED_RC(DIVW);
	case 520: return SHARED_RC(SUBFCO);
	case 522: return SHARED_RC(ADDCO);
	case 523: return SHARED_RC(MULHWU_);
	case 533: return SHARED(LSWX);
	case 534: return SHARED(LWBRX);
	case 535: return GetLoadHandler<LoadF32, true>(opcode);
	case 536: return SHARED_RC(SRWX);
	case 552: return SHARED_RC(SUBFO);
	case 567: return GetLoadUpdateHandler<LoadF32, true>(opcode, SHARED(LFSUX));
	case 587: return SHARED_RC(MULHW_);
	case 597: return SHARED(LSWI);
	case 598: return Op_Nop; // SYNC
	case 599: return GetLoadHandler<LoadF64, true>(opcode);
	case 616: return SHARED_RC(NEGO);
	case 631: return GetLoadUpdateHandler<LoadF64, true>(opcode, SHARED(LFDUX));
	case 648: return SHARED_RC(SUBFEO);
	case 650: return SHARED_RC(ADDEO);
	case 661: return SHARED(STSWX);
	case 662: return SHARED(STWBRX);
	case 663: return GetStoreHandler<StoreF32, true>(opcode);
	case 695: return GetStoreUpdateHandler<StoreF32, true>(opcode, SHARED(STFSUX));
	case 712: return SHARED_RC(SUBFZEO);
	case 714: return SHARED_RC(ADDZEO);
	case 725: return SHARED(STSWI);
	case 727: return GetStoreHandler<StoreF64, true>(opcode);
	case 744: return SHARED_RC(SUBFMEO);
	case 746: return SHARED_RC(ADDMEO);
	case 747: return SHARED_RC(MULLWO);
	case 759: return GetStoreUpdateHandler<StoreF64, true>(opcode, SHARED(STFDUX));
	case 778: return SHARED_RC(ADDO);
	case 790: return SHARED(LHBRX);
	case 792: return SHARED_RC(SRAW);
	case 824: return Op_SRAWI;
	case 854: return Op_Nop; // EIEIO
	case 918: return SHARED(STHBRX);
	case 922: return SHARED_RC(EXTSH);
	case 954: return SHARED_RC(EXTSB);
	case 971: return SHARED_RC(DIVWUO);
	case 983: return SHARED(STFIWX);
	case 1003: return SHARED_RC(DIVWO);
	case 1014: return SHARED(DCBZ);
	default: return Op_Slow;
	}
}

Handler GetHandler4(uint32 opcode)
{
	switch (PPC_getBits(opcode, 30, 5))
	{
	case 0:
		switch (PPC_getBits(opcode, 25, 5))
		{
		case 0: return SHARED_FP(PS_CMPU0);
		case 1: return SHARED_FP(PS_CMPO0);
		case 2: return SHARED_FP(PS_CMPU1);
		default: return Op_Slow;
		}
	case 6: return Op_Shared<Shared::PPCInterpreter_PSQ_LX>;
	case 7: return Op_Shared<Shared::PPCInterpreter_PSQ_STX>;
	case 8:
		switch (PPC_getBits(opcode, 25, 5))
		{
		case 1: return SHARED_FP(PS_NEG);
		case 2: return SHARED_FP(PS_MR);
		case 4: return SHARED_FP(PS_NABS);
		case 8: return SHARED_FP(PS_ABS);
		default: return Op_Slow;
		}
	case 10: return SHARED_FP(PS_SUM0);
	case 11: return SHARED_FP(PS_SUM1);
	case 12: return SHARED_FP(PS_MULS0);
	case 13: return SHARED_FP(PS_MULS1);
	case 14: return SHARED_FP(PS_MADDS0);
	case 15: return SHARED_FP(PS_MADDS1);
	case 16:
		switch (PPC_getBits(opcode, 25, 5))
		{
		case 16: return SHARED_FP(PS_MERGE00);
		case 17: return SHARED_FP(PS_MERGE01);
		case 18: return SHARED_FP(PS_MERGE10);
		case 19: return SHARED_FP(PS_MERGE11);
		default: return Op_Slow;
		}
	case 18: return SHARED_FP(PS_DIV);
	case 20: return SHARED_FP(PS_SUB);
	case 21: return SHARED_FP(PS_ADD);
	case 22: return Op_Nop; // DCBZL
	case 23: return SHARED_FP(PS_SEL);
	case 24: return SHARED_FP(PS_RES);
	case 25: return SHARED_FP(PS_MUL);
	case 26: return SHARED_FP(PS_RSQRTE);
	case 28: return SHARED_FP(PS_MSUB);
	case 29: return SHARED_FP(PS_MADD);
	case 30: return SHARED_FP(PS_NMSUB);
	case 31: return SHARED_FP(PS_NMADD);
	default: return Op_Slow;
	}
}

Handler GetHandler59(uint32 opcode)
{
	switch (PPC_getBits(opcode, 30, 5))
	{
	case 18: return SHARED_FP(FDIVS);
	case 20: return SHARED_FP(FSUBS);
	case 21: return SHARED_FP(FADDS);
	case 24: return SHARED_FP(FRES);
	case 25: return SHARED_FP(FMULS);
	case 28: return SHARED_FP(FMSUBS);
	case 29: return SHARED_FP(FMADDS);
	case 30: return SHARED_FP(FNMSUBS);
	case 31: return SHARED_FP(FNMADDS);
	default: return Op_Slow;
	}
}

Handler GetHandler63(uint32 opcode)
{
	switch (PPC_getBits(opcode, 30, 5))
	{
	case 0: return (opcode & 0x600000) ? SHARED_FP(FCMPU) : Op_FCMPU;
	case 12: return SHARED_FP(FRSP);
	case 15: return SHARED_FP(FCTIWZ);
	case 18: return SHARED_FP(FDIV);
	case 20: return SHARED_FP(FSUB);
	case 21: return SHARED_FP(FADD);
	case 23: return SHARED_FP(FSEL);
	case 25: return SHARED_FP(FMUL);
	case 26: return SHARED_FP(FRSQRTE);
	case 28: return SHARED_FP(FMSUB);
	case 29: return SHARED_FP(FMADD);
	case 30: return SHARED_FP(FNMSUB);
	case 31: return SHARED_FP(FNMADD);
	default: break;
	}
	switch (PPC_getBits(opcode, 30, 10))
	{
	case 14: return SHARED_FP(FCTIW);
	case 32: return SHARED_FP(FCMPO);
	case 40: return SHARED_FP(FNEG);
	case 72: return SHARED_FP(FMR);
	case 136: return SHARED_FP(FNABS);
	case 264: return SHARED_FP(FABS);
	case 583: return SHARED_FP(MFFS);
	default: return Op_Slow;
	}
}

Handler GetHandler(uint32 opcode, uint32 address)
{
	const bool hasBase = ((opcode >> 16) & 0x1F) != 0;
	switch (opcode >> 26)
	{
	case 4: return GetHandler4(opcode);
	case 7: return SHARED(MULLI);
	case 8: return SHARED(SUBFIC);
	case 10: return Op_Compare<true, true>;
	case 11: return Op_Compare<false, true>;
	case 12: return SHARED(ADDIC);
	case 13: return SHARED(ADDIC_);
	case 14: return hasBase ? Op_ADDI : Op_LI;
	case 15: return hasBase ? Op_ADDIS : Op_LIS;
	case 16: return GetHandlerBC(opcode, address);
	case 18:
		if ((opcode & PPC_OPC_AA) || !IsBranchTargetInRange(address, GetDisplacementI(opcode) * 4))
			return Op_Slow;
		return (opcode & PPC_OPC_LK) ? Op_BL : Op_B;
	case 19:
	{
		const bool isAlways = ((opcode >> 21) & 0x14) == 0x14;
		const bool isLink = (opcode & PPC_OPC_LK) != 0;
		switch (PPC_getBits(opcode, 30, 10))
		{
		case 0: return Op_MCRF;
		case 16: return isAlways && !isLink ? Op_BLR : Op_BCLR_Generic;
		case 33: return SHARED(CRNOR);
		case 129: return SHARED(CRANDC);
		case 150: return Op_Nop; // ISYNC
		case 193: return SHARED(CRXOR);
		case 225: return SHARED(CRNAND);
		case 257: return SHARED(CRAND);
		case 289: return SHARED(CREQV);
		case 417: return SHARED(CRORC);
		case 449: return SHARED(CROR);
		case 528: return isAlways ? (isLink ? Op_BCTR<true> : Op_BCTR<false>) : Op_BCCTR_Generic;
		default: return Op_Slow;
		}
	}
	case 20: return SHARED_RC(RLWIMI);
	case 21: return GetHandlerRLWINM(opcode);
	case 23: return SHARED_RC(RLWNM);
	case 24: return opcode == 0x60000000 ? Op_Nop : SHARED(ORI);
	case 25: return SHARED(ORIS);
	case 26: return SHARED(XORI);
	case 27: return SHARED(XORIS);
	case 28: return SHARED(ANDI_);
	case 29: return SHARED(ANDIS_);
	case 31: return GetHandler31(opcode);
	case 32: return GetLoadHandler<LoadU32, false>(opcode);
	case 33: return GetLoadUpdateHandler<LoadU32, false>(opcode, SHARED(LWZU));
	case 34: return GetLoadHandler<LoadU8, false>(opcode);
	case 35: return GetLoadUpdateHandler<LoadU8, false>(opcode, SHARED(LBZU));
	case 36: return hasBase ? Op_Store<StoreU32, EA::Imm, false> : SHARED(STW); // the regular interpreter ignores stw without base
	case 37: return GetStoreUpdateHandler<StoreU32, false>(opcode, SHARED(STWU));
	case 38: return GetStoreHandler<StoreU8, false>(opcode);
	case 39: return GetStoreUpdateHandler<StoreU8, false>(opcode, SHARED(STBU));
	case 40: return GetLoadHandler<LoadU16, false>(opcode);
	case 41: return GetLoadUpdateHandler<LoadU16, false>(opcode, SHARED(LHZU));
	case 42: return GetLoadHandler<LoadS16, false>(opcode);
	case 43: return GetLoadUpdateHandler<LoadS16, false>(opcode, SHARED(LHAU));
	case 44: return GetStoreHandler<StoreU16, false>(opcode);
	case 45: return GetStoreUpdateHandler<StoreU16, false>(opcode, SHARED(STHU));
	case 46: return SHARED(LMW);
	case 47: return SHARED(STMW);
	case 48: return GetLoadHandler<LoadF32, false>(opcode);
	case 49: return GetLoadUpdateHandler<LoadF32, false>(opcode, SHARED(LFSU));
	case 50: return GetLoadHandler<LoadF64, false>(opcode);
	case 51: return GetLoadUpdateHandler<LoadF64, false>(opcode, SHARED(LFDU));
	case 52: return GetStoreHandler<StoreF32, false>(opcode);
	case 53: return GetStoreUpdateHandler<StoreF32, false>(opcode, SHARED(STFSU));
	case 54: return GetStoreHandler<StoreF64, false>(opcode);
	case 55: return GetStoreUpdateHandler<StoreF64, false>(opcode, SHARED(STFDU));
	case 56: return Op_PSQ_L<false>;
	case 57: return Op_PSQ_L<true>;
	case 59: return GetHandler59(opcode);
	case 60: return Op_PSQ_ST<false>;
	case 61: return Op_PSQ_ST<true>;
	case 63: return GetHandler63(opcode);
	default: return Op_Slow;
	}
}

template<bool TUnsigned, bool TImmediate>
Handler GetCompareAndBranchHandler(uint32 crBit, bool branchIfSet)
{
	switch (crBit)
	{
	case CR_BIT_LT:
		return branchIfSet ? Op_CompareAndBranch<TUnsigned, TImmediate, CR_BIT_LT, true> : Op_CompareAndBranch<TUnsigned, TImmediate, CR_BIT_LT, false>;
	case CR_BIT_GT:
		return branchIfSet ? Op_CompareAndBranch<TUnsigned, TImmediate, CR_BIT_GT, true> : Op_CompareAndBranch<TUnsigned, TImmediate, CR_BIT_GT, false>;
	case CR_BIT_EQ:
		return branchIfSet ? Op_CompareAndBranch<TUnsigned, TImmediate, CR_BIT_EQ, true> : Op_CompareAndBranch<TUnsigned, TImmediate, CR_BIT_EQ, false>;
	default:
		return nullptr;
	}
}

// returns a handler that executes both instructions or nullptr
Handler GetFusedHandler(uint32 opcode, Handler handler, uint32 nextOpcode, Handler nextHandler)
{
	const bool isBranchIfSet = nextHandler == Op_BC_CR<true>;
	if (!isBranchIfSet && nextHandler != Op_BC_CR<false>)
		return nullptr;
	const uint32 crBit = (nextOpcode >> 16) & 0x1F;
	if ((crBit >> 2) != ((opcode >> 23) & 7))
		return nullptr;
	if (handler == Op_Compare<false, false>)
		return GetCompareAndBranchHandler<false, false>(crBit & 3, isBranchIfSet);
	if (handler == Op_Compare<true, false>)
		return GetCompareAndBranchHandler<true, false>(crBit & 3, isBranchIfSet);
	if (handler == Op_Compare<false, true>)
		return GetCompareAndBranchHandler<false, true>(crBit & 3, isBranchIfSet);
	if (handler == Op_Compare<true, true>)
		return GetCompareAndBranchHandler<true, true>(crBit & 3, isBranchIfSet);
	return nullptr;
}

uint64 MakeSlotValue(Handler handler, uint32 opcode)
{
	const sint64 offset = (sint64)((intptr_t)handler - (intptr_t)&Op_Decode);
	cemu_assert_debug(offset == (sint64)(sint32)offset);
	return ((uint64)offset << 32) | opcode;
}

bool IsDecoded(const Slot* slot)
{
	return (slot->load(std::memory_order_relaxed) >> 32) != 0;
}

// whether execution can never continue at the next instruction. Data may follow
bool IsEndOfCode(uint32 opcode)
{
	const uint32 primary = opcode >> 26;
	if (primary == 18)
		return (opcode & PPC_OPC_LK) == 0;
	if (primary == 19)
	{
		const uint32 xo = PPC_getBits(opcode, 30, 10);
		return (xo == 16 || xo == 528 || xo == 50) && ((opcode >> 21) & 0x14) == 0x14 && (opcode & PPC_OPC_LK) == 0;
	}
	return primary == 0 || primary == 1;
}

// games which write to the code generation area without telling the OS can't be cached
bool IsUncachedArea(uint32 address)
{
	if (!coreinit::codeGenShouldAvoid())
		return false;
	uint32 rangeStart, rangeSize;
	coreinit::OSGetCodegenVirtAddrRangeInternal(rangeStart, rangeSize);
	return address >= rangeStart && address - rangeStart < rangeSize;
}

// decodes the instruction and those that follow it, returns the slot value to execute
NOINLINE uint64 DecodeAt(Slot* ip)
{
	constexpr uint32 MAX_COUNT = 64;
	uint32 opcodes[MAX_COUNT];
	Handler handlers[MAX_COUNT];

	const uint32 address = GetAddress(ip);
	std::lock_guard lock(s_decodeLock);
	if (IsDecoded(ip))
		return ip->load(std::memory_order_relaxed); // other core was faster
	if (IsUncachedArea(address))
		return MakeSlotValue(Op_Slow, memory_readU32(address));

	const uint32 maxCount = std::min<uint32>(MAX_COUNT, (DECODE_PAGE_SIZE - (address & (DECODE_PAGE_SIZE - 1))) / 4);
	uint32 count = 0;
	while (count < maxCount && (count == 0 || !IsDecoded(ip + count)))
	{
		const uint32 opcode = memory_readU32(address + count * 4);
		if (opcode == 0)
			break; // not code, or not written yet
		opcodes[count] = opcode;
		handlers[count] = GetHandler(opcode, address + count * 4);
		count++;
		if (IsEndOfCode(opcode))
			break;
	}
	if (count == 0)
		return MakeSlotValue(Op_Slow, 0);
	for (uint32 i = 0; i + 1 < count; i++)
	{
		if (Handler fused = GetFusedHandler(opcodes[i], handlers[i], opcodes[i + 1], handlers[i + 1]))
			handlers[i] = fused;
	}
	s_pageHasCode[address / DECODE_PAGE_SIZE] = 1;
	for (uint32 i = count; i-- > 0;)
		ip[i].store(MakeSlotValue(handlers[i], opcodes[i]), std::memory_order_release);
	return ip->load(std::memory_order_relaxed);
}

void Run(PPCInterpreter_t* hCPU)
{
	while (hCPU->remainingCycles > 0)
	{
		const uint32 address = hCPU->instructionPointer;
		if (address >= CODE_AREA_END) [[unlikely]]
		{
			hCPU->remainingCycles--;
			PPCInterpreterSlim_executeInstruction(hCPU);
			continue;
		}
		Slot* ip = s_table + address / 4;
		const uint64 end = (uint64)ip + (uint64)hCPU->remainingCycles * sizeof(Slot);
		uint8* base = (uint8*)&Op_Decode;
		const uint64 op = ip->load(std::memory_order_relaxed);
		((Handler)(base + ((sint64)op >> 32)))(hCPU, ip, op, memory_base, end, base);
	}
}

} // namespace PPCCachedItp

using namespace PPCCachedItp;

bool CachedInterpreter_Init()
{
	if (s_table)
		return true;
	// reserve twice the size to be able to align it
	void* reservation = MemMapper::ReserveMemory(nullptr, TABLE_SIZE * 2, MemMapper::PAGE_PERMISSION::P_RW);
	if (reservation == nullptr || reservation == (void*)-1)
	{
		cemuLog_log(LogType::Force, "Cached interpreter: Not enough address space. Using the regular interpreter");
		return false;
	}
	void* table = (void*)(((uint64)reservation + TABLE_SIZE - 1) & ~(uint64)(TABLE_SIZE - 1));
	// pages are only backed by memory once code in them gets executed
	if (!MemMapper::AllocateMemory(table, TABLE_SIZE, MemMapper::PAGE_PERMISSION::P_RW, true))
	{
		MemMapper::FreeReservation(reservation, TABLE_SIZE * 2);
		cemuLog_log(LogType::Force, "Cached interpreter: Failed to allocate memory. Using the regular interpreter");
		return false;
	}
	s_pageHasCode.assign(CODE_AREA_END / DECODE_PAGE_SIZE, 0);
	s_reservation = reservation;
	s_table = (Slot*)table;
	cemuLog_log(LogType::Force, "Using cached interpreter");
	return true;
}

void CachedInterpreter_Shutdown()
{
	std::lock_guard lock(s_decodeLock);
	if (!s_table)
		return;
	s_table = nullptr;
	MemMapper::FreeReservation(s_reservation, TABLE_SIZE * 2);
	s_reservation = nullptr;
}

void CemuIOS::CodeChanged(uint32_t startAddr, uint32_t endAddr)
{
	std::lock_guard lock(s_decodeLock);
	if (!s_table || startAddr >= CODE_AREA_END || endAddr <= startAddr)
		return;
	endAddr = std::min(endAddr, CODE_AREA_END);
	// instructions before the range can be fused with the first one in it
	startAddr = (startAddr & ~3u) - std::min<uint32>(startAddr & ~3u, (MAX_FUSED_INSTRUCTIONS - 1) * 4);
	while (startAddr < endAddr)
	{
		const uint32 pageEnd = std::min((startAddr & ~(DECODE_PAGE_SIZE - 1)) + DECODE_PAGE_SIZE, endAddr);
		if (s_pageHasCode[startAddr / DECODE_PAGE_SIZE])
		{
			for (uint32 address = startAddr; address < pageEnd; address += 4)
			{
				// only reset the handler. Another core could be in the middle of a fused instruction and still has to see the old operands
				Slot& slot = s_table[address / 4];
				slot.store((uint32)slot.load(std::memory_order_relaxed), std::memory_order_relaxed);
			}
		}
		startAddr = pageEnd;
	}
}

void CemuIOS::RunTimeslice(PPCInterpreter_t* hCPU)
{
	if (s_table)
		PPCCachedItp::Run(hCPU);
}
