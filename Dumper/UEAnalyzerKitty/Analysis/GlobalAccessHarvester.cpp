#include "GlobalAccessHarvester.h"

#include <algorithm>
#include <vector>

#include "../../Architecture/IArchDecoder.h"
#include "../../Memory/IMemory.h"
#include "../../Utils/Utils.h"

#include "../Core/AddressIndex.h"
#include "../Core/ChunkedArray.h"
#include "CallGraph.h"
#include "CodeWindow.h"

namespace UEAnalyzerKitty
{
	namespace
	{

		/// Tracked value of a register, when it is known to hold a computed address.
		struct RegState
		{
			uint64_t Value = 0;
			bool bKnown    = false;

			/// Set while Value is page-granular and still awaits the displacement
			/// that completes the address.
			bool bPageBase = false;
		};

		/**
		 * @brief A small set of scalars kept as a sorted vector.
		 *
		 * Holds the offsets of the few globals reached at more than one; footprint
		 * matters more than speed, and a hash set paid a bucket array plus a node each.
		 */
		template <typename T>
		class SmallSet
		{
		public:
			/// @brief Inserts Value if absent. @return true when it was added.
			bool insert(T Value)
			{
				const auto At = std::lower_bound(Values_.begin(), Values_.end(), Value);
				if (At != Values_.end() && *At == Value)
					return false;
				Values_.insert(At, Value);
				return true;
			}

			size_t size() const { return Values_.size(); }

			/// Ascending iteration.
			typename std::vector<T>::const_iterator begin() const { return Values_.begin(); }
			typename std::vector<T>::const_iterator end() const { return Values_.end(); }

		private:
			std::vector<T> Values_;
		};

	} // namespace

	/**
	 * @brief Collects observations during a walk, then packs them into an AccessMap.
	 *
	 * Observations go into append-only logs and a flat record per global, keyed by
	 * an open-addressing index; Finalize sorts by address and copies each global's
	 * sites and offsets into one shared pool.
	 */
	class AccessMapBuilder
	{
	public:
		explicit AccessMapBuilder(const HarvestOptions& Options)
		    : MaxSites_(Options.MaxSitesPerGlobal),
		      MaxOffsets_(Options.MaxOffsetsPerGlobal)
		{
		}

		/**
		 * @brief Records one observation of a global.
		 *
		 * @param bRecordOffset False for observations that do not read a field, so
		 *        they cannot add a spurious displacement-0 entry. Whether a global is
		 *        ever named at +0 is load-bearing: it is what separates a struct base
		 *        from a field buried inside one, for both the name table and the
		 *        derived object-array member.
		 */
		void Record(uint64_t Global, EAccessKind Kind, uint64_t Site, int64_t Offset = 0, uint8_t AccessWidth = 0, bool bRecordOffset = true)
		{
			bool bInserted       = false;
			const uint32_t Index = Index_.FindOrInsert(Global, static_cast<uint32_t>(Records_.size()), bInserted);
			if (bInserted)
			{
				FRecord New;
				New.Address         = Global;
				New.FirstOffset     = 0;
				New.Count           = 0;
				New.NarrowAccesses  = 0;
				New.WideAccesses    = 0;
				New.SiteCount       = 0;
				New.OffsetOverflow  = 0;
				New.Kinds           = 0;
				New.NearbyConstants = ChunkConstantSet{};
				New.OffsetState     = EOffsetState::None;
				Records_.push_back(New);
			}

			FRecord& Info = Records_[Index];
			++Info.Count;
			Info.Kinds |= static_cast<uint8_t>(Kind);
			if (Info.SiteCount < MaxSites_)
			{
				SiteOwners_.push_back(Index);
				SiteAddresses_.push_back(Site);
				++Info.SiteCount;
			}
			if (bRecordOffset)
				AddOffset(Info, Offset);
			if (AccessWidth)
			{
				// "Wide" means pointer-width for the image being analysed, which is why
				// the tool is built at the image's width: on a 32-bit target a pointer
				// load is 4 bytes, and comparing against a fixed 8 would file every
				// pointer field under NarrowAccesses.
				if (AccessWidth >= sizeof(uintptr_t))
					++Info.WideAccesses;
				else
					++Info.NarrowAccesses;
			}
		}

