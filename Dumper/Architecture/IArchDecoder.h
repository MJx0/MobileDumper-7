#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

class IMemory;

/// @brief Supprted Architecture enum.
enum class EArch
{
	Unknown,
	Arm64,
	Arm32,
};

/// @brief Name of an architecture.
inline const char* EArchToString(EArch Arch)
{
	switch (Arch)
	{
	case EArch::Arm64:
		return "ARM64";
	case EArch::Arm32:
		return "ARM32";
	default:
		return "unknown";
	}
}

/// @brief Architecture-neutral view of one instruction.
struct NormalizedInsn
{
	enum class EKind : uint8_t
	{
		Other,   ///< Unmodelled. Clobbers Dest when Dest >= 0.
		SetBase, ///< Materializes an address into Dest (ADRP page, ADR target).
		AddImm,  ///< Dest = Base + Value.

		/**
		 * @brief Dest = the pointer-sized word stored in the image at Value.
		 *
		 * A literal load, and deliberately *not* an address computation: what
		 * the word means is decided by what the program does with it next. In
		 * ARM32's PIC idiom the pool word is a displacement, completed by a
		 * following `ADD Rd,PC,Rd`; elsewhere the same instruction loads an
		 * absolute address. Reading it as an address here would fabricate a
		 * global out of every displacement that happens to land in the image.
		 */
		LoadLiteral,

		Load,     ///< Dest = *(Base + Offset).
		Store,    ///< *(Base + Offset) = Dest.
		MoveImm,  ///< Dest = Value, or Dest |= Value when bComposes.
		MoveReg,  ///< Dest = Base. Register-to-register copy.
		Call,     ///< Clobbers the caller-saved set.
		Branch,   ///< Control transfer; does not invalidate tracked bases. Value is a direct target, Base the register of an indirect one.
		Return,   ///< Function end; invalidates everything.
		Prologue, ///< Frame setup; marks a likely function entry.

		AndImm,       ///< Dest = Base & Value.
		OrrReg,       ///< Dest = Base | Base2. Only the unshifted register form.
		ShiftLeftImm, ///< Dest = Base << Value.
	};

	EKind Kind = EKind::Other; ///< What this instruction does, as modelled here.

	int Dest  = -1;            ///< Normalized destination register index, -1 when absent.
	int Base  = -1;            ///< Normalized source/base register index, -1 when absent.
	int Base2 = -1;            ///< OrrReg's second source register, -1 otherwise.
	int Dest2 = -1;            ///< A second register the instruction overwrites (load pair), -1 otherwise.

	uint64_t Value = 0;        ///< SetBase target / AddImm addend / MoveImm immediate / AndImm mask / ShiftLeftImm amount.
	int64_t Offset = 0;        ///< Load/Store displacement.

	uint8_t AccessWidth = 0;   ///< Load/Store size in bytes (4, 8, ...), 0 if n/a.
	uint8_t Length      = 4;   ///< Encoded length, for variable-width targets.

	/// SetBase: Value is the complete address (ADR), not just a page (ADRP).
	bool bExactAddress = false;

	/// MoveImm: ORs into the register's accumulated immediate rather than
	/// replacing it (AArch64 MOVK, ARM32 MOVT).
	bool bComposes = false;

	/// MoveImm: the composed immediate is meant to be an address, not a scalar.
	/// AArch64 builds addresses with ADRP/ADD and uses MOVZ/MOVK only for
	/// constants, so it leaves this false; ARM32 builds them with MOVW/MOVT and
	/// will set it, letting the harvester promote the result to a base.
	bool bAddressLike = false;

	/**
	 * @brief Load/Store: the instruction also updates its base register.
	 *
	 * The pre- and post-indexed forms move Rn as a side effect of the access.
	 * A tracker that misses this keeps believing a base the instruction has
	 * just changed, and every later use of it names an address that was never
	 * computed - so consumers must invalidate Base when this is set.
	 */
	bool bWritesBackBase = false;

	/**
	 * @brief The instruction may not execute: an ARM32 condition other than AL, or a
	 * conditional branch. Dest may keep its old value, so a value tracker must not trust it.
	 */
	bool bConditional = false;

