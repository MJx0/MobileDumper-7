#include "IArchDecoder.h"

#include <vector>

#include "../Memory/IMemory.h"

/// @brief Creates the ARM64 decoder.
extern std::unique_ptr<IArchDecoder> CreateArm64Decoder();

/// @brief Creates the ARM32 (A32) decoder.
extern std::unique_ptr<IArchDecoder> CreateArm32Decoder();

std::unique_ptr<IArchDecoder> CreateArchDecoder(EArch Arch)
{
	switch (Arch)
	{
	case EArch::Arm64:
		return CreateArm64Decoder();
	case EArch::Arm32:
		return CreateArm32Decoder();
	default:
		return nullptr;
	}
}

namespace
{
	/// @brief MOV PC / LDR PC / ADD PC, or a base written back to PC. A store's Dest is the register it reads.
	bool WritesProgramCounter(const NormalizedInsn& Insn, int Pc)
	{
		const bool bWritesDest = Insn.Kind != NormalizedInsn::EKind::Store;
		return Pc >= 0 && ((bWritesDest && (Insn.Dest == Pc || Insn.Dest2 == Pc)) || (Insn.bWritesBackBase && Insn.Base == Pc));
	}

	/// @brief Register values along one straight-line path, for the short walks of IArchDecoder.
	class FRegisterTracker
	{
	private:
		struct FReg
		{
			uint64_t Value = 0;
			bool bKnown    = false;

			// MoveImm accumulator, for an address composed from immediate halves (ARM32 MOVW/MOVT).
			uint64_t Imm   = 0;
			bool bImmKnown = false;

			// The slot a pointer-sized load read this register's value from, 0 when it was not loaded.
			uint64_t LoadedFrom = 0;
		};

	public:
		FRegisterTracker(const IArchDecoder& InDecoder, const IMemory* InMemory)
		    : Decoder(InDecoder),
		      Memory(InMemory),
		      Regs(static_cast<size_t>(InDecoder.RegisterCount())),
		      bTarget32(InDecoder.Arch() == EArch::Arm32)
		{
		}

	public:
		// Values are kept at the target's register width, independent of the host the dumper runs on.
		uint64_t RegisterMask() const { return bTarget32 ? 0xFFFFFFFFull : ~0ull; }
		size_t PointerSize() const { return bTarget32 ? sizeof(uint32_t) : sizeof(uint64_t); }

		bool IsReg(int Reg) const { return Reg >= 0 && Reg < static_cast<int>(Regs.size()); }
		bool IsKnown(int Reg) const { return IsReg(Reg) && Regs[Reg].bKnown; }
		uint64_t ValueOf(int Reg) const { return IsKnown(Reg) ? Regs[Reg].Value : 0; }
		uint64_t LoadedFrom(int Reg) const { return IsReg(Reg) ? Regs[Reg].LoadedFrom : 0; }

		void ForgetAll() { Regs.assign(Regs.size(), {}); }

		void Forget(int Reg)
		{
			if (IsReg(Reg))
				Regs[Reg] = {};
		}

		/// @brief The address a Load or Store accesses, when its base register is known.
		bool AccessedAddress(const NormalizedInsn& Insn, uint64_t& OutAddress) const
		{
			if (!IsKnown(Insn.Base))
				return false;

			// Value carries the biased PC of ARM32's `LDR Rd,[PC,Rm]` and is 0 otherwise.
			OutAddress = (Regs[Insn.Base].Value + Insn.Value + static_cast<uint64_t>(Insn.Offset)) & RegisterMask();
			return true;
		}

		/// @brief Whether a conditional instruction runs is a runtime question, so nothing it writes is trusted.
		void ApplyConditional(const NormalizedInsn& Insn)
		{
			if (Insn.Kind == NormalizedInsn::EKind::Call)
				ClobberCallSaved();

			Forget(Insn.Dest);
			Forget(Insn.Dest2);

			if (Insn.bWritesBackBase)
				Forget(Insn.Base);
		}