		/// @brief Notes a chunk-size constant near Global, when Global is already known.
		void AttachConstant(uint64_t Global, uint32_t Value)
		{
			const uint32_t Index = Index_.Find(Global);
			if (Index != AddressIndex::kNone)
				Records_[Index].NearbyConstants.insert(Value);
		}

		/// @brief Packs everything recorded into an AccessMap and frees the working storage.
		AccessMap Finalize()
		{
			AccessMap Out;
			Index_.Release();

			const size_t Count = Records_.size();

			std::vector<uint32_t> Order(Count);
			for (size_t i = 0; i < Count; ++i)
				Order[i] = static_cast<uint32_t>(i);
			std::sort(Order.begin(), Order.end(), [this](uint32_t A, uint32_t B)
			{ return Records_[A].Address < Records_[B].Address; });

			// Sites: each global gets a contiguous run in address order, filled in log
			// order so a global's own sites keep the order they were observed in.
			std::vector<size_t> Cursor(Count);
			size_t TotalSites = 0;
			for (const uint32_t Index : Order)
			{
				Cursor[Index] = TotalSites;
				TotalSites += Records_[Index].SiteCount;
			}

			Out.SitePool_.resize(TotalSites);
			for (size_t i = 0; i < SiteOwners_.size(); ++i)
				Out.SitePool_[Cursor[SiteOwners_[i]]++] = SiteAddresses_[i];
			SiteOwners_.Release();
			SiteAddresses_.Release();

			size_t TotalOffsets = 0;
			for (size_t i = 0; i < Count; ++i)
				TotalOffsets += OffsetCount(Records_[i]);
			Out.OffsetPool_.reserve(TotalOffsets);

			Out.Entries_.reserve(Count);
			size_t SiteStart = 0;
			for (const uint32_t Index : Order)
			{
				const FRecord& Rec = Records_[Index];

				const size_t OffsetStart = Out.OffsetPool_.size();
				if (Rec.OffsetState == EOffsetState::One)
					Out.OffsetPool_.push_back(Rec.FirstOffset);
				else if (Rec.OffsetState == EOffsetState::Many)
					Out.OffsetPool_.insert(Out.OffsetPool_.end(), OffsetOverflow_[Rec.OffsetOverflow].begin(), OffsetOverflow_[Rec.OffsetOverflow].end());

				AccessInfo Info;
				Info.Count           = Rec.Count;
				Info.Kinds           = Rec.Kinds;
				Info.NearbyConstants = Rec.NearbyConstants;
				Info.NarrowAccesses  = Rec.NarrowAccesses;
				Info.WideAccesses    = Rec.WideAccesses;
				// Both pools are fully sized above, so these pointers stay valid.
				Info.Sites   = PooledSpan<uint64_t>(Out.SitePool_.data() + SiteStart, Rec.SiteCount);
				Info.Offsets = SortedSpan<int64_t>(Out.OffsetPool_.data() + OffsetStart, Out.OffsetPool_.size() - OffsetStart);
				SiteStart += Rec.SiteCount;

				Out.Entries_.emplace_back(Rec.Address, Info);
			}

			Records_.Release();
			OffsetOverflow_ = {};
			return Out;
		}

	private:
		enum class EOffsetState : uint8_t
		{
			None,
			One,  ///< The only offset is FirstOffset.
			Many, ///< The offsets live in OffsetOverflow_[OffsetOverflow].
		};

		/// Trivially constructible so ChunkedArray can leave unused slots untouched.
		struct FRecord
		{
			uint64_t Address;
			int64_t FirstOffset;
			uint32_t Count;
			uint32_t NarrowAccesses;
			uint32_t WideAccesses;
			uint32_t SiteCount;
			uint32_t OffsetOverflow;
			uint8_t Kinds;
			ChunkConstantSet NearbyConstants;
			EOffsetState OffsetState;
		};

