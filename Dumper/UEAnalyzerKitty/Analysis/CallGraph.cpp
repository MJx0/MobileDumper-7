#include "CallGraph.h"

#include <algorithm>
#include <vector>

#include "../../Architecture/IArchDecoder.h"
#include "../../Memory/IMemory.h"
#include "../../Utils/Utils.h"

#include "CodeWindow.h"

namespace UEAnalyzerKitty
{

	void CallGraph::Build(IMemory* Memory, const IArchDecoder& Arch)
	{
		Clear();

		const uint32_t Stride = Arch.InstructionStride();
		if (Stride == 0)
			return;

		const ModuleInfo Module = Memory->GetUnrealModule();
		CodeWindow Code(Memory);

		NormalizedInsn Insn;
		for (const auto& Seg : Module.GetSegments())
		{
			if (!Seg.IsExecutable() || Seg.GetSize() == 0)
				continue;

			const uint64_t Start = Seg.GetStart() & ~static_cast<uint64_t>(Stride - 1);
			const uint64_t End   = Seg.GetEnd();

			for (uint64_t At = Start; At + Stride <= End; At += Stride)
			{
				// nullptr means the readable bytes ran out - the end of this segment's
				// real content - so move to the next segment rather than decode noise.
				const uint8_t* P = Code.At(At, Stride);
				if (!P)
					break;
				if (!Arch.DecodeLocalBytes(P, Stride, At, Insn))
					continue;
				if (Insn.Kind != NormalizedInsn::EKind::Call || Insn.Value == 0)
					continue;
				// Only direct calls landing inside the image are useful.
				if (!Module.FindAddressRegion(Insn.Value))
					continue;
				AddEdge(Insn.Value, At);
			}
		}

		Finalize();
	}

	void CallGraph::Finalize()
	{
		if (PendingEdgeSite_.empty())
			return;

		std::vector<uint64_t> Merged;
		Merged.reserve(Callees_.size() + PendingCallees_.size());
		Merged.insert(Merged.end(), Callees_.begin(), Callees_.end());
		Merged.insert(Merged.end(), PendingCallees_.begin(), PendingCallees_.end());
		std::sort(Merged.begin(), Merged.end());
		Merged.erase(std::unique(Merged.begin(), Merged.end()), Merged.end());

		const auto RowOf = [&Merged](uint64_t Callee)
		{ return static_cast<size_t>(std::lower_bound(Merged.begin(), Merged.end(), Callee) - Merged.begin()); };

		std::vector<size_t> PendingRow(PendingCallees_.size());
		for (size_t i = 0; i < PendingCallees_.size(); ++i)
			PendingRow[i] = RowOf(PendingCallees_[i]);

		std::vector<size_t> Starts(Merged.size() + 1, 0);
		for (size_t Row = 0; Row < Callees_.size(); ++Row)
			Starts[RowOf(Callees_[Row]) + 1] += Starts_[Row + 1] - Starts_[Row];
		PendingEdgeCallee_.ForEach([&](uint32_t Index)
		{ ++Starts[PendingRow[Index] + 1]; });
		for (size_t Row = 0; Row < Merged.size(); ++Row)
			Starts[Row + 1] += Starts[Row];

		// Edges already finalized go first, so each callee keeps the order its sites were added in.
		std::vector<uint64_t> Sites(Starts.back());
		std::vector<size_t> Cursor(Starts.begin(), Starts.end() - 1);
		for (size_t Row = 0; Row < Callees_.size(); ++Row)
		{
			size_t& At = Cursor[RowOf(Callees_[Row])];
			for (size_t i = Starts_[Row]; i < Starts_[Row + 1]; ++i)
				Sites[At++] = Sites_[i];
		}
		for (size_t i = 0; i < PendingEdgeSite_.size(); ++i)
			Sites[Cursor[PendingRow[PendingEdgeCallee_[i]]]++] = PendingEdgeSite_[i];

		Callees_ = std::move(Merged);
		Starts_  = std::move(Starts);
		Sites_   = std::move(Sites);

		PendingIndex_.Release();
		PendingCallees_ = {};
		PendingEdgeCallee_.Release();
		PendingEdgeSite_.Release();
	}

	void CallGraph::Clear()
	{
		Callees_ = {};
		Starts_  = {};
		Sites_   = {};
		PendingIndex_.Release();
		PendingCallees_ = {};
		PendingEdgeCallee_.Release();
		PendingEdgeSite_.Release();
		Edges_ = 0;
	}

	bool CallGraph::SnapToEntry(uint64_t Address, uint64_t Window, uint64_t& OutEntry) const
	{
		// Entries are sparse, so walking down instruction by instruction is cheaper
		// than maintaining a sorted index.
		for (uint64_t At = Address; At + Window >= Address; At -= 4)
		{
			if (IsEntry(At))
			{
				OutEntry = At;
				return true;
			}
			if (At < 4 || Address - At >= Window)
				break;
		}
		return false;
	}

	std::span<const uint64_t> CallGraph::CallersOf(uint64_t Callee) const
	{
		const auto It = std::lower_bound(Callees_.begin(), Callees_.end(), Callee);
		if (It == Callees_.end() || *It != Callee)
			return {};

		const size_t Row = static_cast<size_t>(It - Callees_.begin());
		return {Sites_.data() + Starts_[Row], Starts_[Row + 1] - Starts_[Row]};
	}