		/// @brief The data flow of an unconditional instruction. Where control goes is left to the caller.
		void Apply(const NormalizedInsn& Insn)
		{
			switch (Insn.Kind)
			{
			case NormalizedInsn::EKind::SetBase:
				Set(Insn.Dest, Insn.Value);
				break;

			case NormalizedInsn::EKind::AddImm:
				IsKnown(Insn.Base) ? Set(Insn.Dest, Regs[Insn.Base].Value + Insn.Value, Insn.b32BitOp) : Forget(Insn.Dest);
				break;

			case NormalizedInsn::EKind::MoveReg:
				IsKnown(Insn.Base) ? Set(Insn.Dest, Regs[Insn.Base].Value, Insn.b32BitOp) : Forget(Insn.Dest);
				break;

			case NormalizedInsn::EKind::AndImm:
				IsKnown(Insn.Base) ? Set(Insn.Dest, Regs[Insn.Base].Value & Insn.Value, Insn.b32BitOp) : Forget(Insn.Dest);
				break;

			case NormalizedInsn::EKind::OrrReg:
				IsKnown(Insn.Base) && IsKnown(Insn.Base2) ? Set(Insn.Dest, Regs[Insn.Base].Value | Regs[Insn.Base2].Value, Insn.b32BitOp) : Forget(Insn.Dest);
				break;

			case NormalizedInsn::EKind::ShiftLeftImm:
				IsKnown(Insn.Base) && Insn.Value < 64 ? Set(Insn.Dest, Regs[Insn.Base].Value << Insn.Value, Insn.b32BitOp) : Forget(Insn.Dest);
				break;

			// The pool word, a displacement in the PIC idiom that a following ADD Rd,PC,Rd completes.
			case NormalizedInsn::EKind::LoadLiteral:
			{
				uint64_t Word = 0;
				Memory->ReadBytes(static_cast<uintptr_t>(Insn.Value), &Word, PointerSize()) == PointerSize() ? Set(Insn.Dest, Word) : Forget(Insn.Dest);
				break;
			}

			case NormalizedInsn::EKind::MoveImm:
			{
				if (!IsReg(Insn.Dest))
					break;

				const FReg Previous = Regs[Insn.Dest];

				Regs[Insn.Dest]           = {};
				Regs[Insn.Dest].bImmKnown = !Insn.bComposes || Previous.bImmKnown;
				Regs[Insn.Dest].Imm       = Insn.bComposes ? (Previous.Imm | Insn.Value) : Insn.Value;

				// Only a target that builds addresses from immediates makes the result an address.
				if (Insn.bAddressLike && Regs[Insn.Dest].bImmKnown)
				{
					Regs[Insn.Dest].Value  = Regs[Insn.Dest].Imm & RegisterMask();
					Regs[Insn.Dest].bKnown = true;
				}
				break;
			}

			case NormalizedInsn::EKind::Call:
				ClobberCallSaved();
				break;

			case NormalizedInsn::EKind::Prologue:
				break;

			case NormalizedInsn::EKind::Store:
				if (Insn.bWritesBackBase)
					Forget(Insn.Base);
				break;

			// The loaded value is unknown, but where a pointer came from is what identifies an import.
			case NormalizedInsn::EKind::Load:
			{
				uint64_t Slot         = 0;
				const bool bSlotKnown = Insn.AccessWidth == PointerSize() && AccessedAddress(Insn, Slot);

				Forget(Insn.Dest);
				Forget(Insn.Dest2);

				if (Insn.bWritesBackBase)
					Forget(Insn.Base);

				if (bSlotKnown && IsReg(Insn.Dest))
					Regs[Insn.Dest].LoadedFrom = Slot;
				break;
			}

			default:
				Forget(Insn.Dest);
				Forget(Insn.Dest2);

				if (Insn.bWritesBackBase)
					Forget(Insn.Base);
				break;
			}
		}

		/// @brief Whether Insn builds an address from known parts, or loads a pointer through one.
		bool IsAddressStep(const NormalizedInsn& Insn) const
		{
			switch (Insn.Kind)
			{
			case NormalizedInsn::EKind::SetBase:
			case NormalizedInsn::EKind::LoadLiteral:
				return true;

			case NormalizedInsn::EKind::MoveImm:
				return Insn.bAddressLike;

			case NormalizedInsn::EKind::AddImm:
				return IsKnown(Insn.Base);

			case NormalizedInsn::EKind::Load:
				return Insn.AccessWidth == PointerSize() && IsKnown(Insn.Base) && !Insn.bWritesBackBase;

			default:
				return false;
			}
		}

	private:
		void Set(int Reg, uint64_t Value, bool b32BitOp = false)
		{
			if (!IsReg(Reg))
				return;

			Regs[Reg]        = {};
			Regs[Reg].Value  = Value & (b32BitOp ? 0xFFFFFFFFull : RegisterMask());
			Regs[Reg].bKnown = true;
		}

		void ClobberCallSaved()
		{
			for (int Reg = 0; Reg < static_cast<int>(Regs.size()); Reg++)
			{
				if (Decoder.CallClobbers(Reg))
					Forget(Reg);
			}
		}

	private:
		const IArchDecoder& Decoder;
		const IMemory* Memory;
		std::vector<FReg> Regs;
		bool bTarget32;
	};
}