		size_t OffsetCount(const FRecord& Rec) const
		{
			switch (Rec.OffsetState)
			{
			case EOffsetState::One:
				return 1;
			case EOffsetState::Many:
				return OffsetOverflow_[Rec.OffsetOverflow].size();
			default:
				return 0;
			}
		}

		/// Same rule as a capped set: a new distinct value is kept only while below the cap.
		void AddOffset(FRecord& Rec, int64_t Offset)
		{
			if (OffsetCount(Rec) >= MaxOffsets_)
				return;

			switch (Rec.OffsetState)
			{
			case EOffsetState::None:
				Rec.FirstOffset = Offset;
				Rec.OffsetState = EOffsetState::One;
				break;

			case EOffsetState::One:
				if (Offset == Rec.FirstOffset)
					break;
				// Most globals are reached at a single offset, so only the rest pay for a set.
				Rec.OffsetOverflow = static_cast<uint32_t>(OffsetOverflow_.size());
				OffsetOverflow_.emplace_back();
				OffsetOverflow_.back().insert(Rec.FirstOffset);
				OffsetOverflow_.back().insert(Offset);
				Rec.OffsetState = EOffsetState::Many;
				break;

			case EOffsetState::Many:
				OffsetOverflow_[Rec.OffsetOverflow].insert(Offset);
				break;
			}
		}

		uint32_t MaxSites_   = 0;
		uint32_t MaxOffsets_ = 0;

		AddressIndex Index_;
		ChunkedArray<FRecord> Records_;
		ChunkedArray<uint32_t> SiteOwners_;
		ChunkedArray<uint64_t> SiteAddresses_;
		std::vector<SmallSet<int64_t>> OffsetOverflow_;
	};

	GlobalAccessHarvester::GlobalAccessHarvester()                                            = default;
	GlobalAccessHarvester::~GlobalAccessHarvester()                                           = default;
	GlobalAccessHarvester::GlobalAccessHarvester(GlobalAccessHarvester&&) noexcept            = default;
	GlobalAccessHarvester& GlobalAccessHarvester::operator=(GlobalAccessHarvester&&) noexcept = default;

	const AccessInfo* GlobalAccessHarvester::Find(uint64_t Address) const
	{
		return Accesses_.Find(Address);
	}

	bool GlobalAccessHarvester::Run(IMemory* Memory, const IArchDecoder* Arch, const HarvestOptions& Options, CallGraph* OutCalls)
	{
		Accesses_ = AccessMap{};
		Decoded_  = 0;

		Module_ = Memory->GetUnrealModule();
		Arch_   = Arch;
		if (!Arch_)
			return false;

		AccessMapBuilder Builder(Options);

		// Permissions, not names: "executable" is the portable way to say "code".
		// The scan runs to the region end and CodeWindow stops it wherever the bytes
		// stop being readable, so no file-only size is needed to find the boundary.
		for (const auto& Seg : Module_.GetSegments())
		{
			if (!Seg.IsExecutable() || Seg.GetSize() == 0)
				continue;
			ScanRange(Memory, Seg.GetStart(), Seg.GetEnd(), Options, Builder, OutCalls);
		}

		if (OutCalls)
			OutCalls->Finalize();
		Accesses_ = Builder.Finalize();
		return true;
	}

	void GlobalAccessHarvester::ScanRange(const IMemory* Memory, uint64_t Start, uint64_t End, const HarvestOptions& Options, AccessMapBuilder& Out, CallGraph* OutCalls)
	{
		Walk(Memory, Start, End, Options, Out, &Decoded_, OutCalls);
	}

	AccessMap GlobalAccessHarvester::ScanFunction(const IMemory* Memory, uint64_t Start, uint64_t End, const HarvestOptions& Options) const
	{
		AccessMapBuilder Local(Options);
		if (Arch_)
			Walk(Memory, Start, End, Options, Local, nullptr);
		return Local.Finalize();
	}