	bool CallGraph::ResolveArgumentAtCall(const IMemory* Memory, const ModuleInfo& Module, const IArchDecoder& Arch, uint64_t CallerStart, uint64_t CallSite, int ArgReg, uint64_t& OutValue, int* OutAliasOfParam)
	{
		if (OutAliasOfParam)
			*OutAliasOfParam = -1;

		const uint32_t Stride = Arch.InstructionStride();
		if (Stride == 0 || CallSite < CallerStart)
			return false;

		const int NumRegs = Arch.RegisterCount();
		if (ArgReg < 0 || ArgReg >= NumRegs)
			return false;

		struct Reg
		{
			uint64_t Value      = 0;
			bool bKnown         = false;
			// Index of this function's own incoming argument register that this
			// register is still an untouched copy of, or -1. Every register starts
			// as a trivial copy of itself; only MoveReg and a preserved-across-Call
			// slot can carry that forward, so a wrapper that parks `this` in a
			// callee-saved register and restores it unchanged is still traceable.
			int AliasOfParam = -1;
		};
		std::vector<Reg> Regs(static_cast<size_t>(NumRegs));
		for (int i = 0; i < NumRegs; ++i)
			Regs[static_cast<size_t>(i)].AliasOfParam = i;

		NormalizedInsn Insn;
		// Walks from the caller's entry to the call site and stops; the sweep in
		// Build is the one that wants a full chunk.
		CodeWindow Code(Memory, CodeWindow::ChunkForSpan(CallSite - CallerStart));
		for (uint64_t At = CallerStart; At < CallSite; At += Stride)
		{
			const uint8_t* P = Code.At(At, Stride);
			if (!P)
				return false;
			if (!Arch.DecodeLocalBytes(P, Stride, At, Insn))
				continue;

			const int Dest = (Insn.Dest >= 0 && Insn.Dest < NumRegs) ? Insn.Dest : -1;
			const int Src  = (Insn.Base >= 0 && Insn.Base < NumRegs) ? Insn.Base : -1;

			switch (Insn.Kind)
			{
			case NormalizedInsn::EKind::SetBase:
				if (Dest >= 0)
				{
					Regs[Dest].Value       = Insn.Value;
					Regs[Dest].bKnown      = true;
					Regs[Dest].AliasOfParam = -1;
				}
				break;

			case NormalizedInsn::EKind::AddImm:
				if (Dest >= 0)
				{
					if (Src >= 0 && Regs[Src].bKnown)
					{
						Regs[Dest].Value  = Utils::Memory::WrapAddress(Regs[Src].Value + Insn.Value);
						Regs[Dest].bKnown = true;
					}
					else
					{
						Regs[Dest].bKnown = false;
					}
					Regs[Dest].AliasOfParam = -1;
				}
				break;

			case NormalizedInsn::EKind::Load:
			{
				// A load through a known base may be a pointer slot; follow it, since
				// `this` is often fetched from the GOT rather than formed inline.
				bool bResolved = false;
				if (Dest >= 0 && Src >= 0 && Regs[Src].bKnown &&
				    Insn.AccessWidth == sizeof(uintptr_t))
				{
					// uintptr_t, not uint64_t: this is the memory interface's own
					// address type, and the two differ in the 32-bit build.
					uintptr_t Pointee   = 0;
					const uint64_t Slot = Utils::Memory::WrapAddress(Regs[Src].Value + static_cast<uint64_t>(Insn.Offset));
					if (Memory->ReadRelocationPointer(static_cast<uintptr_t>(Slot), Pointee) && Pointee &&
					    Module.FindAddressRegion(Pointee) != nullptr)
					{
						Regs[Dest].Value  = static_cast<uint64_t>(Pointee);
						Regs[Dest].bKnown = true;
						bResolved         = true;
					}
				}
				if (Dest >= 0)
				{
					if (!bResolved)
						Regs[Dest].bKnown = false;
					Regs[Dest].AliasOfParam = -1;
				}
				break;
			}

			case NormalizedInsn::EKind::MoveReg:
				if (Dest >= 0)
				{
					if (Src >= 0 && Regs[Src].bKnown)
					{
						Regs[Dest].Value  = Regs[Src].Value;
						Regs[Dest].bKnown = true;
					}
					else
					{
						Regs[Dest].bKnown = false;
					}
					// An exact copy carries the source's alias along with it, so a
					// wrapper that parks `this` in a callee-saved register stays
					// traceable through the move.
					Regs[Dest].AliasOfParam = (Src >= 0) ? Regs[Src].AliasOfParam : -1;
				}
				break;

			case NormalizedInsn::EKind::Call:
				// A nested call clobbers the argument registers, so anything set
				// before it cannot be the argument to *this* call. A register the
				// call does not clobber keeps both its value and its alias.
				for (int R = 0; R < NumRegs; ++R)
					if (Arch.CallClobbers(R))
					{
						Regs[static_cast<size_t>(R)].bKnown     = false;
						Regs[static_cast<size_t>(R)].AliasOfParam = -1;
					}
				break;

			case NormalizedInsn::EKind::Return:
				// Ran past the end of the caller; the boundary was wrong.
				return false;

			default:
				if (Dest >= 0)
				{
					Regs[Dest].bKnown      = false;
					Regs[Dest].AliasOfParam = -1;
				}
				break;
			}
		}

		if (Regs[static_cast<size_t>(ArgReg)].bKnown)
		{
			OutValue = Regs[static_cast<size_t>(ArgReg)].Value;
			return true;
		}
		if (OutAliasOfParam)
			*OutAliasOfParam = Regs[static_cast<size_t>(ArgReg)].AliasOfParam;
		return false;
	}

} // namespace UEAnalyzerKitty