uint64_t IArchDecoder::FindReturnedAddress(const IMemory* Memory, uint64_t Function, size_t MaxInsns) const
{
	if (!Memory || InstructionStride() == 0 || RegisterCount() <= 0)
		return 0;

	const uint32_t Stride = InstructionStride();
	const int Pc          = ProgramCounterRegister();

	std::vector<uint8_t> Code(MaxInsns * Stride);
	const size_t Got = Memory->ReadBytes(Function, Code.data(), Code.size());

	FRegisterTracker Regs(*this, Memory);

	for (size_t Offset = 0; Offset + Stride <= Got; Offset += Stride)
	{
		NormalizedInsn Insn;

		// An unmodelled instruction may write any register, the return register included.
		if (!DecodeLocalBytes(Code.data() + Offset, Got - Offset, Function + Offset, Insn))
		{
			if (MayTransferControl(Code.data() + Offset, Got - Offset))
				return 0;

			Regs.ForgetAll();
			continue;
		}

		// Leaves the fall-through path like a jump.
		if (WritesProgramCounter(Insn, Pc))
			return 0;

		if (Insn.bConditional)
		{
			if (Insn.Kind == NormalizedInsn::EKind::Return)
				return 0;

			Regs.ApplyConditional(Insn);
			continue;
		}

		switch (Insn.Kind)
		{
		// Register 0 is the return register on every supported ABI.
		case NormalizedInsn::EKind::Return:
			Regs.Forget(Insn.Dest);
			Regs.Forget(Insn.Dest2);
			return Regs.ValueOf(0);

		// The fall-through after an unconditional jump never runs, and jumps are not followed.
		case NormalizedInsn::EKind::Branch:
			return 0;

		default:
			Regs.Apply(Insn);
			break;
		}
	}

	return 0;
}

uint64_t IArchDecoder::FindImportSlot(const IMemory* Memory, uint64_t Target) const
{
	// Each veneer, island or range thunk in front of the stub costs one jump; large libraries chain up to three.
	constexpr int kMaxJumps = 3;

	// Covers the longest sequence walked in one piece: a PLT entry with a landing pad, or an ARM32 veneer.
	constexpr size_t kMaxInsns = 8;

	if (!Memory || InstructionStride() == 0 || RegisterCount() <= 0)
		return 0;

	const uint32_t Stride = InstructionStride();
	const int Pc          = ProgramCounterRegister();

	std::vector<uint8_t> Code(kMaxInsns * Stride);

	uint64_t At = Target;
	for (int Jump = 0; Jump <= kMaxJumps; Jump++)
	{
		// Also rejects an ARM32 interworking target: Thumb code is not decoded.
		if (At == 0 || At % Stride != 0)
			return 0;

		const size_t Got = Memory->ReadBytes(At, Code.data(), Code.size());

		FRegisterTracker Regs(*this, Memory);
		uint64_t Next = 0;

		for (size_t Offset = 0; Offset + Stride <= Got && Next == 0; Offset += Stride)
		{
			NormalizedInsn Insn;

			// A landing pad (BTI) is not modelled, and writes nothing a stub needs.
			if (!DecodeLocalBytes(Code.data() + Offset, Got - Offset, At + Offset, Insn))
			{
				if (MayTransferControl(Code.data() + Offset, Got - Offset))
					return 0;

				Regs.ForgetAll();
				continue;
			}

			// A stub runs straight through to its jump, so anything else marks an ordinary function.
			if (Insn.bConditional || Insn.Kind == NormalizedInsn::EKind::Call || Insn.Kind == NormalizedInsn::EKind::Return || Insn.Kind == NormalizedInsn::EKind::Prologue)
				return 0;

			// ARM32 loads the PC straight from the slot.
			if (Insn.Kind == NormalizedInsn::EKind::Load && Pc >= 0 && Insn.Dest == Pc)
			{
				uint64_t Slot = 0;
				return Insn.AccessWidth == Regs.PointerSize() && Regs.AccessedAddress(Insn, Slot) ? Slot : 0;
			}

			if (WritesProgramCounter(Insn, Pc))
				return 0;

			if (Insn.Kind != NormalizedInsn::EKind::Branch)
			{
				// Every step of a stub forms the slot's address or loads from it. Anything else, such
				// as setting up arguments before a tail call, is a function that merely ends in a jump.
				if (!Regs.IsAddressStep(Insn))
					return 0;

				Regs.Apply(Insn);
				continue;
			}

			// Direct jump.
			if (Insn.Base < 0)
			{
				Next = Insn.Value;
				break;
			}

			if (const uint64_t Slot = Regs.LoadedFrom(Insn.Base))
				return Slot;

			// A veneer's jump through an address it formed itself.
			if (!Regs.IsKnown(Insn.Base))
				return 0;

			Next = Regs.ValueOf(Insn.Base);
		}

		if (Next == 0)
			return 0;

		At = Next;
	}

	return 0;
}