	void GlobalAccessHarvester::Walk(const IMemory* Memory, uint64_t Start, uint64_t End, const HarvestOptions& Options, AccessMapBuilder& Out, uint64_t* DecodedOut, CallGraph* OutCalls) const
	{
		// Dereferenced once into a reference: Walk decodes millions of instructions
		// and every one of them asks the decoder something.
		const IArchDecoder& Arch = *Arch_;

		const uint32_t Stride = Arch.InstructionStride();
		if (Stride)
			Start &= ~static_cast<uint64_t>(Stride - 1);

		const size_t Total = (End > Start) ? static_cast<size_t>(End - Start) : 0;

		// Walk backs both the whole-image sweep and ScanFunction's single function,
		// and the right window differs by three orders of magnitude between them.
		// Deriving it from the range covers both without the caller having to say.
		CodeWindow Code(Memory, CodeWindow::ChunkForSpan(Total));

		const int NumRegs = Arch.RegisterCount();
		std::vector<RegState> Regs(static_cast<size_t>(NumRegs));
		// Accumulated immediates per register, for composed MOVZ/MOVK-style pairs.
		std::vector<uint64_t> Imms(static_cast<size_t>(NumRegs), 0);

		auto ClearAll = [&]
		{
			for (auto& R : Regs)
				R.bKnown = false;
		};

		// Constants and globals are correlated by instruction distance in both
		// directions, since the chunk size may be materialized either side of the
		// access.
		struct Seen
		{
			uint64_t Key   = 0;
			uint64_t Index = 0;
		};
		std::vector<Seen> RecentConsts(12), RecentGlobals(12);
		size_t ConstHead = 0, GlobalHead = 0;

		auto IsChunkConst = [](uint64_t V)
		{ return V == kNumElementsPerChunk_4_20 || V == kNumElementsPerChunk_4_21; };

		auto Attach = [&](uint64_t Global, uint32_t Value)
		{
			Out.AttachConstant(Global, Value);
		};

		auto PushConst = [&](uint32_t V, uint64_t Index)
		{
			if (!IsChunkConst(V))
				return;
			RecentConsts[ConstHead] = {V, Index};
			ConstHead               = (ConstHead + 1) % RecentConsts.size();
			for (const auto& G : RecentGlobals)
				if (G.Key && Index - G.Index <= Options.ConstantWindow)
					Attach(G.Key, V);
		};

		auto PushGlobal = [&](uint64_t G, uint64_t Index)
		{
			RecentGlobals[GlobalHead] = {G, Index};
			GlobalHead                = (GlobalHead + 1) % RecentGlobals.size();
			for (const auto& C : RecentConsts)
				if (C.Key && Index - C.Index <= Options.ConstantWindow)
					Attach(G, static_cast<uint32_t>(C.Key));
		};

		auto AcceptTarget = [&](uint64_t Address) -> bool
		{
			// Borrowed, not copied: this runs for every candidate address of every
			// decoded instruction, and the region carries a std::string.
			const MemRegionInfo* R = Module_.FindAddressRegion(Address);
			if (!R)
				return false;
			if (Options.RequireNonExecutableTarget && R->IsExecutable())
				return false;
			return true;
		};

		NormalizedInsn Insn;
		size_t Cursor  = 0;
		uint64_t Index = 0;

		while (Cursor + 4 <= Total)
		{
			const uint64_t Addr = Start + Cursor;

			// A failed window read means the readable bytes ended here - the end of a
			// segment's file-backed content, for instance - so the scan stops rather
			// than decoding whatever follows.
			const size_t Want = Stride ? Stride : 4;
			const uint8_t* P  = Code.At(Addr, Want);
			if (!P)
				break;

			const bool bOk = Arch.DecodeLocalBytes(P, Want, Addr, Insn);
			if (DecodedOut)
				++*DecodedOut;

			const size_t Advance = Stride ? Stride : (Insn.Length ? Insn.Length : 4);

			if (!bOk)
			{
				Cursor += Advance;
				++Index;
				continue;
			}

			const int Dest = (Insn.Dest >= 0 && Insn.Dest < NumRegs) ? Insn.Dest : -1;
			const int Src  = (Insn.Base >= 0 && Insn.Base < NumRegs) ? Insn.Base : -1;

			switch (Insn.Kind)
			{
			case NormalizedInsn::EKind::Return:
				// Nothing established in this function may leak into the next.
				ClearAll();
				break;

			case NormalizedInsn::EKind::Call:
				// Recorded here rather than by a second sweep of the same bytes. Only
				// direct calls landing inside the image are useful, which is the same
				// test CallGraph::Build applied.
				if (OutCalls && Insn.Value != 0 && Module_.FindAddressRegion(Insn.Value) != nullptr)
					OutCalls->AddEdge(Insn.Value, Addr);

				for (int R = 0; R < NumRegs; ++R)
					if (Arch.CallClobbers(R))
						Regs[static_cast<size_t>(R)].bKnown = false;
				break;

			case NormalizedInsn::EKind::Branch:
				// Deliberately does not invalidate. A base established before a loop
				// stays live through its backward branch, and that hoisted form is the
				// dominant real-world idiom; clearing here loses most real accesses.
				break;

			case NormalizedInsn::EKind::SetBase:
				if (Dest >= 0)
				{
					Regs[Dest].Value     = Insn.Value;
					Regs[Dest].bKnown    = true;
					Regs[Dest].bPageBase = !Insn.bExactAddress;

					// An exact address is an access in itself; a page-granular base
					// still needs a completing add or load.
					if (Insn.bExactAddress && AcceptTarget(Insn.Value))
					{
						Out.Record(Insn.Value, EAccessKind::AddressTaken, Addr);
						PushGlobal(Insn.Value, Index);
					}
				}
				break;

			case NormalizedInsn::EKind::LoadLiteral:
				// The word at a literal pool slot, taken as a value and nothing more.
				// Whether it is an address or a displacement is settled by the next
				// instruction - ARM32's PIC idiom completes it with ADD Rd,PC,Rd - so
				// nothing is recorded here. Recording it would name a global for every
				// displacement that happens to land inside the image, and on this
				// target that is one instruction in seven.
				if (Dest >= 0)
				{
					uintptr_t Word = 0;
					if (Memory->ReadBytes(static_cast<uintptr_t>(Insn.Value), &Word, sizeof(Word)))
					{
						Regs[Dest].Value     = static_cast<uint64_t>(Word);
						Regs[Dest].bKnown    = true;
						Regs[Dest].bPageBase = false;
					}
					else
					{
						Regs[Dest].bKnown = false;
					}
				}
				break;

			case NormalizedInsn::EKind::AddImm:
				if (Dest >= 0)
				{
					if (Src >= 0 && Regs[Src].bKnown)
					{
						const uint64_t G     = Utils::Memory::WrapAddress(Regs[Src].Value + Insn.Value);
						Regs[Dest].Value     = G;
						Regs[Dest].bKnown    = true;
						Regs[Dest].bPageBase = false;
						if (AcceptTarget(G))
						{
							Out.Record(G, EAccessKind::AddressTaken, Addr);
							PushGlobal(G, Index);
						}
					}
					else
					{
						Regs[Dest].bKnown = false;
					}
				}
				break;

			case NormalizedInsn::EKind::Load:
			case NormalizedInsn::EKind::Store:
			{
				const bool bLoad = (Insn.Kind == NormalizedInsn::EKind::Load);
				bool bPropagated = false;

				if (Src >= 0 && Regs[Src].bKnown)
				{
					// Value is a constant addend folded into the address that is *not*
					// a field displacement - ARM32's `LDR Rd,[PC,Rm]` puts the PC
					// there, since the base register the tracker follows is Rm. It is 0
					// for every ordinary load, and Offset alone is what gets recorded
					// as the struct offset.
					const uint64_t G = Utils::Memory::WrapAddress(Regs[Src].Value + Insn.Value + static_cast<uint64_t>(Insn.Offset));

					// A displacement that completes a page-granular base forms the
					// address rather than reaching a field within one, so it is no
					// evidence about the object's layout and is not recorded as an
					// offset. Recording it would describe a page offset as a struct
					// member; recording zero instead would claim the address is named
					// as a base, which a page completion does not establish either.
					const bool bFieldOffset = !Regs[Src].bPageBase;
					if (AcceptTarget(G))
					{
						Out.Record(G, bLoad ? EAccessKind::Load : EAccessKind::Store, Addr, Insn.Offset, Insn.AccessWidth, bFieldOffset);
						PushGlobal(G, Index);
					}

					// Indirect resolution: a pointer-width load from a relocated slot
					// yields another image address. Following it is what reaches the
					// dominant real form: a base, then a load through a GOT slot,
					// then the access.
					if (Options.FollowIndirect && bLoad && Dest >= 0 &&
					    Insn.AccessWidth == sizeof(uintptr_t))
					{
						// uintptr_t, not uint64_t: this is the memory interface's own
						// address type, and the two differ in the 32-bit build.
						uintptr_t Slot = 0;
						if (Memory->ReadRelocationPointer(static_cast<uintptr_t>(G), Slot) &&
						    Module_.FindAddressRegion(Slot) != nullptr)
						{
							const uint64_t Pointee = static_cast<uint64_t>(Slot);
							Regs[Dest].Value       = Pointee;
							Regs[Dest].bKnown      = true;
							Regs[Dest].bPageBase   = false;
							bPropagated            = true;

							// Record the pointee, not just the slot. Reading a pointer out
							// of a relocated slot names the object it points at, and that
							// object is frequently the container the target is a member of.
							//
							// Width is deliberately 0: this site observes the container's
							// address, it does not read a field of it, so it must not count
							// towards the pointer-width totals the structure verifier uses
							// to decide whether a header field is hot.
							// No offset recorded: reading a pointer to an object is not
							// reading its field 0. Claiming displacement 0 here would make
							// every indirectly-referenced global look like a struct base,
							// which breaks the name table's "exactly one candidate
							// verifies" rule.
							if (AcceptTarget(Pointee))
							{
								Out.Record(Pointee, EAccessKind::IndirectBase, Addr,
								           /*Offset=*/0,
								           /*AccessWidth=*/0,
								           /*bRecordOffset=*/false);
								PushGlobal(Pointee, Index);
							}
						}
					}
				}

				// An unresolved load leaves unknown data in its destination.
				if (bLoad && Dest >= 0 && !bPropagated)
					Regs[Dest].bKnown = false;

				// A pre/post-indexed access moves its own base. Keeping the old value
				// would name addresses the program never computes, which is the exact
				// shape of a confident wrong answer.
				if (Insn.bWritesBackBase && Src >= 0)
					Regs[Src].bKnown = false;
				break;
			}

			case NormalizedInsn::EKind::MoveImm:
				if (Dest >= 0)
				{
					Imms[Dest] = Insn.bComposes ? (Imms[Dest] | Insn.Value) : Insn.Value;

					// A composed immediate is an address on the targets that build
					// them this way, so it wraps like one.
					const uint64_t V = Utils::Memory::WrapAddress(Imms[Dest]);
					if (Insn.bAddressLike)
					{
						// Targets that build addresses from immediate pairs (ARM32
						// MOVW/MOVT) promote the composed value to a base.
						if (Module_.FindAddressRegion(V))
						{
							Regs[Dest].Value     = V;
							Regs[Dest].bKnown    = true;
							Regs[Dest].bPageBase = false;
							break;
						}
					}
					else if (V != 0 && V <= 0xFFFFFFFFull)
					{
						PushConst(static_cast<uint32_t>(V), Index);
					}
					Regs[Dest].bKnown = false;
				}
				break;

			case NormalizedInsn::EKind::MoveReg:
				// A copy carries the tracked value with it.
				if (Dest >= 0)
				{
					if (Src >= 0 && Regs[Src].bKnown)
					{
						Regs[Dest].Value     = Regs[Src].Value;
						Regs[Dest].bKnown    = true;
						Regs[Dest].bPageBase = Regs[Src].bPageBase;
					}
					else
					{
						Regs[Dest].bKnown = false;
					}
				}
				break;

			case NormalizedInsn::EKind::Other:
			default:
				if (Dest >= 0)
					Regs[Dest].bKnown = false;
				break;
			}

			Cursor += Advance;
			++Index;
		}
	}

} // namespace UEAnalyzerKitty