	/**
	 * @brief AddImm / MoveReg / AndImm / OrrReg / ShiftLeftImm on a 32-bit register of a 64-bit
	 * target (AArch64 W form): the result is truncated to 32 bits and the upper half zeroed.
	 */
	bool b32BitOp = false;
};

/**
 * @brief Global arch decoder layer interface.
 */
class IArchDecoder
{
public:
	virtual ~IArchDecoder() = default;

	/// Which architecture this decoder handles.
	virtual EArch Arch() const = 0;

	/// Fixed instruction size in bytes, or 0 when the target is variable-width
	/// (in which case NormalizedInsn::Length drives the walk).
	virtual uint32_t InstructionStride() const = 0;

	/// How many normalized register indices exist, for sizing tracking state.
	virtual int RegisterCount() const = 0;

	/// True when a call may destroy this register's value.
	virtual bool CallClobbers(int Reg) const = 0;

	/// Normalized index of the program counter when an instruction can name it as a destination
	/// (ARM32 r15), -1 when it cannot. A write to it is a jump or a return that Kind does not express.
	virtual int ProgramCounterRegister() const { return -1; }

	/// True when the instruction at At may leave the fall-through path other than by a call (a jump,
	/// a return, a trap), including one DecodeLocalBytes cannot decode. True when unsure.
	virtual bool MayTransferControl(const uint8_t* At, size_t Avail) const { return true; }

	/**
	 * @brief Decodes one instruction from a local buffer.
	 *
	 * Reads @p At directly. The bytes must already be in this process's memory -
	 * the decoder never reaches into the target - so a caller working on a live
	 * process must copy them across first, which is what CodeWindow does.
	 *
	 * @param At    Locally readable bytes to decode.
	 * @param Avail How many bytes are readable at At.
	 * @param Addr  Address those bytes live at in the target, for PC-relative forms.
	 * @param Out   Receives the normalized instruction.
	 * @return false when nothing usable was decoded; Out.Length must still be set
	 *         so the walk can advance.
	 */
	virtual bool DecodeLocalBytes(const uint8_t* At, size_t Avail, uint64_t Addr, NormalizedInsn& Out) const = 0;

	/**
	 * @brief Address a short getter leaves in its return register, e.g. `adrp x0; add x0, x0, #imm; ret`.
	 *
	 * Follows the fall-through path to the first return. A lazy singleton's guard branches away to
	 * its slow path, so this reads the fast path's result. Anything it cannot be sure of yields 0
	 * rather than a guess: an unconditional jump, a conditional return, any write to the PC, an
	 * undecodable instruction that may transfer control, or a conditionally executed write to the value.
	 * Other undecodable instructions forget every register.
	 *
	 * @return The address, or 0 when the return register holds no materialized address at that return.
	 */
	uint64_t FindReturnedAddress(const IMemory* Memory, uint64_t Function, size_t MaxInsns = 16) const;

	/**
	 * @brief The pointer slot a stub at Target jumps through, e.g. a PLT entry's GOT slot.
	 *
	 * A stub only forms the slot's address, loads the pointer stored there and jumps to it
	 * (`adrp/ldr/br`, ARM32 `add/add/ldr pc`). Unconditional jumps to a known address are
	 * followed, which covers the long-branch veneers a linker puts in front of a stub that is
	 * out of a call's reach. A function that does anything else before its jump is not a stub.
	 * The slot names an import whether or not the loader has bound it; matching it against the
	 * module's import slots is up to the caller, as a stub may also jump through a plain global.
	 *
	 * @return The slot's address, or 0 when Target is not a stub.
	 */
	uint64_t FindImportSlot(const IMemory* Memory, uint64_t Target) const;
};

/**
 * @brief Dispatches to the per-architecture factories.
 * @return unique_ptr of decoder or nullptr for an architecture with no decoder.
 */
std::unique_ptr<IArchDecoder> CreateArchDecoder(EArch Arch);

namespace MD7::Globals
{
	/**
	 * @brief Global active arch decoder backend.
	 */
	inline std::unique_ptr<IArchDecoder> GArchDecoder;
}