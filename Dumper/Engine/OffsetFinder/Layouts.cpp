#include "Layouts.h"

#include "DecryptCallbacks.h"

#include <algorithm>
#include <cstring>
#include <functional>
#include <string_view>

#include "../../Memory/IMemory.h"
#include "../../Settings.h"
#include "../../Utils/Logger.h"

#include "../Unreal/ObjectArray.h"

namespace LayoutDetection
{
	namespace
	{

		bool IsReadable(uintptr_t Address, size_t Size = sizeof(void*))
		{
			return Address != 0 && MD7::Globals::GMemory && MD7::Globals::GMemory->IsAddressReadable(Address, Size);
		}

		template <typename T>
		bool SafeRead(uintptr_t Address, T& Out)
		{
			if (!IsReadable(Address, sizeof(T)))
				return false;

			Out = MD7::Globals::GMemory->Read<T>(Address);
			return true;
		}

		/*
		 * SafeRead followed by the field's decrypt hook. Kept as one call so the range checks
		 * that normally sit alongside the read can stay in the same expression.
		 */
		template <typename T, typename FnT>
		bool SafeReadDecrypted(uintptr_t Address, T& Out, const FnT& DecryptFn)
		{
			if (!SafeRead(Address, Out))
				return false;

			Out = DecryptFn({.Address = Address, .RawValue = Out});
			return true;
		}

		bool ReadBlock(uintptr_t Address, std::vector<uint8_t>& Out, size_t Len)
		{
			if (!IsReadable(Address, Len))
				return false;

			Out.assign(Len, 0);
			return MD7::Globals::GMemory->ReadBytes(Address, Out.data(), Len);
		}

		/*
		 * Reads as much as the mapping allows, bisecting to the exact boundary on failure.
		 *
		 * A struct near the end of its region cannot satisfy a large fixed read even though
		 * its early bytes are fine, and a hard failure there silently skips whatever was
		 * being searched for. Returns the number of bytes actually read.
		 */
		size_t ReadBlockBestEffort(uintptr_t Address, std::vector<uint8_t>& Out, size_t MaxLen)
		{
			if (ReadBlock(Address, Out, MaxLen))
				return MaxLen;

			// Halving discards up to half of what is actually mapped, which can drop a field
			// sitting just past the truncation point: a struct 0x510 bytes from the end of its
			// mapping yields 0x400 bytes, hiding a counter at +0x400 by four bytes. Readability
			// is a prefix property, so the exact boundary can be bisected instead.
			size_t Good = 0;
			size_t Bad  = MaxLen;

			while (Bad - Good > 1)
			{
				const size_t Mid = Good + (Bad - Good) / 2;

				if (IsReadable(Address, Mid))
					Good = Mid;
				else
					Bad = Mid;
			}

			if (Good < sizeof(uintptr_t) || !ReadBlock(Address, Out, Good))
			{
				Out.clear();
				return 0;
			}

			return Good;
		}

		uintptr_t PeekPtr(const std::vector<uint8_t>& Block, size_t Offset)
		{
			if (Offset + sizeof(uintptr_t) > Block.size())
				return 0;

			uintptr_t Value = 0;
			memcpy(&Value, Block.data() + Offset, sizeof(uintptr_t));
			return Value;
		}

		int32 PeekInt32(const std::vector<uint8_t>& Block, size_t Offset)
		{
			if (Offset + sizeof(int32) > Block.size())
				return 0;

			int32 Value = 0;
			memcpy(&Value, Block.data() + Offset, sizeof(int32));
			return Value;
		}

		uint32 PeekUInt32(const std::vector<uint8_t>& Block, size_t Offset)
		{
			if (Offset + sizeof(uint32) > Block.size())
				return 0;

			uint32 Value = 0;
			memcpy(&Value, Block.data() + Offset, sizeof(uint32));
			return Value;
		}

		/*
		 * Gated on a walkable vtable rather than on the value merely looking like a pointer:
		 * an FUObjectItem's Flags/ClusterRootIndex pair reads as a large aligned value whenever
		 * ClusterRootIndex is non-zero, and treating that as an object slot collapses the
		 * detected stride to 8 and loses the real layout.
		 */
		bool IsLikelyUObject(uintptr_t Ptr)
		{
			uintptr_t VTable = 0;
			if (!SafeRead(Ptr, VTable) || !IsReadable(VTable))
				return false;

			uintptr_t FirstVFunc = 0;
			return SafeRead(VTable, FirstVFunc) && FirstVFunc != 0;
		}

		/*
		 * Strict ASCII. Used only as a heuristic when judging whether raw bytes look like a
		 * name at all; it is the wrong test for validating a real one, since asset names are
		 * routinely CJK and arrive as UTF-8 bytes above 0x7E.
		 */
		bool IsPrintableAscii(std::string_view Str)
		{
			if (Str.empty() || Str.size() > static_cast<size_t>(kMaxNameLen))
				return false;

			for (unsigned char Ch : Str)
			{
				if (Ch < 0x20 || Ch > 0x7E)
					return false;
			}

			return true;
		}

		/// @brief Accepts any name that carries no control characters, including non-ASCII.
		bool IsPlausibleNameText(std::string_view Str)
		{
			if (Str.empty() || Str.size() > static_cast<size_t>(kMaxNameLen))
				return false;

			for (unsigned char Ch : Str)
			{
				if (Ch < 0x20 && Ch != '\n' && Ch != '\r' && Ch != '\t')
					return false;
			}

			return true;
		}

		struct FPointerRun
		{
			int32 Offset = 0;
			int32 Count  = 0;
		};

		/*
		 * Root is the address Block was read from, so a decrypted value can be produced for each
		 * candidate offset. Without that an encrypted field never passes the filters below and the
		 * offset is never even considered.
		 */
		template <typename FnT>
		std::vector<int32> CollectPointerCandidates(uintptr_t Root, const std::vector<uint8_t>& Block, const FnT& DecryptFn)
		{
			std::vector<int32> Result;
			for (size_t Offset = 0; Offset + sizeof(void*) <= Block.size(); Offset += sizeof(void*))
			{
				if (IsReadable(DecryptFn({.Address = Root + Offset, .RawValue = PeekPtr(Block, Offset)})))
					Result.push_back(static_cast<int32>(Offset));
			}
			return Result;
		}

		template <typename FnT>
		std::vector<int32> CollectInt32Candidates(uintptr_t Root, const std::vector<uint8_t>& Block, int32 Min, int32 Max, const FnT& DecryptFn)
		{
			std::vector<int32> Result;
			for (size_t Offset = 0; Offset + sizeof(int32) <= Block.size(); Offset += sizeof(int32))
			{
				const int32 Value = DecryptFn({.Address = Root + Offset, .RawValue = PeekInt32(Block, Offset)});
				if (Value >= Min && Value <= Max)
					Result.push_back(static_cast<int32>(Offset));
			}
			return Result;
		}

		/*
		 * A run is normally a stretch of slots whose raw values are readable pointers.
		 * A game may store block 0 encrypted, so its raw value is not a pointer at all
		 * and no run ever begins there; the array is then either invisible or, when
		 * unrelated pointers sit in front of it, folded into a run that starts too
		 * early. The chunk hook exposes the decrypted view, so each slot is also probed
		 * as a would-be block 0 and a run grown from it.
		 *
		 * Only a slot the decryption actually rewrites into a readable address is added,
		 * so a hook that leaves chunks untouched - the default for games without chunk
		 * encryption - contributes nothing and leaves the raw scan's result unchanged.
		 */
		std::vector<FPointerRun> CollectPointerRuns(const std::vector<uint8_t>& Block)
		{
			std::vector<FPointerRun> Result;

			size_t Offset = 0;
			while (Offset + sizeof(void*) <= Block.size())
			{
				if (!IsReadable(PeekPtr(Block, Offset)))
				{
					Offset += sizeof(void*);
					continue;
				}

				FPointerRun Run;
				Run.Offset = static_cast<int32>(Offset);
				while (Offset + sizeof(void*) <= Block.size() && IsReadable(PeekPtr(Block, Offset)))
				{
					Run.Count++;
					Offset += sizeof(void*);
				}
				Result.push_back(Run);
			}

			for (size_t Start = 0; Start + sizeof(void*) <= Block.size(); Start += sizeof(void*))
			{
				const uintptr_t Raw = PeekPtr(Block, Start);

				const uintptr_t Decrypted = MD7::Globals::GDecryptCallbacks.NameStorage.Chunk({.Address = Raw, .Index = 0, .RawValue = Raw});

				if (Decrypted == Raw || !IsReadable(Decrypted))
					continue;

				FPointerRun Run;
				Run.Offset = static_cast<int32>(Start);

				for (size_t Probe = Start; Probe + sizeof(void*) <= Block.size(); Probe += sizeof(void*))
				{
					const uintptr_t ProbeRaw = PeekPtr(Block, Probe);
					const int32 ProbeIdx     = static_cast<int32>((Probe - Start) / sizeof(void*));
					const uintptr_t Value    = MD7::Globals::GDecryptCallbacks.NameStorage.Chunk({.Address = ProbeRaw, .Index = ProbeIdx, .RawValue = ProbeRaw});

					if (!IsReadable(Value))
						break;

					Run.Count++;
				}

				const auto Existing = std::find_if(Result.begin(), Result.end(), [&](const FPointerRun& Other)
				{ return Other.Offset == Run.Offset; });

				if (Existing == Result.end())
					Result.push_back(Run);
				else
					Existing->Count = std::max(Existing->Count, Run.Count);
			}

			return Result;
		}

		/*
		 * Bonus scoring only. These names are recognized wherever they happen to appear;
		 * their indices are never required, because a game may reorder or obfuscate every
		 * name after index 0.
		 */
		int32 CountKnownNameHits(const std::vector<std::string>& Names)
		{
			static constexpr const char* kKnownNames[] = {
			    "None", "ByteProperty", "IntProperty", "BoolProperty", "FloatProperty", "NameProperty", "StrProperty", "TextProperty", "StructProperty", "ObjectProperty", "ClassProperty", "ArrayProperty", "MapProperty", "Class", "Package", "Function", "Object", "Field", "Struct", "Enum", "Core", "CoreUObject", "/Script/CoreUObject"};

			int32 Hits = 0;
			for (const std::string& Name : Names)
			{
				for (const char* Known : kKnownNames)
				{
					if (Name == Known)
					{
						Hits++;
						break;
					}
				}
			}
			return Hits;
		}

		struct FItemLayout
		{
			int32 ObjectOffset = -1;
			int32 ItemSize     = -1;
			int32 IndexOffset  = -1;

			// Which layout's hook applies is only known by the caller that builds this, so the
			// hook travels with the layout rather than being chosen inside ReadObjectAt.
			FDecryptFn<uintptr_t> DecryptObject;

			bool IsValid() const { return ObjectOffset != -1 && ItemSize > 0 && IndexOffset != -1; }
		};

		uintptr_t ReadObjectAt(uintptr_t ItemAddr, const FItemLayout& Item)
		{
			if (ItemAddr == 0 || Item.ObjectOffset < 0)
				return 0;

			const uintptr_t ObjectAddr = ItemAddr + Item.ObjectOffset;

			uintptr_t Ptr = 0;
			if (!SafeRead(ObjectAddr, Ptr))
				return 0;

			if (Item.DecryptObject)
				Ptr = Item.DecryptObject({.Address = ObjectAddr, .RawValue = Ptr});

			return Ptr;
		}

		/*
		 * A slot reporting the index it occupies is the strongest signal the detector has, so it
		 * has to survive encryption. A hook may ignore the value entirely and decode from the
		 * field's own address - one shipped cipher combines three int32s starting there - which
		 * is why the raw read is never conclusive by itself.
		 */
		bool ReadObjectIndex(uintptr_t ObjAddr, int32 IndexOffset, int32& OutIndex)
		{
			if (ObjAddr == 0 || IndexOffset < 0)
				return false;

			return SafeReadDecrypted(ObjAddr + IndexOffset, OutIndex, MD7::Globals::GDecryptCallbacks.UObject.Index);
		}

		std::string ReadDecryptedName(uintptr_t StringAddr, int32 NameLen)
		{
			if (NameLen <= 0 || NameLen > kMaxNameLen)
				return {};

			// Legacy array entries carry no length, so callers pass the cap. Shrink to what is
			// mapped rather than failing: a short name at the end of a region would otherwise
			// read as unreadable and reject an otherwise correct layout.
			int32 Readable = NameLen;
			while (Readable > 0 && !IsReadable(StringAddr, static_cast<size_t>(Readable)))
				Readable /= 2;

			if (Readable <= 0)
				return {};

			std::string Str = MD7::Globals::GDecryptCallbacks.String.UTF8(StringAddr, Readable);
			if (Str.empty())
				return {};

			return Str;
		}

		/*
		 * Wide entries carry no ASCII signal, so this only establishes that one decodes at all.
		 * The engine's TCHAR width is measured before names detection runs, so the right decoder
		 * is known here - reading a UTF-32 target as UTF-16 would check half the bytes.
		 */
		bool WideNameDecodes(uintptr_t StringAddr, int32 NameLen)
		{
			if (NameLen <= 0 || NameLen > kMaxNameLen)
				return false;

			if (InternalSettings::bUseChar16String)
			{
				if (!IsReadable(StringAddr, static_cast<size_t>(NameLen) * sizeof(char16_t)))
					return false;

				return !MD7::Globals::GDecryptCallbacks.String.UTF16(StringAddr, NameLen).empty();
			}

			if (!IsReadable(StringAddr, static_cast<size_t>(NameLen) * sizeof(char32_t)))
				return false;

			return !MD7::Globals::GDecryptCallbacks.String.UTF32(StringAddr, NameLen).empty();
		}

		/*
		 * Cheap "does this look like a name" used by BlocksBit voting. The characters go through
		 * the decryptor first; reading the raw bytes would score every candidate zero on an
		 * obfuscated game and silently fall back to the default BlocksBit.
		 */
		bool LooksLikePrintableNameAt(uintptr_t StringAddr, int32 NameLen)
		{
			const int32 CheckLen  = std::min(NameLen, static_cast<int32>(sizeof(uint64)));
			const std::string Str = ReadDecryptedName(StringAddr, CheckLen);

			return static_cast<int32>(Str.size()) == CheckLen && IsPrintableAscii(Str);
		}

		// Resolves the address of item Index for a given stride. Fixed and chunked arrays
		// differ only in this step, so every validator below is shared between them.
		using FItemAddrFn = std::function<uintptr_t(int32 Index, int32 ItemSize)>;

		uintptr_t GetFixedItemAddr(uintptr_t ItemsBase, int32 ItemSize, int32 Index)
		{
			return ItemsBase + static_cast<uintptr_t>(Index) * static_cast<uintptr_t>(ItemSize);
		}

		uintptr_t GetChunkedItemAddr(uintptr_t ChunksBase, int32 ElementsPerChunk, int32 ItemSize, int32 Index)
		{
			if (ElementsPerChunk <= 0)
				return 0;

			const int32 ChunkIndex   = Index / ElementsPerChunk;
			const int32 IndexInChunk = Index % ElementsPerChunk;

			const uintptr_t ChunkSlot = ChunksBase + static_cast<uintptr_t>(ChunkIndex) * kPtrSize;

			uintptr_t ChunkAddr = 0;
			if (!SafeRead(ChunkSlot, ChunkAddr))
				return 0;

			ChunkAddr = MD7::Globals::GDecryptCallbacks.ChunkedObjects.Chunk({.Address = ChunkSlot, .Index = ChunkIndex, .RawValue = ChunkAddr});
			if (!IsReadable(ChunkAddr))
				return 0;

			return ChunkAddr + static_cast<uintptr_t>(IndexInChunk) * static_cast<uintptr_t>(ItemSize);
		}

		/*
		 * Confirms a fully specified item layout by requiring every sampled slot to hold a
		 * real UObject that reports its own slot index. A wrong stride misaligns every
		 * sample, so this rejects almost everything that is not the genuine layout.
		 *
		 * Deliberately does not probe the slot past NumObjects: the game can populate that
		 * slot between the count read and the probe, which made the previous implementation
		 * reject correct layouts at random.
		 */
		bool VerifyItemLayout(const FItemAddrFn& AddrFn, int32 MaxIndex, FItemLayout* InOut)
		{
			uintptr_t SampleObjects[kItemSampleCount] = {};
			int32 SampleIndices[kItemSampleCount]     = {};
			int32 SampleCount                         = 0;

			for (int32 i = 0; i < kItemSampleCount; i++)
			{
				const int32 Index = kItemSampleIndices[i];
				if (MaxIndex > 0 && Index >= MaxIndex)
					break;

				// A wrong stride misaligns from the very first sample, so running out of
				// objects late is a small array rather than a bad candidate.
				const uintptr_t ObjAddr = ReadObjectAt(AddrFn(Index, InOut->ItemSize), *InOut);
				if (!IsLikelyUObject(ObjAddr))
					break;

				SampleObjects[SampleCount] = ObjAddr;
				SampleIndices[SampleCount] = Index;
				SampleCount++;
			}

			if (SampleCount < kIndexConsistencyCount)
				return false;

			std::vector<uint8_t> ObjectBlocks[kItemSampleCount];
			for (int32 i = 0; i < SampleCount; i++)
			{
				if (!ReadBlock(SampleObjects[i], ObjectBlocks[i], static_cast<size_t>(kMaxIndexScan)))
					return false;
			}

			for (int32 Offset = 0; Offset + static_cast<int32>(sizeof(int32)) <= kMaxIndexScan; Offset += sizeof(int32))
			{
				bool bAllMatch = true;
				for (int32 i = 0; i < SampleCount; i++)
				{
					// The block already holds the stored value, so an unencrypted target costs no
					// extra reads here; only a hook that decodes from the address issues its own.
					const int32 Stored   = PeekInt32(ObjectBlocks[i], static_cast<size_t>(Offset));
					const int32 Reported = MD7::Globals::GDecryptCallbacks.UObject.Index({.Address = SampleObjects[i] + Offset, .RawValue = Stored});

					if (Reported != SampleIndices[i])
					{
						bAllMatch = false;
						break;
					}
				}

				if (bAllMatch)
				{
					InOut->IndexOffset = Offset;
					return true;
				}
			}

			return false;
		}

		/*
		 * Recovers the FUObjectItem shape from the item block alone. Every
		 * (ObjectOffset, ItemSize) pair derivable from qualifying slots is tried, so a
		 * single bad guess cannot sink the probe.
		 */
		bool DiscoverItemLayout(uintptr_t FirstItemBase, const FItemAddrFn& AddrFn, int32 MaxIndex, FItemLayout* Out)
		{
			std::vector<uint8_t> Block;
			if (!Out || !ReadBlock(FirstItemBase, Block, static_cast<size_t>(kItemReadSize)))
				return false;

			// Decrypted first: an encrypted Object field's raw bytes never look like a
			// pointer, so a candidate offset would never be considered without this.
			auto DecryptedObjectAt = [&](int32 Offset) -> uintptr_t
			{
				const uintptr_t Raw = PeekPtr(Block, static_cast<size_t>(Offset));
				return Out->DecryptObject ? Out->DecryptObject({.Address = FirstItemBase + Offset, .RawValue = Raw}) : Raw;
			};

			std::vector<int32> ObjectOffsets;
			for (int32 Offset = 0; Offset + kPtrSize <= kMaxObjectSlotScan; Offset += sizeof(int32))
			{
				if (IsLikelyUObject(DecryptedObjectAt(Offset)))
					ObjectOffsets.push_back(Offset);
			}

			if (ObjectOffsets.empty())
				return false;

			for (int32 ObjectOffset : ObjectOffsets)
			{
				for (int32 ItemSize = kPtrSize; ItemSize <= kMaxItemStride; ItemSize += sizeof(int32))
				{
					// Item 1's object pointer must sit exactly one stride along.
					const int32 NextSlot = ObjectOffset + ItemSize;
					if (NextSlot + kPtrSize > kItemReadSize)
						break;

					if (!IsLikelyUObject(DecryptedObjectAt(NextSlot)))
						continue;

					FItemLayout Candidate;
					Candidate.ObjectOffset  = ObjectOffset;
					Candidate.ItemSize      = ItemSize;
					Candidate.DecryptObject = Out->DecryptObject;

					if (VerifyItemLayout(AddrFn, MaxIndex, &Candidate))
					{
						*Out = Candidate;
						return true;
					}
				}
			}

			return false;
		}

		// Fraction of sampled slots that hold a UObject reporting its own index. Live
		// objects are destroyed over time, so a real array is dense but never perfect.
		double ScoreObjectSamples(const FItemAddrFn& AddrFn, const FItemLayout& Item, int32 Num, int32 MaxSamples, int32* OutTested, int32* OutValid)
		{
			const int32 Step = std::max(1, Num / std::max(1, MaxSamples));

			int32 Tested = 0;
			int32 Valid  = 0;

			for (int32 Index = 0; Index < Num && Tested < MaxSamples; Index += Step)
			{
				Tested++;

				const uintptr_t ObjAddr = ReadObjectAt(AddrFn(Index, Item.ItemSize), Item);
				if (!IsLikelyUObject(ObjAddr))
					continue;

				int32 Reported = 0;
				if (ReadObjectIndex(ObjAddr, Item.IndexOffset, Reported) && Reported == Index)
					Valid++;
			}

			if (OutTested)
				*OutTested = Tested;
			if (OutValid)
				*OutValid = Valid;

			return Tested > 0 ? static_cast<double>(Valid) / static_cast<double>(Tested) : 0.0;
		}

		// Same idea as ScoreObjectSamples, but only checks the window right below Num.
		// NumElements tracks the highest index ever used, not how many objects are still
		// alive, so a game that streams levels in and out can be mostly empty in the
		// middle of its range while still dense near the count it actually claims.
		double ScoreBoundaryDensity(const FItemAddrFn& AddrFn, const FItemLayout& Item, int32 Num, int32 WindowSize, int32 MaxSamples, int32* OutTested, int32* OutValid)
		{
			const int32 LowIndex = std::max(0, Num - WindowSize);
			const int32 Span     = Num - LowIndex;
			const int32 Step     = std::max(1, Span / std::max(1, MaxSamples));

			int32 Tested = 0;
			int32 Valid  = 0;

			for (int32 Index = LowIndex; Index < Num && Tested < MaxSamples; Index += Step)
			{
				Tested++;

				const uintptr_t ObjAddr = ReadObjectAt(AddrFn(Index, Item.ItemSize), Item);
				if (!IsLikelyUObject(ObjAddr))
					continue;

				int32 Reported = 0;
				if (ReadObjectIndex(ObjAddr, Item.IndexOffset, Reported) && Reported == Index)
					Valid++;
			}

			if (OutTested)
				*OutTested = Tested;
			if (OutValid)
				*OutValid = Valid;

			return Tested > 0 ? static_cast<double>(Valid) / static_cast<double>(Tested) : 0.0;
		}

		// Highest index that actually holds a live object, scanned across every readable
		// chunk. NumElements can't be smaller than this - a candidate below it is simply
		// wrong, no density check needed. Computed once per Objects pointer and reused for
		// every count candidate at that pointer.
		int32 FindObservedMaxValidIndex(const FItemAddrFn& AddrFn, const FItemLayout& Item, int32 CapIndex, int32 MaxSamples)
		{
			if (CapIndex <= 0)
				return -1;

			const int32 Step = std::max(1, CapIndex / std::max(1, MaxSamples));

			int32 MaxValidIndex = -1;
			for (int32 Index = 0; Index < CapIndex; Index += Step)
			{
				const uintptr_t ObjAddr = ReadObjectAt(AddrFn(Index, Item.ItemSize), Item);
				if (!IsLikelyUObject(ObjAddr))
					continue;

				int32 Reported = 0;
				if (ReadObjectIndex(ObjAddr, Item.IndexOffset, Reported) && Reported == Index && Index > MaxValidIndex)
					MaxValidIndex = Index;
			}

			return MaxValidIndex;
		}

		/*
		 * Density below a candidate count proves nothing on its own: every count smaller than
		 * the real one is also fully populated, which is why an unfiltered scan reports many
		 * different offsets at 100%. The real count is the point where population stops, so
		 * this measures what lies past it.
		 *
		 * Probing starts kCountSlack entries beyond the candidate. The array only ever grows,
		 * so that margin removes the read-count-then-probe race that made the previous
		 * boundary check reject correct layouts at random.
		 */
		double MeasurePastCountPopulation(const FItemAddrFn& AddrFn, const FItemLayout& Item, int32 Num)
		{
			int32 Tested    = 0;
			int32 Populated = 0;

			for (int32 i = 0; i < kPastProbeCount; i++)
			{
				const int64 Index = static_cast<int64>(Num) + kCountSlack + static_cast<int64>(i) * kPastProbeStep;
				if (Index > kMaxObjectCount)
					break;

				Tested++;

				const uintptr_t ObjAddr = ReadObjectAt(AddrFn(static_cast<int32>(Index), Item.ItemSize), Item);
				if (!IsLikelyUObject(ObjAddr))
					continue;

				// Only a genuinely live slot reports the index it occupies; unmapped chunk
				// tables and stale pointers can satisfy the vtable check but never this.
				int32 Reported = 0;
				if (ReadObjectIndex(ObjAddr, Item.IndexOffset, Reported) && Reported == static_cast<int32>(Index))
					Populated++;
			}

			return Tested > 0 ? static_cast<double>(Populated) / static_cast<double>(Tested) : 0.0;
		}

		/*
		 * Used when chunk 1's first slot is empty, as it is once its objects have been freed.
		 *
		 * Chunk 0's leading run of objects that report their own slot proves the chunk holds at
		 * least that many slots, so every later chunk can be searched up to that bound without
		 * reading past its end. Any live object there at slot i of chunk c, reporting index R,
		 * gives ElementsPerChunk = (R - i) / c. Returns 0 if no such object is found.
		 */
		int32 SearchElementsPerChunk(uintptr_t ChunksBase, int32 ChunkCount, const FItemLayout& Item)
		{
			uintptr_t FirstChunk = 0;
			if (!SafeRead(ChunksBase, FirstChunk))
				return 0;

			FirstChunk = MD7::Globals::GDecryptCallbacks.ChunkedObjects.Chunk({.Address = ChunksBase, .Index = 0, .RawValue = FirstChunk});

			int32 Bound = 0;
			while (Bound < kMaxElementsPerChunk)
			{
				const uintptr_t Object = ReadObjectAt(GetFixedItemAddr(FirstChunk, Item.ItemSize, Bound), Item);

				int32 Reported = 0;
				if (!IsLikelyUObject(Object) || !ReadObjectIndex(Object, Item.IndexOffset, Reported) || Reported != Bound)
					break;

				Bound++;
			}

			// Every chunk holds at least the minimum, whatever chunk 0 showed.
			Bound = std::max(Bound, kMinElementsPerChunk);

			for (int32 Chunk = 1; Chunk < ChunkCount; Chunk++)
			{
				const uintptr_t ChunkSlot = ChunksBase + static_cast<uintptr_t>(Chunk) * kPtrSize;

				uintptr_t ChunkAddr = 0;
				if (!SafeRead(ChunkSlot, ChunkAddr))
					continue;

				ChunkAddr = MD7::Globals::GDecryptCallbacks.ChunkedObjects.Chunk({.Address = ChunkSlot, .Index = Chunk, .RawValue = ChunkAddr});
				if (!IsReadable(ChunkAddr))
					continue;

				for (int32 Slot = 0; Slot < Bound; Slot++)
				{
					const uintptr_t Object = ReadObjectAt(GetFixedItemAddr(ChunkAddr, Item.ItemSize, Slot), Item);
					if (!IsLikelyUObject(Object))
						continue;

					int32 Reported = 0;
					if (!ReadObjectIndex(Object, Item.IndexOffset, Reported))
						continue;

					const int64 Span = static_cast<int64>(Reported) - Slot;
					if (Span <= 0 || Span % Chunk != 0)
						continue;

					const int64 ElementsPerChunk = Span / Chunk;
					if (ElementsPerChunk >= Bound && ElementsPerChunk <= kMaxElementsPerChunk)
						return static_cast<int32>(ElementsPerChunk);
				}
			}

			return 0;
		}

		/*
		 * Preferred source: the first object of chunk 1 reports index ElementsPerChunk by
		 * definition, which reads the stride straight out of live data.
		 *
		 * With a single allocated chunk that observation is impossible, so the stride is
		 * derived from the capacity pair instead - MaxElements == MaxChunks * ElementsPerChunk
		 * - by looking for two header int32s that divide to a plausible power-of-two chunk
		 * size. Only if that also fails is the conventional default used.
		 */
		int32 DiscoverElementsPerChunk(uintptr_t Root, uintptr_t ChunksBase, int32 ChunkCount, const FItemLayout& Item, const std::vector<uint8_t>& Header, int32 ObjectsOffset)
		{
			if (ChunkCount >= 2)
			{
				uintptr_t SecondChunk = 0;
				if (SafeRead(ChunksBase + kPtrSize, SecondChunk))
					SecondChunk = MD7::Globals::GDecryptCallbacks.ChunkedObjects.Chunk({.Address = ChunksBase + kPtrSize, .Index = 1, .RawValue = SecondChunk});

				if (IsReadable(SecondChunk))
				{
					const uintptr_t FirstObject = ReadObjectAt(SecondChunk, Item);

					int32 Observed = 0;
					if (IsLikelyUObject(FirstObject) && ReadObjectIndex(FirstObject, Item.IndexOffset, Observed) &&
					    Observed >= kMinElementsPerChunk && Observed <= kMaxElementsPerChunk)
						return Observed;
				}

				const int32 Searched = SearchElementsPerChunk(ChunksBase, ChunkCount, Item);
				if (Searched != 0)
					return Searched;
			}

			auto Overlaps = [ObjectsOffset](size_t Offset) -> bool
			{
				const int32 Value = static_cast<int32>(Offset);
				return Value >= ObjectsOffset && Value < ObjectsOffset + kPtrSize;
			};

			for (size_t CapOffset = 0; CapOffset + sizeof(int32) <= Header.size(); CapOffset += sizeof(int32))
			{
				if (Overlaps(CapOffset))
					continue;

				const int32 MaxElements = MD7::Globals::GDecryptCallbacks.ChunkedObjects.MaxElements({.Address = Root + CapOffset, .RawValue = PeekInt32(Header, CapOffset)});
				if (MaxElements < kMinElementsPerChunk || MaxElements > kMaxObjectCapacity)
					continue;

				for (size_t ChunkOffset = 0; ChunkOffset + sizeof(int32) <= Header.size(); ChunkOffset += sizeof(int32))
				{
					if (ChunkOffset == CapOffset || Overlaps(ChunkOffset))
						continue;

					const int32 MaxChunks = MD7::Globals::GDecryptCallbacks.ChunkedObjects.MaxChunks({.Address = Root + ChunkOffset, .RawValue = PeekInt32(Header, ChunkOffset)});
					if (MaxChunks <= 0 || MaxChunks > kMaxChunkScan * kMaxChunkScan)
						continue;

					if (MaxElements % MaxChunks != 0)
						continue;

					const int32 Derived = MaxElements / MaxChunks;
					if (Derived < kMinElementsPerChunk || Derived > kMaxElementsPerChunk)
						continue;

					// Engine chunk sizes are powers of two; requiring it rejects the many
					// coincidental divisions a header full of counters would otherwise offer.
					if ((Derived & (Derived - 1)) != 0)
						continue;

					return Derived;
				}
			}

			return kDefaultElementsPerChunk;
		}

		// DecryptChunkFn defaults to empty, which keeps this identical to a plain readability
		// probe for any profile that doesn't encrypt its chunk pointers.
		int32 CountReadableChunkPointers(uintptr_t ChunksBase, const FDecryptIndexedFn<uintptr_t>& DecryptChunkFn = {})
		{
			int32 Count = 0;
			for (int32 i = 0; i < kMaxChunkScan; i++)
			{
				const uintptr_t SlotAddr = ChunksBase + static_cast<uintptr_t>(i) * kPtrSize;

				uintptr_t ChunkAddr = 0;
				if (!SafeRead(SlotAddr, ChunkAddr))
					break;

				if (DecryptChunkFn)
					ChunkAddr = DecryptChunkFn({.Address = SlotAddr, .Index = i, .RawValue = ChunkAddr});

				if (!IsReadable(ChunkAddr))
					break;

				Count++;
			}
			return Count;
		}

		// Records why a candidate was discarded. Detection walks a large cross product, so
		// the list is capped; without this every rejection is a silent `continue` and a
		// failed run reports nothing but a bare confidence number.
		void Reject(std::vector<std::string>& Details, std::string Reason)
		{
			if (static_cast<int32>(Details.size()) < kMaxRejectReasons)
				Details.push_back(std::move(Reason));
			else if (static_cast<int32>(Details.size()) == kMaxRejectReasons)
				Details.push_back("Further rejections suppressed");
		}

		// ============================================================================
		//  Objects: hypotheses and scoring
		// ============================================================================

		struct FObjectsCandidate
		{
			std::unique_ptr<IObjectsLayout> Layout;
			double Confidence   = 0.0;
			EObjectsType Type   = EObjectsType::Array;
			int32 SamplesTested = 0;
			int32 SamplesValid  = 0;
			/// Offset-level description, for Debug.
			std::string Summary;
		};

		// The required relationships already hold by construction wherever this is reached,
		// so the optional capacity fields are a small bonus rather than a large penalty.
		double CombineObjectsScore(double SampleRatio, bool bHasOptionalCounts)
		{
			double Score = kWeightStructural + (kWeightSampleRatio + kWeightCrossValidate) * SampleRatio;

			if (bHasOptionalCounts)
				Score += kBonusKnownNames;

			return std::min(Score, 1.0);
		}

		/*
		 * Fixed hypothesis: an Objects pointer leading to contiguous FUObjectItem storage,
		 * plus an int32 pair satisfying 0 < NumObjects <= MaxObjects. Field order is never
		 * assumed - every readable pointer offset is crossed with every plausible int32.
		 */
		// Returns true when an item stride held across samples, meaning the candidate is
		// worth dumping even though it was ultimately rejected.
		bool EnumerateFixedCandidates(uintptr_t Root, const std::vector<uint8_t>& Header, const FObjectsOptions& Options, std::vector<FObjectsCandidate>& Out, std::vector<std::string>& Details)
		{
			bool bFoundItems                       = false;
			const std::vector<int32> PtrCandidates = CollectPointerCandidates(Root, Header, MD7::Globals::GDecryptCallbacks.FixedObjects.Objects);
			const std::vector<int32> IntCandidates = CollectInt32Candidates(Root, Header, kMinObjectCount, kMaxObjectCount, MD7::Globals::GDecryptCallbacks.FixedObjects.NumObjects);

			if (PtrCandidates.empty() || IntCandidates.empty())
			{
				Reject(Details, fmt::format("Fixed: root 0x{:X} offered {} pointer and {} int32 candidates", Root, PtrCandidates.size(), IntCandidates.size()));
				return false;
			}

			for (int32 ObjectsOffset : PtrCandidates)
			{
				const uintptr_t ItemsBase = MD7::Globals::GDecryptCallbacks.FixedObjects.Objects({.Address = Root + ObjectsOffset, .RawValue = PeekPtr(Header, static_cast<size_t>(ObjectsOffset))});

				FItemAddrFn AddrFn = [ItemsBase](int32 Index, int32 ItemSize) -> uintptr_t
				{
					return GetFixedItemAddr(ItemsBase, ItemSize, Index);
				};

				FItemLayout Item;
				Item.DecryptObject = MD7::Globals::GDecryptCallbacks.FixedObjects.FUObjectItem.Object;
				if (!DiscoverItemLayout(ItemsBase, AddrFn, 0, &Item))
				{
					Reject(Details, fmt::format("Fixed: Objects@+0x{:X} -> 0x{:X}, no item stride held across samples", ObjectsOffset, ItemsBase));
					continue;
				}

				bFoundItems = true;

				for (int32 NumOffset : IntCandidates)
				{
					// The count cannot overlap the pointer it describes.
					if (NumOffset >= ObjectsOffset && NumOffset < ObjectsOffset + kPtrSize)
						continue;

					const int32 Num = MD7::Globals::GDecryptCallbacks.FixedObjects.NumObjects({.Address = Root + NumOffset, .RawValue = PeekInt32(Header, static_cast<size_t>(NumOffset))});
					if (Num < kMinObjectCount || Num > kMaxObjectCount)
						continue;

					int32 Tested             = 0;
					int32 Valid              = 0;
					const double SampleRatio = ScoreObjectSamples(AddrFn, Item, Num, Options.MaxSamples, &Tested, &Valid);
					if (SampleRatio < Options.MinimumConfidence)
					{
						Reject(Details, fmt::format("Fixed: Objects@+0x{:X} Num@+0x{:X}={}, only {}/{} samples valid", ObjectsOffset, NumOffset, Num, Valid, Tested));
						continue;
					}

					const double PastRatio = MeasurePastCountPopulation(AddrFn, Item, Num);

					auto Layout                 = std::make_unique<FFixedUObjectArrayLayout>();
					Layout->Objects             = ObjectsOffset;
					Layout->NumObjects          = NumOffset;
					Layout->FUObjectItem.Object = Item.ObjectOffset;
					Layout->FUObjectItem.Size   = Item.ItemSize;

					// MaxObjects is optional evidence. It is searched over the raw header rather
					// than the live-count candidates, whose ceiling excludes real capacities.
					for (size_t MaxOffset = 0; MaxOffset + sizeof(int32) <= Header.size(); MaxOffset += sizeof(int32))
					{
						if (static_cast<int32>(MaxOffset) == NumOffset)
							continue;
						if (static_cast<int32>(MaxOffset) >= ObjectsOffset && static_cast<int32>(MaxOffset) < ObjectsOffset + kPtrSize)
							continue;

						const int32 Value = PeekInt32(Header, MaxOffset);
						if (Value >= Num && Value <= kMaxObjectCapacity)
						{
							Layout->MaxObjects = static_cast<int32>(MaxOffset);
							break;
						}
					}

					FObjectsCandidate Candidate;
					Candidate.Type          = EObjectsType::Array;
					Candidate.Confidence    = CombineObjectsScore(SampleRatio, Layout->MaxObjects != -1) * (1.0 - kPastCountPenalty * PastRatio);
					Candidate.SamplesTested = Tested;
					Candidate.SamplesValid  = Valid;
					Candidate.Summary       = fmt::format("Fixed: Objects@+0x{:X} Num@+0x{:X}={} Item(+0x{:X}, stride 0x{:X}), {}/{} samples valid, {:.0f}% tail populated",
					                                      ObjectsOffset,
					                                      NumOffset,
					                                      Num,
					                                      Item.ObjectOffset,
					                                      Item.ItemSize,
					                                      Valid,
					                                      Tested,
					                                      PastRatio * 100.0);
					Candidate.Layout        = std::move(Layout);
					Out.push_back(std::move(Candidate));
				}
			}

			return bFoundItems;
		}

		/*
		 * Chunked hypothesis: an Objects pointer leading to a run of chunk pointers.
		 * ElementsPerChunk is discovered from chunk 1's first object, never assumed.
		 */
		/// @copydoc EnumerateFixedCandidates
		bool EnumerateChunkedCandidates(uintptr_t Root, const std::vector<uint8_t>& Header, const FObjectsOptions& Options, std::vector<FObjectsCandidate>& Out, std::vector<std::string>& Details)
		{
			bool bFoundItems                       = false;
			const std::vector<int32> PtrCandidates = CollectPointerCandidates(Root, Header, MD7::Globals::GDecryptCallbacks.ChunkedObjects.Objects);
			const std::vector<int32> IntCandidates = CollectInt32Candidates(Root, Header, kMinObjectCount, kMaxObjectCount, MD7::Globals::GDecryptCallbacks.ChunkedObjects.NumElements);

			if (PtrCandidates.empty() || IntCandidates.empty())
			{
				Reject(Details, fmt::format("Chunked: root 0x{:X} offered {} pointer and {} int32 candidates", Root, PtrCandidates.size(), IntCandidates.size()));
				return false;
			}

			for (int32 ObjectsOffset : PtrCandidates)
			{
				const uintptr_t ChunksBase = MD7::Globals::GDecryptCallbacks.ChunkedObjects.Objects({.Address = Root + ObjectsOffset, .RawValue = PeekPtr(Header, static_cast<size_t>(ObjectsOffset))});

				const int32 ChunkCount = CountReadableChunkPointers(ChunksBase, MD7::Globals::GDecryptCallbacks.ChunkedObjects.Chunk);
				if (ChunkCount < kMinChunkPtrRun)
				{
					Reject(Details, fmt::format("Chunked: Objects@+0x{:X} -> 0x{:X}, only {} readable chunk pointers", ObjectsOffset, ChunksBase, ChunkCount));
					continue;
				}

				uintptr_t FirstChunk = 0;
				if (!SafeRead(ChunksBase, FirstChunk))
					continue;

				FirstChunk = MD7::Globals::GDecryptCallbacks.ChunkedObjects.Chunk({.Address = ChunksBase, .Index = 0, .RawValue = FirstChunk});
				if (!IsReadable(FirstChunk))
					continue;

				// Stride is recovered from chunk 0, where indices are still chunk-local.
				FItemAddrFn ProbeFn = [FirstChunk](int32 Index, int32 ItemSize) -> uintptr_t
				{
					return GetFixedItemAddr(FirstChunk, ItemSize, Index);
				};

				FItemLayout Item;
				Item.DecryptObject = MD7::Globals::GDecryptCallbacks.ChunkedObjects.FUObjectItem.Object;
				if (!DiscoverItemLayout(FirstChunk, ProbeFn, 0, &Item))
				{
					Reject(Details, fmt::format("Chunked: Objects@+0x{:X} chunk0 0x{:X}, no item stride held across samples", ObjectsOffset, FirstChunk));
					continue;
				}

				bFoundItems = true;

				const int32 ElementsPerChunk = DiscoverElementsPerChunk(Root, ChunksBase, ChunkCount, Item, Header, ObjectsOffset);
				if (ElementsPerChunk < kMinElementsPerChunk || ElementsPerChunk > kMaxElementsPerChunk)
				{
					Reject(Details, fmt::format("Chunked: Objects@+0x{:X}, ElementsPerChunk resolved to 0x{:X}, outside [0x{:X}, 0x{:X}]", ObjectsOffset, ElementsPerChunk, kMinElementsPerChunk, kMaxElementsPerChunk));
					continue;
				}

				FItemAddrFn AddrFn = [ChunksBase, ElementsPerChunk](int32 Index, int32 ItemSize) -> uintptr_t
				{
					return GetChunkedItemAddr(ChunksBase, ElementsPerChunk, ItemSize, Index);
				};

				// A live object past a candidate's count disproves it outright, so check this
				// once up front instead of per candidate.
				const int32 CapIndex              = ChunkCount * ElementsPerChunk;
				const int32 ObservedMaxValidIndex = FindObservedMaxValidIndex(AddrFn, Item, CapIndex, Options.MaxSamples);

				for (int32 NumOffset : IntCandidates)
				{
					if (NumOffset >= ObjectsOffset && NumOffset < ObjectsOffset + kPtrSize)
						continue;

					const int32 Num = MD7::Globals::GDecryptCallbacks.ChunkedObjects.NumElements({.Address = Root + NumOffset, .RawValue = PeekInt32(Header, static_cast<size_t>(NumOffset))});
					if (Num < kMinObjectCount || Num > kMaxObjectCount)
						continue;

					// Something real exists past this count, so it can't be NumElements.
					if (ObservedMaxValidIndex >= Num)
					{
						Reject(Details, fmt::format("Chunked: Objects@+0x{:X} Num@+0x{:X}={}, but a valid object exists at index {}", ObjectsOffset, NumOffset, Num, ObservedMaxValidIndex));
						continue;
					}

					// The observed chunk count must be consistent with the claimed element count.
					const int32 RequiredChunks = ((Num - 1) / ElementsPerChunk) + 1;
					if (RequiredChunks > ChunkCount)
					{
						Reject(Details, fmt::format("Chunked: Objects@+0x{:X} Num@+0x{:X}={} needs {} chunks, only {} are readable", ObjectsOffset, NumOffset, Num, RequiredChunks, ChunkCount));
						continue;
					}

					// A single-chunk fallback is only usable if it spans the whole live range.
					if (ChunkCount < 2 && Num > ElementsPerChunk)
						continue;

					int32 Tested       = 0;
					int32 Valid        = 0;
					double SampleRatio = ScoreObjectSamples(AddrFn, Item, Num, Options.MaxSamples, &Tested, &Valid);
					bool bUsedFallback = false;

					// The correct NumElements can still fail this check on a churny target, so
					// try two cheaper fallbacks before giving up on the candidate.
					if (SampleRatio < Options.MinimumConfidence)
					{
						// Density just below the claimed count - usually still dense there even
						// when the rest of the range is dead.
						int32 BoundaryTested       = 0;
						int32 BoundaryValid        = 0;
						const double BoundaryRatio = ScoreBoundaryDensity(AddrFn, Item, Num, kBoundaryWindowSize, Options.MaxSamples, &BoundaryTested, &BoundaryValid);

						if (BoundaryRatio >= Options.MinimumConfidence)
						{
							bUsedFallback = true;
							SampleRatio   = BoundaryRatio;
							Tested        = BoundaryTested;
							Valid         = BoundaryValid;
						}
						else
						{
							// How close this count is to the highest live index we already found
							// above. The real NumElements sits just past it; an unrelated field
							// that happens to be big enough to dodge that check usually isn't.
							const double Closeness = ObservedMaxValidIndex >= 0 ? static_cast<double>(ObservedMaxValidIndex) / static_cast<double>(Num) : 0.0;

							if (Closeness < kMinCloseCandidateRatio || Valid < kMinValidSamplesForCloseAccept)
							{
								Reject(Details, fmt::format("Chunked: Objects@+0x{:X} Num@+0x{:X}={}, only {}/{} samples valid ({}/{} near the boundary, {:.1f}% of the observed max {})", ObjectsOffset, NumOffset, Num, Valid, Tested, BoundaryValid, BoundaryTested, Closeness * 100.0, ObservedMaxValidIndex));
								continue;
							}

							bUsedFallback = true;
							SampleRatio   = Closeness;
						}
					}

					const double PastRatio = MeasurePastCountPopulation(AddrFn, Item, Num);

					auto Layout                 = std::make_unique<FChunkedUObjectArrayLayout>();
					Layout->Objects             = ObjectsOffset;
					Layout->NumElements         = NumOffset;
					Layout->ElementsPerChunk    = ElementsPerChunk;
					Layout->FUObjectItem.Object = Item.ObjectOffset;
					Layout->FUObjectItem.Size   = Item.ItemSize;

					// MaxElements / NumChunks / MaxChunks are optional supporting evidence.
					// MaxElements is MaxChunks * ElementsPerChunk, so it routinely exceeds the
					// live-count ceiling and must be searched over the raw header.
					for (size_t Offset = 0; Offset + sizeof(int32) <= Header.size(); Offset += sizeof(int32))
					{
						if (static_cast<int32>(Offset) == NumOffset)
							continue;
						if (static_cast<int32>(Offset) >= ObjectsOffset && static_cast<int32>(Offset) < ObjectsOffset + kPtrSize)
							continue;

						const int32 Value = PeekInt32(Header, Offset);

						if (Layout->MaxElements == -1 && Value >= Num && Value <= kMaxObjectCapacity && Value % ElementsPerChunk == 0)
							Layout->MaxElements = static_cast<int32>(Offset);
						else if (Layout->NumChunks == -1 && Value == RequiredChunks)
							Layout->NumChunks = static_cast<int32>(Offset);
					}

					/*
					 * MaxChunks is identifiable only through the pair it belongs to, since
					 * MaxElements == MaxChunks * ElementsPerChunk. Accepting any int32 in a
					 * plausible range instead matched unrelated header bytes, and because the
					 * scan runs ascending those win over the real field.
					 */
					if (Layout->MaxElements != -1)
					{
						const int32 Capacity = PeekInt32(Header, static_cast<size_t>(Layout->MaxElements));
						const int32 Expected = Capacity / ElementsPerChunk;

						for (size_t Offset = 0; Expected >= RequiredChunks && Offset + sizeof(int32) <= Header.size(); Offset += sizeof(int32))
						{
							const int32 Candidate = static_cast<int32>(Offset);
							if (Candidate == NumOffset || Candidate == Layout->MaxElements || Candidate == Layout->NumChunks)
								continue;
							if (Candidate >= ObjectsOffset && Candidate < ObjectsOffset + kPtrSize)
								continue;

							if (PeekInt32(Header, Offset) == Expected)
							{
								Layout->MaxChunks = Candidate;
								break;
							}
						}
					}

					FObjectsCandidate Candidate;
					Candidate.Type          = EObjectsType::Chunked;
					Candidate.Confidence    = CombineObjectsScore(SampleRatio, Layout->MaxElements != -1) * (1.0 - kPastCountPenalty * PastRatio);
					Candidate.SamplesTested = Tested;
					Candidate.SamplesValid  = Valid;
					Candidate.Summary       = fmt::format("Chunked: Objects@+0x{:X} Num@+0x{:X}={} EPC=0x{:X} Item(+0x{:X}, stride 0x{:X}), {}/{} samples valid{}, {:.0f}% tail populated",
					                                      ObjectsOffset,
					                                      NumOffset,
					                                      Num,
					                                      ElementsPerChunk,
					                                      Item.ObjectOffset,
					                                      Item.ItemSize,
					                                      Valid,
					                                      Tested,
					                                      bUsedFallback ? " via fallback" : "",
					                                      PastRatio * 100.0);
					Candidate.Layout        = std::move(Layout);
					Out.push_back(std::move(Candidate));
				}
			}

			return bFoundItems;
		}

		/*
		 * Every returned offset is relative to the address the caller supplied, so the
		 * candidate is the only usable root.
		 *
		 * An outer FUObjectArray embeds ObjObjects by value, so "the candidate is the outer
		 * struct" needs no separate root: it is already covered by finding Objects at a
		 * larger offset within the header scan. Sweeping Candidate+N as extra roots instead
		 * produced duplicate layouts rebased onto a root the caller never learns about,
		 * which Generator then applied to MD7::Globals::GObjects.
		 *
		 * The pointer-to-array case is likewise the caller's to resolve - Generator already
		 * retries detection against the dereferenced candidate.
		 */
		std::vector<uintptr_t> BuildObjectRoots(uintptr_t CandidateAddress)
		{
			std::vector<uintptr_t> Roots;

			if (IsReadable(CandidateAddress))
				Roots.push_back(CandidateAddress);

			return Roots;
		}

		// Locates the "None" literal that always occupies name entry 0. The raw compare is
		// tried first because it is far cheaper; the decrypted path covers obfuscated games.
		bool FindNoneOffset(uintptr_t BaseAddr, int32* OutOffset)
		{
			if (!OutOffset)
				return false;

			std::vector<uint8_t> Block;
			if (!ReadBlock(BaseAddr, Block, static_cast<size_t>(kNoneSearchBytes)))
				return false;

			for (int32 Offset = 0; Offset + kNoneStrLen <= kNoneSearchBytes; Offset += 2)
			{
				if (PeekUInt32(Block, static_cast<size_t>(Offset)) == kNoneAsUInt32)
				{
					*OutOffset = Offset;
					return true;
				}
			}

			for (int32 Offset = 0; Offset + kNoneStrLen <= kNoneSearchBytes; Offset += 2)
			{
				if (ReadDecryptedName(BaseAddr + Offset, kNoneStrLen) == "None")
				{
					*OutOffset = Offset;
					return true;
				}
			}

			// StringAddr is identity by default, so this is a no-op unless overridden.
			for (int32 Offset = 0; Offset + kNoneStrLen <= kNoneSearchBytes; Offset += 2)
			{
				const uintptr_t RawAddr     = BaseAddr + Offset;
				const uintptr_t ResolvedAddr = MD7::Globals::GDecryptCallbacks.NamePool.FNameEntry.StringAddr({.Address = BaseAddr, .RawValue = RawAddr});

				if (ResolvedAddr == RawAddr)
					continue;

				if (ReadDecryptedName(ResolvedAddr, kNoneStrLen) == "None")
				{
					*OutOffset = Offset;
					return true;
				}
			}

			return false;
		}

		bool StartsWithNoneEntry(uintptr_t Address)
		{
			int32 Unused = -1;
			return IsReadable(Address) && FindNoneOffset(Address, &Unused);
		}

		/*
		 * Walks packed entries from the start of a block and returns how many decoded
		 * coherently. Entry 0 must be "None"; nothing is assumed about any later name.
		 */
		int32 WalkPoolEntries(uintptr_t BlockStart, const FNamePoolLayout& Layout, std::vector<std::string>* OutNames)
		{
			if (Layout.FNameEntry.Stride <= 0)
				return 0;

			// EntryAddr is rebuilt from BlockStart and a plain byte offset every iteration,
			// rather than carried forward and incremented in place, so a decrypted entry
			// address (potentially not a simple linear transform of the raw one) is never
			// fed back in as if it were raw on the next step.
			uintptr_t RunningOffset = 0;
			int32 Decoded           = 0;

			for (int32 i = 0; i < kNameWalkCount; i++)
			{
				const uintptr_t RawEntry  = BlockStart + RunningOffset;
				const uintptr_t EntryAddr = MD7::Globals::GDecryptCallbacks.NameStorage.Entry({.Address = RawEntry, .Index = i, .RawValue = RawEntry});

				uint16 Header = 0;
				if (!SafeReadDecrypted(EntryAddr + Layout.FNameEntry.Header, Header, MD7::Globals::GDecryptCallbacks.NamePool.FNameEntry.Header))
					break;

				const int32 NameLen = Layout.FNameEntry.GetLength(Header);
				const bool bIsWide  = Layout.FNameEntry.GetIsWide(Header);

				// Zero length is an outline-number redirect, not end-of-pool, but only
				// skippable when the layout gives a length-independent byte size.
				if (NameLen == 0 && Layout.FNameEntry.GetEntryByteSize)
				{
					const int32 Stride     = Layout.FNameEntry.Stride;
					const int32 EntryBytes = Layout.FNameEntry.IsRedirectPadding(EntryAddr, NameLen) ? Stride : Layout.FNameEntry.GetEntryByteSize(Header, 0, false);
					RunningOffset         += static_cast<uintptr_t>((EntryBytes + Stride - 1) / Stride) * static_cast<uintptr_t>(Stride);
					continue;
				}

				if (NameLen < kMinNameLen || NameLen > kMaxNameLen)
					break;

				uintptr_t StrAddr = EntryAddr + Layout.FNameEntry.String;
				StrAddr           = MD7::Globals::GDecryptCallbacks.NamePool.FNameEntry.StringAddr({.Address = EntryAddr, .RawValue = StrAddr});

				if (bIsWide)
				{
					// Wide entries carry no ASCII signal, so they are stepped over unscored.
					if (i == 0)
						return 0;

					if (!WideNameDecodes(StrAddr, NameLen))
						break;
				}
				else
				{
					const std::string Name = ReadDecryptedName(StrAddr, NameLen);
					if (static_cast<int32>(Name.size()) != NameLen || !IsPlausibleNameText(Name))
						break;

					if (i == 0 && Name != "None")
						return 0;

					if (OutNames)
						OutNames->push_back(Name);
				}

				Decoded++;

				const int32 EntryBytes  = Layout.FNameEntry.GetEntryByteSize
				                              ? Layout.FNameEntry.GetEntryByteSize(Header, NameLen, bIsWide)
				                              : Layout.FNameEntry.String + NameLen * (bIsWide ? 2 : 1);
				const int32 Stride      = Layout.FNameEntry.Stride;
				RunningOffset          += static_cast<uintptr_t>((EntryBytes + Stride - 1) / Stride) * static_cast<uintptr_t>(Stride);
			}

			return Decoded;
		}

		/*
		 * Recovers the pool entry header shape without depending on name ordering.
		 *
		 * Entry 0 is "None", whose length is exactly 4. That single universal fact pins the
		 * header: GetLength(Header) must equal 4. The surviving
		 * (Header, Shift, Stride) triples are then disambiguated by walking consecutive
		 * entries and keeping whichever walks furthest.
		 *
		 * The previous implementation instead required the literal "Byte" immediately after
		 * "None", which fails on any game that reorders or obfuscates names past index 0.
		 */
		bool DiscoverPoolEntryLayout(uintptr_t BlockStart, FNamePoolLayout* Out, int32* OutWalkScore, const std::function<int32(uint16)>& OverrideGetLength = nullptr, const std::function<bool(uint16)>& OverrideGetIsWide = nullptr, const std::function<int32(uint16, int32, bool)>& OverrideGetEntryByteSize = nullptr, std::optional<int32> OverrideStride = std::nullopt)
		{
			if (!Out)
				return false;

			// BlockStart is chunk-decrypted only (by the caller); entry 0 of the block gets
			// its own, separate entry decryption pass here, exactly as GetNameEntryByIndex
			// decrypts a chunk-relative offset 0 as an entry in its own right. BlockStart
			// itself is left untouched so it can still be passed to WalkPoolEntries below,
			// which redoes this same per-entry decryption internally.
			const uintptr_t Entry0 = MD7::Globals::GDecryptCallbacks.NameStorage.Entry({.Address = BlockStart, .Index = 0, .RawValue = BlockStart});

			int32 StringOffset = -1;
			if (!FindNoneOffset(Entry0, &StringOffset))
				return false;

			const int32 HeaderCandidates[] = {0, StringOffset - 2, StringOffset - 4};

			// A fixed-size entry (OverrideGetEntryByteSize) can tie the walk score across
			// every stride, since none of them affect a byte size that ignores length - so
			// a known-correct stride skips the brute-force search instead of risking a tie.
			const int32 SingleStride[]  = {OverrideStride.value_or(0)};
			const int32* StrideList     = OverrideStride ? SingleStride : kPoolStrides;
			const int32 StrideListCount = OverrideStride ? 1 : kPoolStrideCount;

			FNamePoolLayout Best;
			int32 BestWalk = 0;
			bool bFound    = false;

			const std::function<bool(uint16)> DefaultGetIsWide = [](uint16 H) -> bool
			{ return (H & kDefaultNameWideMask) != 0; };

			for (int32 HeaderOffset : HeaderCandidates)
			{
				if (HeaderOffset < 0 || HeaderOffset + static_cast<int32>(sizeof(uint16)) > StringOffset)
					continue;

				uint16 RawHeader = 0;
				if (!SafeRead(Entry0 + HeaderOffset, RawHeader))
					continue;

				if (OverrideGetLength)
				{
					// Custom extractor: validate against "None" then test all strides.
					if (OverrideGetLength(RawHeader) != kNoneStrLen)
						continue;

					for (int32 StrideIdx = 0; StrideIdx < StrideListCount; StrideIdx++)
					{
						const int32 Stride = StrideList[StrideIdx];

						FNamePoolLayout Candidate              = *Out;
						Candidate.FNameEntry.Header            = HeaderOffset;
						Candidate.FNameEntry.String            = StringOffset;
						Candidate.FNameEntry.Stride            = Stride;
						Candidate.FNameEntry.GetLength         = OverrideGetLength;
						Candidate.FNameEntry.GetIsWide         = OverrideGetIsWide ? OverrideGetIsWide : DefaultGetIsWide;
						Candidate.FNameEntry.LengthShift       = -1;
						Candidate.FNameEntry.LengthMask        = -1;
						Candidate.FNameEntry.WideMask          = OverrideGetIsWide ? -1 : kDefaultNameWideMask;
						Candidate.FNameEntry.GetEntryByteSize  = OverrideGetEntryByteSize;

						const int32 Walk = WalkPoolEntries(BlockStart, Candidate, nullptr);
						if (Walk > BestWalk)
						{
							BestWalk = Walk;
							Best     = Candidate;
							bFound   = true;
						}
					}
				}
				else
				{
					for (int32 Shift = 0; Shift < kMaxLengthShiftCount; Shift++)
					{
						// Plain shift, no mask.
						if ((RawHeader >> Shift) == kNoneStrLen)
						{
							for (int32 StrideIdx = 0; StrideIdx < StrideListCount; StrideIdx++)
							{
								const int32 Stride = StrideList[StrideIdx];
								FNamePoolLayout Candidate      = *Out;
								Candidate.FNameEntry.Header    = HeaderOffset;
								Candidate.FNameEntry.String    = StringOffset;
								Candidate.FNameEntry.Stride    = Stride;
								Candidate.FNameEntry.GetLength = [Shift](uint16 H) -> int32
								{ return H >> Shift; };
								Candidate.FNameEntry.GetIsWide       = OverrideGetIsWide ? OverrideGetIsWide : DefaultGetIsWide;
								Candidate.FNameEntry.LengthShift     = Shift;
								Candidate.FNameEntry.LengthMask      = -1;
								Candidate.FNameEntry.WideMask        = OverrideGetIsWide ? -1 : kDefaultNameWideMask;
								Candidate.FNameEntry.GetEntryByteSize = OverrideGetEntryByteSize;

								const int32 Walk = WalkPoolEntries(BlockStart, Candidate, nullptr);
								if (Walk > BestWalk)
								{
									BestWalk = Walk;
									Best     = Candidate;
									bFound   = true;
								}
							}
						}

						// Masked variant: catches a 10-bit length field with flag bits packed above it.
						if (((RawHeader >> Shift) & kDefaultPoolLengthMask) == kNoneStrLen)
						{
							for (int32 StrideIdx = 0; StrideIdx < StrideListCount; StrideIdx++)
							{
								const int32 Stride = StrideList[StrideIdx];
								FNamePoolLayout Candidate      = *Out;
								Candidate.FNameEntry.Header    = HeaderOffset;
								Candidate.FNameEntry.String    = StringOffset;
								Candidate.FNameEntry.Stride    = Stride;
								Candidate.FNameEntry.GetLength = [Shift](uint16 H) -> int32
								{ return (H >> Shift) & kDefaultPoolLengthMask; };
								Candidate.FNameEntry.GetIsWide       = OverrideGetIsWide ? OverrideGetIsWide : DefaultGetIsWide;
								Candidate.FNameEntry.LengthShift     = Shift;
								Candidate.FNameEntry.LengthMask      = kDefaultPoolLengthMask;
								Candidate.FNameEntry.WideMask        = OverrideGetIsWide ? -1 : kDefaultNameWideMask;
								Candidate.FNameEntry.GetEntryByteSize = OverrideGetEntryByteSize;

								const int32 Walk = WalkPoolEntries(BlockStart, Candidate, nullptr);
								if (Walk > BestWalk)
								{
									BestWalk = Walk;
									Best     = Candidate;
									bFound   = true;
								}
							}
						}
					}
				}
			}

			if (!bFound)
				return false;

			*Out = Best;
			if (OutWalkScore)
				*OutWalkScore = BestWalk;

			return true;
		}

		/*
		 * Measures block 0's real byte capacity by walking it with the same per-entry
		 * decode WalkPoolEntries uses, but - unlike WalkPoolEntries - tolerant of an
		 * isolated decode failure: a pool actively being written to by a live game can
		 * be read mid-write, so one bad entry doesn't mean the block has ended. Only a
		 * run of kExhaustionConsecutiveFailureLimit consecutive failures is treated as
		 * the real end. Returns the offset just past the last entry that decoded
		 * cleanly, or 0 if GetEntryByteSize isn't set (nothing to measure against).
		 */
		uintptr_t MeasureBlock0Capacity(uintptr_t BlockStart, const FNamePoolLayout& Layout, int32* OutDecoded = nullptr)
		{
			if (Layout.FNameEntry.Stride <= 0 || !Layout.FNameEntry.GetEntryByteSize)
				return 0;

			const int32 Stride = Layout.FNameEntry.Stride;

			uintptr_t RunningOffset     = 0;
			uintptr_t LastGoodOffset    = 0;
			int32 ConsecutiveFailures   = 0;
			int32 Decoded               = 0;

			for (int32 i = 0; i < kBlockExhaustionMaxIterations; i++)
			{
				const uintptr_t RawEntry  = BlockStart + RunningOffset;
				const uintptr_t EntryAddr = MD7::Globals::GDecryptCallbacks.NameStorage.Entry({.Address = RawEntry, .Index = i, .RawValue = RawEntry});

				uint16 Header = 0;
				if (!SafeReadDecrypted(EntryAddr + Layout.FNameEntry.Header, Header, MD7::Globals::GDecryptCallbacks.NamePool.FNameEntry.Header))
					break; // Unreadable memory - genuinely past the end.

				const int32 NameLen    = Layout.FNameEntry.GetLength(Header);
				const bool bIsWide     = Layout.FNameEntry.GetIsWide(Header);
				const int32 EntryBytes = Layout.FNameEntry.IsRedirectPadding(EntryAddr, NameLen) ? Stride : Layout.FNameEntry.GetEntryByteSize(Header, NameLen, bIsWide);

				if (EntryBytes <= 0)
					break; // No way to make progress.

				bool bOk = NameLen == 0; // A redirect record is structurally valid regardless of content.

				if (!bOk && NameLen >= kMinNameLen && NameLen <= kMaxNameLen)
				{
					uintptr_t StrAddr = EntryAddr + Layout.FNameEntry.String;
					StrAddr           = MD7::Globals::GDecryptCallbacks.NamePool.FNameEntry.StringAddr({.Address = EntryAddr, .RawValue = StrAddr});

					if (bIsWide)
					{
						bOk = WideNameDecodes(StrAddr, NameLen);
					}
					else
					{
						const std::string Name = ReadDecryptedName(StrAddr, NameLen);
						bOk                     = static_cast<int32>(Name.size()) == NameLen && IsPlausibleNameText(Name);
					}
				}

				RunningOffset += static_cast<uintptr_t>((EntryBytes + Stride - 1) / Stride) * static_cast<uintptr_t>(Stride);

				if (bOk)
				{
					ConsecutiveFailures = 0;
					Decoded++;
					LastGoodOffset = RunningOffset;
				}
				else if (++ConsecutiveFailures >= kExhaustionConsecutiveFailureLimit)
				{
					break;
				}
			}

			if (OutDecoded)
				*OutDecoded = Decoded;

			return LastGoodOffset;
		}

		/*
		 * Three independent methods, tried in order: contiguity (block pointers
		 * assumed (1 << BlocksBit) apart - the common case for a simple allocator),
		 * exhaustion (walk block 0 to its real end once a second block proves it's
		 * full - no allocator-placement assumption, for the allocators where
		 * contiguity measures placement noise instead), then object voting.
		 */
		int32 GetBlocksBit(uintptr_t BlocksStart, int32 BlockCount, const FNamePoolLayout& Layout, const char** OutSource)
		{
			const auto Resolve = [OutSource](const char* Source, int32 Bit) -> int32
			{
				if (OutSource)
					*OutSource = Source;
				return Bit;
			};

			if (BlockCount >= kBlocksBitMinPairs)
			{
				const int32 MaxChunkIndex = BlockCount - 1;
				const int32 PairCount     = std::min(MaxChunkIndex, kBlocksBitMinPairs);

				// A block holds (1 << BlocksBit) entries of Stride bytes each, so consecutive
				// block pointers are Stride << BlocksBit apart. Matching the delta against
				// 1 << Bit instead reports Bit + log2(Stride) - two blocks 0x80000 apart with a
				// 2-byte stride are BlocksBit 18, not 19.
				const uintptr_t Stride = static_cast<uintptr_t>(std::max(1, Layout.FNameEntry.Stride));

				for (int32 Bit = kBlocksBitMin; Bit <= kBlocksBitMax; Bit++)
				{
					const uintptr_t Expected = Stride << Bit;

					int32 Matches = 0;
					for (int32 i = 0; i < PairCount; i++)
					{
						const uintptr_t CurrentSlot = BlocksStart + static_cast<uintptr_t>(i) * kPtrSize;
						const uintptr_t NextSlot    = BlocksStart + static_cast<uintptr_t>(i + 1) * kPtrSize;

						uintptr_t Current = 0;
						uintptr_t Next    = 0;
						if (!SafeRead(CurrentSlot, Current))
							break;
						if (!SafeRead(NextSlot, Next))
							break;

						// Spacing is measured on decrypted addresses: an encrypted transform
						// need not preserve the difference between two raw pointers.
						Current = MD7::Globals::GDecryptCallbacks.NameStorage.Chunk({.Address = CurrentSlot, .Index = i, .RawValue = Current});
						Next    = MD7::Globals::GDecryptCallbacks.NameStorage.Chunk({.Address = NextSlot, .Index = i + 1, .RawValue = Next});

						const uintptr_t Diff = Next >= Current ? Next - Current : Current - Next;
						if (Diff == Expected)
							Matches++;
					}

					if (PairCount > 0 && Matches == PairCount)
						return Resolve("contiguity", Bit);
				}
			}

			if (BlockCount >= 2)
			{
				uintptr_t FirstBlock = 0;
				if (SafeRead(BlocksStart, FirstBlock))
				{
					FirstBlock = MD7::Globals::GDecryptCallbacks.NameStorage.Chunk({.Address = BlocksStart, .Index = 0, .RawValue = FirstBlock});

					if (IsReadable(FirstBlock))
					{
						int32 Decoded                = 0;
						const uintptr_t FinalOffset = MeasureBlock0Capacity(FirstBlock, Layout, &Decoded);

						// A handful of entries isn't enough to trust as "exhausted".
						if (Decoded >= kBlocksBitMinPairs && FinalOffset > 0)
						{
							const uintptr_t Stride = static_cast<uintptr_t>(std::max(1, Layout.FNameEntry.Stride));

							for (int32 Bit = kBlocksBitMin; Bit <= kBlocksBitMax; Bit++)
							{
								if ((Stride << Bit) >= FinalOffset)
									return Resolve("exhaustion", Bit);
							}
						}
					}
				}
			}

			const int32 NumObjects = ObjectArray::Num();
			if (NumObjects > 0 && BlockCount > 1)
			{
				const int32 MaxChunkIndex       = BlockCount - 1;
				int32 Scores[kBlocksBitMax + 1] = {};

				const int32 Samples[] = {
				    0, NumObjects / 8, NumObjects / 4, 3 * NumObjects / 8, NumObjects / 2, 5 * NumObjects / 8, 3 * NumObjects / 4, 7 * NumObjects / 8, NumObjects - 1, 50, 100, 200, 500, 1000, 5000, 10000, 50000, 100000};

				for (int32 SampleIdx : Samples)
				{
					if (SampleIdx < 0 || SampleIdx >= NumObjects)
						continue;

					const uintptr_t ObjAddr = reinterpret_cast<uintptr_t>(ObjectArray::GetByIndex(SampleIdx).GetAddress());
					if (!ObjAddr)
						continue;

					for (int32 Offset = 0; Offset <= kFNameFieldScan; Offset += sizeof(int32))
					{
						int32 Value = 0;
						if (!SafeRead(ObjAddr + Offset, Value) || Value <= 0)
							continue;

						if (static_cast<int64>(Value) >= static_cast<int64>(BlockCount) << kBlocksBitMax)
							continue;

						for (int32 Bit = kBlocksBitMin; Bit <= kBlocksBitMax; Bit++)
						{
							const int32 BlockIdx = Value >> Bit;
							const int32 ByteOff  = (Value & ((1 << Bit) - 1)) * Layout.FNameEntry.Stride;

							// Block 0 decodes identically for every Bit, so it carries no signal.
							if (BlockIdx == 0 || BlockIdx > MaxChunkIndex)
								continue;

							const uintptr_t BlockSlot = BlocksStart + static_cast<uintptr_t>(BlockIdx) * kPtrSize;

							uintptr_t BlockPtr = 0;
							if (!SafeRead(BlockSlot, BlockPtr))
								continue;

							BlockPtr = MD7::Globals::GDecryptCallbacks.NameStorage.Chunk({.Address = BlockSlot, .Index = BlockIdx, .RawValue = BlockPtr});

							if (!IsReadable(BlockPtr))
								continue;

							const uintptr_t RawEntry  = BlockPtr + static_cast<uintptr_t>(ByteOff);
							const uintptr_t EntryAddr = MD7::Globals::GDecryptCallbacks.NameStorage.Entry({.Address = RawEntry, .Index = 0, .RawValue = RawEntry});

							uint16 Header = 0;
							if (!SafeReadDecrypted(EntryAddr + Layout.FNameEntry.Header, Header, MD7::Globals::GDecryptCallbacks.NamePool.FNameEntry.Header))
								continue;

							const int32 NameLen = Layout.FNameEntry.GetLength(Header);
							if (NameLen < 3 || NameLen > kMaxNameLen)
								continue;

							uintptr_t StrAddr = EntryAddr + Layout.FNameEntry.String;
							StrAddr           = MD7::Globals::GDecryptCallbacks.NamePool.FNameEntry.StringAddr({.Address = EntryAddr, .RawValue = StrAddr});

							if (LooksLikePrintableNameAt(StrAddr, NameLen))
								Scores[Bit]++;
						}
					}
				}

				int32 BestBit   = -1;
				int32 BestScore = 0;
				for (int32 Bit = kBlocksBitMin; Bit <= kBlocksBitMax; Bit++)
				{
					if (Scores[Bit] > BestScore)
					{
						BestBit   = Bit;
						BestScore = Scores[Bit];
					}
				}

				if (BestBit != -1 && BestScore >= kBlocksBitMinVotes)
					return Resolve("FName voting", BestBit);
			}

			return Resolve("default", kBlocksBitDefault);
		}

		// ============================================================================
		//  Names: hypotheses and scoring
		// ============================================================================

		struct FNamesCandidate
		{
			std::unique_ptr<INamesLayout> Layout;
			double Confidence   = 0.0;
			ENamesType Type     = ENamesType::Array;
			int32 SamplesTested = 0;
			int32 SamplesValid  = 0;
			/// Offset-level description, for Debug.
			std::string Summary;
		};

		/*
		 * Decodes sampled UObject FName fields through a names candidate and reports the
		 * fraction that yield a plausible name. Returns a negative value when objects are
		 * not yet available, so names detection stays independently callable.
		 */
		double CrossValidateWithObjects(const std::function<std::string(int32)>& DecodeName)
		{
			const int32 NumObjects = ObjectArray::Num();
			if (NumObjects <= 0)
				return -1.0;

			const int32 Samples[] = {1, 5, 17, 43, 91, 200, 500, 1200, 3000, 7000};

			int32 Tested = 0;
			int32 Valid  = 0;

			for (int32 SampleIdx : Samples)
			{
				if (SampleIdx >= NumObjects)
					continue;

				const uintptr_t ObjAddr = reinterpret_cast<uintptr_t>(ObjectArray::GetByIndex(SampleIdx).GetAddress());
				if (!ObjAddr)
					continue;

				// The UObject FName offset is not known yet, so every plausible slot is tried
				// and the object counts as validated if any of them decodes to a real name.
				bool bAnyValid = false;
				for (int32 Offset = 0; Offset <= kFNameFieldScan && !bAnyValid; Offset += sizeof(int32))
				{
					int32 NameIndex = 0;
					if (!SafeRead(ObjAddr + Offset, NameIndex) || NameIndex < 0 || NameIndex > kMaxNameElements)
						continue;

					bAnyValid = IsPlausibleNameText(DecodeName(NameIndex));
				}

				Tested++;
				if (bAnyValid)
					Valid++;
			}

			return Tested > 0 ? static_cast<double>(Valid) / static_cast<double>(Tested) : -1.0;
		}

		double CombineNamesScore(double WalkRatio, int32 KnownHits, double CrossRatio, bool bNoneAtZero)
		{
			// A negative CrossRatio means objects were not available. Awarding full marks for
			// a check that never ran let weak candidates score near-perfect, so the weight is
			// redistributed onto the evidence that was actually gathered instead.
			const bool bCrossRan    = CrossRatio >= 0.0;
			const double WalkWeight = bCrossRan ? kWeightSampleRatio : kWeightSampleRatio + kWeightCrossValidate;

			double Score = kWeightStructural + WalkWeight * WalkRatio;

			if (bCrossRan)
				Score += kWeightCrossValidate * CrossRatio;

			if (bNoneAtZero)
				Score += kBonusNoneAtZero;

			if (KnownHits > 0)
				Score += std::min(kBonusKnownNames * KnownHits, kBonusKnownNames * 4.0);

			return std::min(Score, 1.0);
		}

		// Returns true when a structural anchor was found (a block starting with "None"),
		// meaning the candidate is worth dumping even though it was ultimately rejected.
		bool EnumeratePoolCandidates(uintptr_t Root, const std::vector<uint8_t>& Header, const FNamesOptions& Options, std::vector<FNamesCandidate>& Out, std::vector<std::string>& Details)
		{
			bool bAnyBlocks = false;

			std::vector<FPointerRun> Runs = CollectPointerRuns(Header);
			if (Options.Pool.Blocks)
				Runs.insert(Runs.begin(), FPointerRun{*Options.Pool.Blocks, 1});

			for (const FPointerRun& Run : Runs)
			{
				const uintptr_t BlockSlot = Root + Run.Offset;

				// A hinted offset (Pool.Blocks) can sit beyond Header's scanned window, so
				// the raw pointer is read live instead of peeked from that buffer.
				uintptr_t RawBlockPtr = 0;
				if (static_cast<size_t>(Run.Offset) + sizeof(void*) <= Header.size())
					RawBlockPtr = PeekPtr(Header, static_cast<size_t>(Run.Offset));
				else if (!SafeRead(BlockSlot, RawBlockPtr))
					continue;

				const uintptr_t FirstBlock = MD7::Globals::GDecryptCallbacks.NameStorage.Chunk({.Address = BlockSlot, .Index = 0, .RawValue = RawBlockPtr});

				// Entry 0 of the block gets its own, separate entry decryption for this
				// probe; DiscoverPoolEntryLayout/WalkPoolEntries redo it internally when
				// given the chunk-only-decrypted FirstBlock below.
				const uintptr_t FirstBlockEntry0 = MD7::Globals::GDecryptCallbacks.NameStorage.Entry({.Address = FirstBlock, .Index = 0, .RawValue = FirstBlock});

				if (!StartsWithNoneEntry(FirstBlockEntry0))
					continue;

				bAnyBlocks = true;

				FNamePoolLayout Layout;
				Layout.Blocks                       = Run.Offset;
				Layout.FNameEntry.RedirectAlignment = Options.Pool.RedirectAlignment.value_or(0);

				int32 WalkScore = 0;
				if (!DiscoverPoolEntryLayout(FirstBlock, &Layout, &WalkScore, Options.Pool.GetLength, Options.Pool.GetIsWide, Options.Pool.GetEntryByteSize, Options.Pool.Stride))
				{
					Reject(Details, fmt::format("Pool: Blocks@+0x{:X} block0 0x{:X}, no (Header, Shift, Stride) triple decoded \"None\"", Run.Offset, FirstBlock));
					continue;
				}

				int32 AllocatedBlocks = 0;
				for (int32 i = 0; i < kMaxPoolBlocks; i++)
				{
					const uintptr_t BlockPtrSlot = Root + Layout.Blocks + static_cast<uintptr_t>(i) * kPtrSize;

					uintptr_t BlockPtr = 0;
					if (!SafeRead(BlockPtrSlot, BlockPtr))
						break;

					BlockPtr = MD7::Globals::GDecryptCallbacks.NameStorage.Chunk({.Address = BlockPtrSlot, .Index = i, .RawValue = BlockPtr});

					if (!IsReadable(BlockPtr))
						break;

					AllocatedBlocks++;
				}

				const char* BlocksBitSource = "unknown";

				if (Options.Pool.BlocksBit)
				{
					Layout.BlocksBit = *Options.Pool.BlocksBit;
					BlocksBitSource  = "hint";
				}
				else
				{
					const int32 BlockCount = std::max(std::max(1, Run.Count), AllocatedBlocks);
					Layout.BlocksBit       = GetBlocksBit(Root + Run.Offset, BlockCount, Layout, &BlocksBitSource);
				}

				/*
				 * MaxChunkIndex and ByteCursor are optional, and both are counted from the real
				 * block array rather than the header window: Blocks commonly starts near 0xC8,
				 * so the window truncates the array to a few entries and any count derived from
				 * it is far below the live block index.
				 */
				const int64 BlockSizeBytes = static_cast<int64>(std::max(1, Layout.FNameEntry.Stride)) << Layout.BlocksBit;

				auto TryOptionalPair = [&](int32 IndexOffset) -> bool
				{
					const int32 CursorOffset = IndexOffset + static_cast<int32>(sizeof(int32));
					if (IndexOffset < 0)
						return false;

					int32 CurrentBlock = 0;
					int32 ByteCursor   = 0;
					if (!SafeRead(Root + IndexOffset, CurrentBlock) || !SafeRead(Root + CursorOffset, ByteCursor))
						return false;

					if (CurrentBlock != AllocatedBlocks - 1)
						return false;

					// The cursor is a byte position inside the current block.
					if (ByteCursor < 0 || ByteCursor > BlockSizeBytes || ByteCursor > kMaxByteCursor)
						return false;

					Layout.MaxChunkIndex = IndexOffset;
					Layout.ByteCursor    = CursorOffset;
					return true;
				};

				bool bFoundCursorPair = false;

				// FNameEntryAllocator declares CurrentBlock and CurrentByteCursor immediately
				// before the block array, so that pair is tried first.
				if (AllocatedBlocks > 0)
					bFoundCursorPair = TryOptionalPair(Layout.Blocks - 2 * static_cast<int32>(sizeof(int32)));

				// Some layouts declare them immediately after the block array instead - try
				// right past the last populated pointer before falling back to a wider scan.
				if (!bFoundCursorPair && AllocatedBlocks > 0)
					bFoundCursorPair = TryOptionalPair(Layout.Blocks + AllocatedBlocks * static_cast<int32>(sizeof(void*)));

				if (!bFoundCursorPair)
				{
					for (int32 Offset = 0; Offset + 2 * static_cast<int32>(sizeof(int32)) <= Layout.Blocks; Offset += sizeof(int32))
					{
						if (TryOptionalPair(Offset))
						{
							bFoundCursorPair = true;
							break;
						}
					}
				}

				if (!bFoundCursorPair)
				{
					// Covers a block array declared with more capacity than is populated.
					const int32 TailScanSize = Options.ScanSize.value_or(kBlocksTailScanSize);
					const int32 TailStart    = Layout.Blocks + AllocatedBlocks * static_cast<int32>(sizeof(void*));
					const int32 TailEnd      = TailStart + TailScanSize;

					for (int32 Offset = TailStart; Offset + 2 * static_cast<int32>(sizeof(int32)) <= TailEnd; Offset += sizeof(int32))
					{
						if (TryOptionalPair(Offset))
							break;
					}
				}

				std::vector<std::string> Names;
				const int32 Decoded    = WalkPoolEntries(FirstBlock, Layout, &Names);
				const double WalkRatio = static_cast<double>(Decoded) / static_cast<double>(kNameWalkCount);
				const bool bNoneAtZero = !Names.empty() && Names[0] == "None";
				const int32 KnownHits  = CountKnownNameHits(Names);

				if (!bNoneAtZero)
				{
					Reject(Details, fmt::format("Pool: Blocks@+0x{:X}, entry 0 did not decode to \"None\"", Run.Offset));
					continue;
				}

				double CrossRatio = -1.0;
				if (Options.bEnableCrossValidation)
				{
					const FNamePoolLayout Snapshot = Layout;
					const uintptr_t BlocksBase     = Root + Layout.Blocks;

					CrossRatio = CrossValidateWithObjects([&Snapshot, BlocksBase](int32 Index) -> std::string
					{
						const int32 ChunkIdx = Index >> Snapshot.BlocksBit;
						const int32 ByteOff  = (Index & ((1 << Snapshot.BlocksBit) - 1)) * Snapshot.FNameEntry.Stride;

						const uintptr_t ChunkSlot = BlocksBase + static_cast<uintptr_t>(ChunkIdx) * kPtrSize;

						uintptr_t ChunkAddr = 0;
						if (!SafeRead(ChunkSlot, ChunkAddr))
							return {};

						ChunkAddr = MD7::Globals::GDecryptCallbacks.NameStorage.Chunk({.Address = ChunkSlot, .Index = ChunkIdx, .RawValue = ChunkAddr});

						if (!IsReadable(ChunkAddr))
							return {};

						const uintptr_t RawEntry  = ChunkAddr + static_cast<uintptr_t>(ByteOff);
						const uintptr_t EntryAddr = MD7::Globals::GDecryptCallbacks.NameStorage.Entry({.Address = RawEntry, .Index = 0, .RawValue = RawEntry});

						uint16 EntryHeader = 0;
						if (!SafeRead(EntryAddr + Snapshot.FNameEntry.Header, EntryHeader))
							return {};

						const int32 NameLen = Snapshot.FNameEntry.GetLength(EntryHeader);
						if (Snapshot.FNameEntry.GetIsWide(EntryHeader))
							return {};

						uintptr_t StrAddr = EntryAddr + Snapshot.FNameEntry.String;
						StrAddr           = MD7::Globals::GDecryptCallbacks.NamePool.FNameEntry.StringAddr({.Address = EntryAddr, .RawValue = StrAddr});

						return ReadDecryptedName(StrAddr, NameLen);
					});
				}

				FNamesCandidate Candidate;
				Candidate.Type          = ENamesType::Pool;
				Candidate.Confidence    = CombineNamesScore(WalkRatio, KnownHits, CrossRatio, bNoneAtZero);
				Candidate.SamplesTested = kNameWalkCount;
				Candidate.SamplesValid  = Decoded;
				Candidate.Summary       = fmt::format("Pool: Blocks@+0x{:X} BlocksBit=0x{:X} ({}) Entry(header +0x{:X}, string +0x{:X}, stride {}), {}/{} entries decoded, {} known",
				                                      Layout.Blocks,
				                                      Layout.BlocksBit,
				                                      BlocksBitSource,
				                                      Layout.FNameEntry.Header,
				                                      Layout.FNameEntry.String,
				                                      Layout.FNameEntry.Stride,
				                                      Decoded,
				                                      kNameWalkCount,
				                                      KnownHits);
				Candidate.Layout        = std::make_unique<FNamePoolLayout>(Layout);
				Out.push_back(std::move(Candidate));
			}

			if (!bAnyBlocks)
				Reject(Details, fmt::format("Pool: No pointer run at root 0x{:X} led to a block starting with \"None\"", Root));

			return bAnyBlocks;
		}

		/*
		 * Legacy indirect array: Chunks -> chunk pointers -> FNameEntry pointers.
		 * The entry index field stores (Index << 1) | WideBit, which pins it exactly.
		 */
		bool DiscoverArrayEntryLayout(uintptr_t FirstChunk, FNameArrayLayout* Out)
		{
			if (!Out)
				return false;

			uintptr_t FirstEntry = 0;
			if (!SafeRead(FirstChunk, FirstEntry))
				return false;

			FirstEntry = MD7::Globals::GDecryptCallbacks.NameStorage.Entry({.Address = FirstChunk, .Index = 0, .RawValue = FirstEntry});

			if (!IsReadable(FirstEntry))
				return false;

			int32 StringOffset = -1;
			if (!FindNoneOffset(FirstEntry, &StringOffset))
				return false;

			Out->FNameEntry.String = StringOffset;

			const int32 MaxIndexScan = std::min(StringOffset + static_cast<int32>(sizeof(int32)), kNoneSearchBytes);
			for (int32 Offset = 0; Offset + static_cast<int32>(sizeof(uint32)) <= MaxIndexScan; Offset += sizeof(int32))
			{
				int32 Confirmed = 0;
				bool bMismatch  = false;

				for (int32 i = 0; i < kNameIndexSampleCount && !bMismatch; i++)
				{
					const int32 SampleIdx = kNameIndexSampleIdx[i];

					const uintptr_t SampleSlot = FirstChunk + static_cast<uintptr_t>(SampleIdx) * kPtrSize;

					uintptr_t EntryAddr = 0;
					if (!SafeRead(SampleSlot, EntryAddr))
						continue; // An empty slot says nothing about this offset.

					EntryAddr = MD7::Globals::GDecryptCallbacks.NameStorage.Entry({.Address = SampleSlot, .Index = SampleIdx, .RawValue = EntryAddr});

					if (!IsReadable(EntryAddr))
						continue;

					uint32 IndexField = 0;
					if (!SafeReadDecrypted(EntryAddr + Offset, IndexField, MD7::Globals::GDecryptCallbacks.NameArray.FNameEntry.Index))
						continue;

					// A live entry that disagrees does rule the offset out.
					if (static_cast<int32>(IndexField >> 1) != SampleIdx)
						bMismatch = true;
					else
						Confirmed++;
				}

				if (!bMismatch && Confirmed >= kMinIndexSampleHits)
				{
					Out->FNameEntry.Index = Offset;
					return true;
				}
			}

			return false;
		}

		int32 DiscoverNamesPerChunk(uintptr_t ChunksBase, int32 ChunkCount, const FNameArrayLayout& Layout)
		{
			if (ChunkCount < 2)
				return kDefaultNamesPerChunk;

			uintptr_t SecondChunk = 0;
			if (!SafeRead(ChunksBase + kPtrSize, SecondChunk))
				return 0;

			SecondChunk = MD7::Globals::GDecryptCallbacks.NameStorage.Chunk({.Address = ChunksBase + kPtrSize, .Index = 1, .RawValue = SecondChunk});

			if (!IsReadable(SecondChunk))
				return 0;

			uintptr_t FirstEntry = 0;
			if (!SafeRead(SecondChunk, FirstEntry))
				return 0;

			FirstEntry = MD7::Globals::GDecryptCallbacks.NameStorage.Entry({.Address = SecondChunk, .Index = 0, .RawValue = FirstEntry});

			if (!IsReadable(FirstEntry))
				return 0;

			uint32 IndexField = 0;
			if (!SafeReadDecrypted(FirstEntry + Layout.FNameEntry.Index, IndexField, MD7::Globals::GDecryptCallbacks.NameArray.FNameEntry.Index))
				return 0;

			const int32 ElementsPerChunk = static_cast<int32>(IndexField >> 1);
			if (ElementsPerChunk < kMinNamesPerChunk || ElementsPerChunk > kMaxNamesPerChunk)
				return 0;

			return ElementsPerChunk;
		}

		int32 WalkArrayEntries(uintptr_t FirstChunk, const FNameArrayLayout& Layout, std::vector<std::string>* OutNames, std::string* OutStopReason)
		{
			int32 Decoded          = 0;
			int32 ConsecutiveHoles = 0;

			for (int32 i = 0; i < kMaxArrayWalkSlots && Decoded < kNameSampleCount; i++)
			{
				const uintptr_t SlotAddr = FirstChunk + static_cast<uintptr_t>(i) * kPtrSize;

				uintptr_t EntryAddr = 0;
				if (!SafeRead(SlotAddr, EntryAddr))
				{
					if (OutStopReason)
						*OutStopReason = fmt::format("WalkArrayEntries: Slot [{}] at 0x{:X} is not readable", i, SlotAddr);
					break;
				}

				EntryAddr = MD7::Globals::GDecryptCallbacks.NameStorage.Entry({.Address = SlotAddr, .Index = i, .RawValue = EntryAddr});

				/*
				 * A null slot is a hole, not the end. The engine registers hardcoded EName
				 * values at fixed indices and that enum has gaps, so the low range of a name
				 * array is legitimately sparse. Only a long unbroken run of nulls means the
				 * populated range is genuinely over.
				 */
				if (!IsReadable(EntryAddr))
				{
					if (++ConsecutiveHoles >= kMaxConsecutiveHoles)
					{
						if (OutStopReason)
							*OutStopReason = fmt::format("WalkArrayEntries: {} consecutive empty slots ending at [{}]", ConsecutiveHoles, i);
						break;
					}

					continue;
				}

				uint32 IndexField = 0;
				if (!SafeReadDecrypted(EntryAddr + Layout.FNameEntry.Index, IndexField, MD7::Globals::GDecryptCallbacks.NameArray.FNameEntry.Index))
				{
					if (OutStopReason)
						*OutStopReason = fmt::format("WalkArrayEntries: Entry [{}] at 0x{:X} has no readable index field at +0x{:X}", i, EntryAddr, Layout.FNameEntry.Index);
					break;
				}

				ConsecutiveHoles = 0;

				if (static_cast<int32>(IndexField >> 1) != i)
				{
					if (OutStopReason)
						*OutStopReason = fmt::format("WalkArrayEntries: Entry [{}] at 0x{:X} reports index {} instead", i, EntryAddr, IndexField >> 1);
					return 0;
				}

				// The index field agreeing with the slot is the structural proof, so the entry
				// counts here. Whether its text is readable is bonus evidence gathered below.
				Decoded++;

				if (Layout.FNameEntry.GetIsWide ? Layout.FNameEntry.GetIsWide(IndexField) : (IndexField & 1))
					continue;

				const std::string Name = ReadDecryptedName(EntryAddr + Layout.FNameEntry.String, kMaxNameLen);
				if (!IsPlausibleNameText(Name))
				{
					// Entry 0 is the one name whose value is known, so it must decode.
					if (i == 0)
						return 0;

					continue;
				}

				if (i == 0 && Name != "None")
					return 0;

				if (OutNames)
					OutNames->push_back(Name);
			}

			return Decoded;
		}

		/*
		 * The chunk pointer array occupies the head of the struct, so NumElements routinely
		 * sits past the normal header window and every value there looks like a pointer.
		 * A candidate is accepted only when it behaves like the count: the entry just below
		 * it resolves and entries past it do not. The margin keeps the probe race-free.
		 */
		int32 DiscoverArrayNumElements(uintptr_t Root, uintptr_t ChunksBase, const FNameArrayLayout& Layout, int32 AllocatedChunkCount, int32 ScanSize)
		{
			if (Layout.ElementsPerChunk <= 0)
				return -1;

			std::vector<uint8_t> Wide;
			if (ReadBlockBestEffort(Root, Wide, static_cast<size_t>(ScanSize)) == 0)
				return -1;

			auto EntryAt = [ChunksBase, &Layout](int32 Index) -> uintptr_t
			{
				const int32 ChunkIdx = Index / Layout.ElementsPerChunk;
				const int32 InChunk  = Index % Layout.ElementsPerChunk;

				const uintptr_t ChunkSlot = ChunksBase + static_cast<uintptr_t>(ChunkIdx) * kPtrSize;

				uintptr_t ChunkAddr = 0;
				if (!SafeRead(ChunkSlot, ChunkAddr))
					return 0;

				ChunkAddr = MD7::Globals::GDecryptCallbacks.NameStorage.Chunk({.Address = ChunkSlot, .Index = ChunkIdx, .RawValue = ChunkAddr});

				if (!IsReadable(ChunkAddr))
					return 0;

				const uintptr_t EntrySlot = ChunkAddr + static_cast<uintptr_t>(InChunk) * kPtrSize;

				uintptr_t EntryAddr = 0;
				if (!SafeRead(EntrySlot, EntryAddr))
					return 0;

				return MD7::Globals::GDecryptCallbacks.NameStorage.Entry({.Address = EntrySlot, .Index = InChunk, .RawValue = EntryAddr});
			};

			// The last live entry must both resolve and report its own index. Requiring the
			// stored index keeps this specific across a window wide enough to clear the table.
			auto IsLiveEntry = [&EntryAt, &Layout](int32 Index) -> bool
			{
				const uintptr_t EntryAddr = EntryAt(Index);
				if (!IsReadable(EntryAddr))
					return false;

				uint32 IndexField = 0;
				return SafeReadDecrypted(EntryAddr + Layout.FNameEntry.Index, IndexField, MD7::Globals::GDecryptCallbacks.NameArray.FNameEntry.Index) && static_cast<int32>(IndexField >> 1) == Index;
			};

			// The already-allocated chunk pointers occupy
			// [Layout.Chunks, Layout.Chunks + AllocatedChunkCount * sizeof(uintptr_t)) and are
			// known to hold pointers, not a counter. Reinterpreting their raw bytes as an int32
			// (e.g. a pointer's high 32 bits) can coincidentally look exactly like a plausible,
			// small element count, so that range is excluded from the scan.
			const size_t ChunksFieldBegin = static_cast<size_t>(Layout.Chunks);
			const size_t ChunksFieldEnd   = ChunksFieldBegin + static_cast<size_t>(std::max(1, AllocatedChunkCount)) * sizeof(uintptr_t);

			for (size_t Offset = 0; Offset + sizeof(int32) <= Wide.size(); Offset += sizeof(int32))
			{
				if (Offset + sizeof(int32) > ChunksFieldBegin && Offset < ChunksFieldEnd)
					continue;

				const int32 Value = MD7::Globals::GDecryptCallbacks.NameArray.NumElements({.Address = Root + Offset, .RawValue = PeekInt32(Wide, Offset)});
				if (Value < kMinNameCount || Value > kMaxNameElements)
					continue;

				// The final slots can be holes, so the last live entry is looked for just below
				// the count rather than demanded exactly at it.
				bool bFoundLast = false;
				for (int32 Back = 1; Back <= kMaxConsecutiveHoles && !bFoundLast; Back++)
				{
					if (Value - Back < 0)
						break;

					bFoundLast = IsLiveEntry(Value - Back);
				}

				if (!bFoundLast)
					continue;

				bool bTailEmpty = true;
				for (int32 i = 0; i < kNameTailProbe && bTailEmpty; i++)
				{
					const int64 PastIndex = static_cast<int64>(Value) + kNameTailMargin + i;
					if (PastIndex <= kMaxNameElements && IsLiveEntry(static_cast<int32>(PastIndex)))
						bTailEmpty = false;
				}

				if (bTailEmpty)
					return static_cast<int32>(Offset);
			}

			return -1;
		}

		/// @copydoc EnumeratePoolCandidates
		bool EnumerateArrayCandidates(uintptr_t Root, const std::vector<uint8_t>& Header, const FNamesOptions& Options, std::vector<FNamesCandidate>& Out, std::vector<std::string>& Details)
		{
			bool bAnyChunks = false;

			for (const FPointerRun& Run : CollectPointerRuns(Header))
			{
				const uintptr_t ChunksBase = Root + Run.Offset;

				uintptr_t FirstChunk = 0;
				if (!SafeRead(ChunksBase, FirstChunk))
					continue;

				FirstChunk = MD7::Globals::GDecryptCallbacks.NameStorage.Chunk({.Address = ChunksBase, .Index = 0, .RawValue = FirstChunk});

				if (!IsReadable(FirstChunk))
					continue;

				uintptr_t FirstEntry = 0;
				if (!SafeRead(FirstChunk, FirstEntry))
					continue;

				FirstEntry = MD7::Globals::GDecryptCallbacks.NameStorage.Entry({.Address = FirstChunk, .Index = 0, .RawValue = FirstEntry});

				if (!StartsWithNoneEntry(FirstEntry))
					continue;

				bAnyChunks = true;

				FNameArrayLayout Layout;
				Layout.Chunks = Run.Offset;

				if (!DiscoverArrayEntryLayout(FirstChunk, &Layout))
				{
					Reject(Details, fmt::format("Array: Chunks@+0x{:X}, no index field reported (Index << 1) consistently", Run.Offset));
					continue;
				}

				const int32 ChunkCount       = CountReadableChunkPointers(ChunksBase, MD7::Globals::GDecryptCallbacks.NameStorage.Chunk);
				const int32 ElementsPerChunk = DiscoverNamesPerChunk(ChunksBase, ChunkCount, Layout);
				if (ElementsPerChunk <= 0)
				{
					Reject(Details, fmt::format("Array: Chunks@+0x{:X}, ElementsPerChunk not resolvable", Run.Offset));
					continue;
				}
				Layout.ElementsPerChunk = ElementsPerChunk;

				// Nothing reads this offset - entries are walked until they run out - so a
				// miss is recorded and the candidate carries on rather than being discarded.
				const int32 NumElementsScanSize = Options.ScanSize.value_or(kArrayNumElementsScanSize);
				Layout.NumElements              = DiscoverArrayNumElements(Root, ChunksBase, Layout, ChunkCount, NumElementsScanSize);
				if (Layout.NumElements == -1)
				{
					Reject(Details, fmt::format("Array: Chunks@+0x{:X} EPC=0x{:X} chunks={}, no int32 within 0x{:X} bytes behaved like NumElements - optional, continuing", Run.Offset, ElementsPerChunk, ChunkCount, NumElementsScanSize));
				}

				std::vector<std::string> Names;
				const int32 Decoded    = WalkArrayEntries(FirstChunk, Layout, &Names, nullptr);
				const double WalkRatio = static_cast<double>(Decoded) / static_cast<double>(kNameSampleCount);
				const bool bNoneAtZero = !Names.empty() && Names[0] == "None";
				const int32 KnownHits  = CountKnownNameHits(Names);

				if (!bNoneAtZero)
				{
					Reject(Details, fmt::format("Array: Chunks@+0x{:X}, entry 0 did not decode to \"None\"", Run.Offset));
					continue;
				}

				double CrossRatio = -1.0;
				if (Options.bEnableCrossValidation)
				{
					const FNameArrayLayout Snapshot = Layout;
					CrossRatio                      = CrossValidateWithObjects([&Snapshot, ChunksBase](int32 Index) -> std::string
					{
						const int32 ChunkIdx = Index / Snapshot.ElementsPerChunk;
						const int32 InChunk  = Index % Snapshot.ElementsPerChunk;

						const uintptr_t ChunkSlot = ChunksBase + static_cast<uintptr_t>(ChunkIdx) * kPtrSize;

						uintptr_t ChunkAddr = 0;
						if (!SafeRead(ChunkSlot, ChunkAddr))
							return {};

						ChunkAddr = MD7::Globals::GDecryptCallbacks.NameStorage.Chunk({.Address = ChunkSlot, .Index = ChunkIdx, .RawValue = ChunkAddr});

						if (!IsReadable(ChunkAddr))
							return {};

						const uintptr_t EntrySlot = ChunkAddr + static_cast<uintptr_t>(InChunk) * kPtrSize;

						uintptr_t EntryAddr = 0;
						if (!SafeRead(EntrySlot, EntryAddr))
							return {};

						EntryAddr = MD7::Globals::GDecryptCallbacks.NameStorage.Entry({.Address = EntrySlot, .Index = InChunk, .RawValue = EntryAddr});

						if (!IsReadable(EntryAddr))
							return {};

						return ReadDecryptedName(EntryAddr + Snapshot.FNameEntry.String, kMaxNameLen);
					});
				}

				FNamesCandidate Candidate;
				Candidate.Type          = ENamesType::Array;
				Candidate.Confidence    = CombineNamesScore(WalkRatio, KnownHits, CrossRatio, bNoneAtZero);
				Candidate.SamplesTested = kNameSampleCount;
				Candidate.SamplesValid  = Decoded;
				Candidate.Summary       = fmt::format("Array: Chunks@+0x{:X} EPC=0x{:X} {} Entry(index +0x{:X}, string +0x{:X}), {}/{} entries decoded, {} known",
				                                      Layout.Chunks,
				                                      Layout.ElementsPerChunk,
				                                      Layout.NumElements != -1 ? fmt::format("Num@+0x{:X}", Layout.NumElements) : "Num=absent",
				                                      Layout.FNameEntry.Index,
				                                      Layout.FNameEntry.String,
				                                      Decoded,
				                                      kNameSampleCount,
				                                      KnownHits);
				Candidate.Layout        = std::make_unique<FNameArrayLayout>(Layout);
				Out.push_back(std::move(Candidate));
			}

			if (!bAnyChunks)
				Reject(Details, fmt::format("Array: No pointer run at root 0x{:X} led to an entry starting with \"None\"", Root));

			return bAnyChunks;
		}

	} // namespace

	FObjectsDetectionResult DetectObjectsLayout(uintptr_t CandidateAddress, const FObjectsOptions& Options)
	{
		FObjectsDetectionResult Result;

		if (!IsReadable(CandidateAddress))
		{
			Result.Summary = fmt::format("0x{:X} is not readable", CandidateAddress);
			return Result;
		}

		const bool bRequireFixed   = Options.HintMode == EHintMode::Require && Options.ObjectsTypeHint == EObjectsType::Array;
		const bool bRequireChunked = Options.HintMode == EHintMode::Require && Options.ObjectsTypeHint == EObjectsType::Chunked;

		std::vector<FObjectsCandidate> Candidates;
		bool bFoundAnchor = false;

		for (uintptr_t Root : BuildObjectRoots(CandidateAddress))
		{
			std::vector<uint8_t> Header;
			if (!ReadBlock(Root, Header, static_cast<size_t>(Options.ScanSize.value_or(kHeaderReadSize))))
				continue;

			if (!bRequireFixed)
				bFoundAnchor |= EnumerateChunkedCandidates(Root, Header, Options, Candidates, Result.Details);

			if (!bRequireChunked)
				bFoundAnchor |= EnumerateFixedCandidates(Root, Header, Options, Candidates, Result.Details);
		}

		if (Candidates.empty())
		{
			Result.Summary = bFoundAnchor
			                     ? fmt::format("0x{:X} holds object items, but no Objects/NumObjects pair described them", CandidateAddress)
			                     : fmt::format("0x{:X} does not look like an object array", CandidateAddress);

			// Only dump when an item stride actually held; the analyzer probes many
			// unrelated addresses and dumping each one buries the failure that matters.
			if (bFoundAnchor)
				DumpCandidateMemory(CandidateAddress, "GObjects");

			return Result;
		}

		// A Prefer hint nudges its type but cannot outvote materially stronger evidence.
		FObjectsCandidate* Best = nullptr;
		for (FObjectsCandidate& Candidate : Candidates)
		{
			double Effective = Candidate.Confidence;
			if (Options.HintMode == EHintMode::Prefer && Options.ObjectsTypeHint == Candidate.Type)
				Effective += kHintTieBreakBonus;

			if (!Best)
			{
				Best = &Candidate;
				continue;
			}

			double BestEffective = Best->Confidence;
			if (Options.HintMode == EHintMode::Prefer && Options.ObjectsTypeHint == Best->Type)
				BestEffective += kHintTieBreakBonus;

			if (Effective > BestEffective)
				Best = &Candidate;
		}

		for (const FObjectsCandidate& Candidate : Candidates)
		{
			Result.Details.push_back(fmt::format("{} {} - {:.1f}% confidence",
			                                     &Candidate == Best ? "[best]" : "      ",
			                                     Candidate.Summary,
			                                     Candidate.Confidence * 100.0));
		}

		const char* TypeName = Best->Type == EObjectsType::Chunked ? "FChunkedFixedUObjectArray" : "FFixedUObjectArray";

		if (Best->Confidence < Options.MinimumConfidence)
		{
			Result.Summary = fmt::format("Best of {} candidate(s) was {} at {:.1f}%, below the {:.1f}% threshold",
			                             Candidates.size(),
			                             TypeName,
			                             Best->Confidence * 100.0,
			                             Options.MinimumConfidence * 100.0);
			return Result;
		}

		if (!Best->Layout || !Best->Layout->IsValid())
		{
			Result.Summary = fmt::format("Best candidate {} is missing required offsets", TypeName);
			return Result;
		}

		Result.bSuccess   = true;
		Result.Confidence = Best->Confidence;
		Result.Layout     = std::move(Best->Layout);
		Result.Summary    = fmt::format("{} at 0x{:X}, {}/{} samples valid ({:.1f}% confidence, {} candidate(s) considered)",
		                                TypeName,
		                                CandidateAddress,
		                                Best->SamplesValid,
		                                Best->SamplesTested,
		                                Best->Confidence * 100.0,
		                                Candidates.size());

		return Result;
	}

	int32 FindPoolBlocksOffset(uintptr_t NamesPtr, size_t ScanLimit, uint32 BlockBytes, const std::function<bool(uintptr_t)>& IsFirstBlock, std::string* OutError)
	{
		// FNameMaxBlocks: the allocator's Blocks array never holds more.
		constexpr uint32 kMaxBlocks = 0x2000;

		std::vector<uint8> Pool(ScanLimit + (kMaxBlocks + 2) * sizeof(uintptr_t));
		const size_t Got = MD7::Globals::GMemory->ReadBytes(NamesPtr, Pool.data(), Pool.size());

		const auto Load32 = [&Pool](size_t Offset)
		{
			uint32 Value;
			std::memcpy(&Value, Pool.data() + Offset, sizeof(Value));
			return Value;
		};

		const auto LoadPtr = [&Pool](size_t Offset)
		{
			uintptr_t Value;
			std::memcpy(&Value, Pool.data() + Offset, sizeof(Value));
			return Value;
		};

		int32 Found = -1;

		for (size_t Offset = sizeof(uintptr_t); Offset < std::min(Got, ScanLimit); Offset += sizeof(uintptr_t))
		{
			const uint32 CurrentBlock = Load32(Offset - 2 * sizeof(uint32));
			const uint32 ByteCursor   = Load32(Offset - sizeof(uint32));

			if (CurrentBlock >= kMaxBlocks || ByteCursor == 0 || ByteCursor > BlockBytes)
				continue;

			if (Offset + (CurrentBlock + 2) * sizeof(uintptr_t) > Got)
				continue;

			bool bAllocatedRun = LoadPtr(Offset + (CurrentBlock + 1) * sizeof(uintptr_t)) == 0;

			for (uint32 Block = 0; bAllocatedRun && Block <= CurrentBlock; Block++)
				bAllocatedRun = LoadPtr(Offset + Block * sizeof(uintptr_t)) != 0;

			if (!bAllocatedRun || !MD7::Globals::GMemory->IsAddressReadable(LoadPtr(Offset)) || !IsFirstBlock(LoadPtr(Offset)))
				continue;

			if (Found >= 0)
			{
				if (OutError)
					*OutError = fmt::format("Both +0x{:X} and +0x{:X} hold a confirmed block array.", Found, Offset);

				return -1;
			}

			Found = static_cast<int32>(Offset);
		}

		if (Found < 0 && OutError)
			*OutError = fmt::format("No block array in the first 0x{:X} bytes at 0x{:X} passed the first-block check.", ScanLimit, NamesPtr);

		return Found;
	}

	namespace
	{
		/*
		 * Orders the two int32 fields of a redirect entry (header length 0). The base index names an earlier
		 * entry that holds characters, while a Number read in its place mostly lands mid-entry or on another
		 * redirect. Walking past redirects needs their size, so this runs only when GetEntryByteSize is known.
		 */
		void DetectRedirectFieldOrder(uintptr_t Root, FNamePoolLayout& Layout)
		{
			constexpr int32 kMaxBlocks   = 0x2000;
			constexpr int32 kMinSamples  = 16;
			constexpr int32 kMinSharePct = 90;

			auto& Entry = Layout.FNameEntry;

			if (!Entry.GetEntryByteSize || Entry.Stride <= 0 || Layout.Blocks < 0 || Layout.MaxChunkIndex < 0)
				return;

			int32 MaxChunkIndex = -1;
			if (!SafeRead(Root + Layout.MaxChunkIndex, MaxChunkIndex) || MaxChunkIndex < 0 || MaxChunkIndex >= kMaxBlocks)
				return;

			int32 ByteCursor = -1;
			if (Layout.ByteCursor >= 0)
				SafeRead(Root + Layout.ByteCursor, ByteCursor);

			const int32 FirstOffset    = Entry.GetRedirectBaseIndexOffset();
			const int32 SecondOffset   = FirstOffset + static_cast<int32>(sizeof(int32));
			const uintptr_t Stride     = static_cast<uintptr_t>(Entry.Stride);
			const uintptr_t BlockBytes = (uintptr_t(1) << Layout.BlocksBit) * Stride;

			struct FSample
			{
				int32 Index;
				int32 First;
				int32 Second;
			};

			std::vector<bool> IsNameStart(static_cast<size_t>(MaxChunkIndex + 1) << Layout.BlocksBit);
			std::vector<FSample> Samples;

			for (int32 Block = 0; Block <= MaxChunkIndex; Block++)
			{
				const uintptr_t Slot = Root + Layout.Blocks + Block * sizeof(uintptr_t);

				uintptr_t BlockStart = 0;
				if (!SafeRead(Slot, BlockStart))
					break;

				BlockStart = MD7::Globals::GDecryptCallbacks.NameStorage.Chunk({.Address = Slot, .Index = Block, .RawValue = BlockStart});

				const uintptr_t End = (Block == MaxChunkIndex && ByteCursor > 0) ? std::min(static_cast<uintptr_t>(ByteCursor), BlockBytes) : BlockBytes;

				for (uintptr_t Offset = 0; Offset < End;)
				{
					const int32 InBlock       = static_cast<int32>(Offset / Stride);
					const uintptr_t RawEntry  = BlockStart + Offset;
					const uintptr_t EntryAddr = MD7::Globals::GDecryptCallbacks.NameStorage.Entry({.Address = RawEntry, .Index = InBlock, .RawValue = RawEntry});

					uint16 Header = 0;
					if (!SafeReadDecrypted(EntryAddr + Entry.Header, Header, MD7::Globals::GDecryptCallbacks.NamePool.FNameEntry.Header))
						break;

					const int32 NameLen = Entry.GetLength(Header);
					const int32 Index   = (Block << Layout.BlocksBit) | InBlock;

					if (Entry.IsRedirectPadding(EntryAddr, NameLen))
					{
						Offset += Stride;
						continue;
					}

					// The allocator starts a new block for an entry that does not fit, so a shorter tail is unused
					// and its fields would lie past the block, in memory that may be unmapped.
					const int32 EntryBytes = Entry.GetEntryByteSize(Header, NameLen, Entry.GetIsWide(Header));
					if (EntryBytes <= 0 || Offset + static_cast<uintptr_t>(EntryBytes) > End)
						break;

					if (NameLen == 0)
					{
						int32 First  = 0;
						int32 Second = 0;
						if (!SafeRead(EntryAddr + FirstOffset, First) || !SafeRead(EntryAddr + SecondOffset, Second))
							break;

						// The unused end of a block reads as an all-zero record.
						if (First == 0 && Second == 0)
							break;

						Samples.push_back({Index, First, Second});
					}
					else
					{
						IsNameStart[Index] = true;
					}

					Offset += (static_cast<uintptr_t>(EntryBytes) + Stride - 1) / Stride * Stride;
				}
			}

			const auto NamesEarlierEntry = [&IsNameStart](int32 Candidate, int32 Index)
			{ return Candidate >= 0 && Candidate < Index && IsNameStart[static_cast<size_t>(Candidate)]; };

			int32 FirstVotes  = 0;
			int32 SecondVotes = 0;

			for (const FSample& Sample : Samples)
			{
				FirstVotes += NamesEarlierEntry(Sample.First, Sample.Index);
				SecondVotes += NamesEarlierEntry(Sample.Second, Sample.Index);
			}

			const int32 NumSamples = static_cast<int32>(Samples.size());

			// Redirects exist only in builds with outline numbers (some UE5 configurations).
			if (NumSamples == 0)
			{
				MD7::Globals::GLogger.FmtWrite(ELogLevel::Debug, "DetectRedirectFieldOrder: No redirect entries in the pool.\n");
				return;
			}

			const bool bFirstHolds = NumSamples >= kMinSamples && FirstVotes * 100 >= NumSamples * kMinSharePct;
			const bool bSecondHolds = NumSamples >= kMinSamples && SecondVotes * 100 >= NumSamples * kMinSharePct;
			const bool bSwapped     = bSecondHolds && !bFirstHolds;

			if (bSwapped)
			{
				Entry.RedirectBaseIndex = SecondOffset;
				Entry.RedirectNumber    = FirstOffset;
			}

			const ELogLevel Level = bFirstHolds != bSecondHolds ? ELogLevel::Info : ELogLevel::Warning;
			MD7::Globals::GLogger.FmtWrite(Level, "DetectRedirectFieldOrder: {}/{} redirects name an earlier entry through +0x{:X}, {} through +0x{:X}; {}, base index at +0x{:X}, Number at +0x{:X}.\n",
			                               FirstVotes, NumSamples, FirstOffset, SecondVotes, SecondOffset,
			                               bFirstHolds != bSecondHolds ? "detected" : "inconclusive, keeping the engine order",
			                               Entry.GetRedirectBaseIndexOffset(), Entry.GetRedirectNumberOffset());
		}
	} // namespace

	FNamesDetectionResult DetectNamesLayout(uintptr_t CandidateAddress, const FNamesOptions& Options)
	{
		FNamesDetectionResult Result;

		if (!IsReadable(CandidateAddress))
		{
			Result.Summary = fmt::format("0x{:X} is not readable", CandidateAddress);
			return Result;
		}

		const bool bRequireArray = Options.HintMode == EHintMode::Require && Options.NamesTypeHint == ENamesType::Array;
		const bool bRequirePool  = Options.HintMode == EHintMode::Require && Options.NamesTypeHint == ENamesType::Pool;

		// Offsets are returned relative to the supplied address, so the candidate is the
		// only usable root; Generator already retries detection on the dereferenced form.
		std::vector<uintptr_t> Roots;
		Roots.push_back(CandidateAddress);

		std::vector<FNamesCandidate> Candidates;
		bool bFoundAnchor = false;

		for (uintptr_t Root : Roots)
		{
			// Best effort rather than all-or-nothing: a names struct near the end of its mapping
			// cannot supply the full window, and a short read still reaches offsets a 0x100
			// header never would.
			std::vector<uint8_t> Header;
			const size_t ScanSize = static_cast<size_t>(Options.ScanSize.value_or(kNamesPointerScanSize));
			if (ReadBlockBestEffort(Root, Header, ScanSize) == 0)
				continue;

			if (!bRequireArray)
				bFoundAnchor |= EnumeratePoolCandidates(Root, Header, Options, Candidates, Result.Details);

			if (!bRequirePool)
				bFoundAnchor |= EnumerateArrayCandidates(Root, Header, Options, Candidates, Result.Details);
		}

		if (Candidates.empty())
		{
			Result.Summary = bFoundAnchor
			                     ? fmt::format("0x{:X} reaches a \"None\" entry, but no entry layout decoded the names that follow", CandidateAddress)
			                     : fmt::format("0x{:X} does not look like a name table", CandidateAddress);

			// Only dump when the candidate actually looked like a names structure. The
			// analyzer probes many unrelated addresses and dumping each one buries the
			// failure that matters.
			if (bFoundAnchor)
				DumpCandidateMemory(CandidateAddress, "GNames");

			return Result;
		}

		FNamesCandidate* Best = nullptr;
		for (FNamesCandidate& Candidate : Candidates)
		{
			double Effective = Candidate.Confidence;
			if (Options.HintMode == EHintMode::Prefer && Options.NamesTypeHint == Candidate.Type)
				Effective += kHintTieBreakBonus;

			if (!Best)
			{
				Best = &Candidate;
				continue;
			}

			double BestEffective = Best->Confidence;
			if (Options.HintMode == EHintMode::Prefer && Options.NamesTypeHint == Best->Type)
				BestEffective += kHintTieBreakBonus;

			if (Effective > BestEffective)
				Best = &Candidate;
		}

		for (const FNamesCandidate& Candidate : Candidates)
		{
			Result.Details.push_back(fmt::format("{} {} - {:.1f}% confidence",
			                                     &Candidate == Best ? "[best]" : "      ",
			                                     Candidate.Summary,
			                                     Candidate.Confidence * 100.0));
		}

		const char* TypeName = Best->Type == ENamesType::Pool ? "FNamePool" : "TNameEntryArray";

		if (Best->Confidence < Options.MinimumConfidence)
		{
			Result.Summary = fmt::format("Best of {} candidate(s) was {} at {:.1f}%, below the {:.1f}% threshold",
			                             Candidates.size(),
			                             TypeName,
			                             Best->Confidence * 100.0,
			                             Options.MinimumConfidence * 100.0);
			return Result;
		}

		if (!Best->Layout || !Best->Layout->IsValid())
		{
			Result.Summary = fmt::format("Best candidate {} is missing required offsets", TypeName);
			return Result;
		}

		Result.bSuccess   = true;
		Result.Confidence = Best->Confidence;
		Result.Layout     = std::move(Best->Layout);

		if (Result.Layout->GetType() == ENamesType::Pool)
		{
			FNamePoolLayout* Pool = static_cast<FNamePoolLayout*>(Result.Layout.get());
			if (Options.Pool.GetLength)
			{
				Pool->FNameEntry.GetLength   = Options.Pool.GetLength;
				Pool->FNameEntry.LengthShift = -1;
			}
			if (Options.Pool.GetIsWide)
			{
				Pool->FNameEntry.GetIsWide = Options.Pool.GetIsWide;
				Pool->FNameEntry.WideMask  = -1;
			}
			if (Options.Pool.GetEntryByteSize)
				Pool->FNameEntry.GetEntryByteSize = Options.Pool.GetEntryByteSize;
			if (Options.Pool.Stride)
				Pool->FNameEntry.Stride = *Options.Pool.Stride;

			DetectRedirectFieldOrder(CandidateAddress, *Pool);
		}
		else
		{
			FNameArrayLayout* Arr = static_cast<FNameArrayLayout*>(Result.Layout.get());
			if (Options.Array.GetIsWide)
			{
				Arr->FNameEntry.GetIsWide = Options.Array.GetIsWide;
				Arr->FNameEntry.WideMask  = -1;
			}
		}

		Result.Summary = fmt::format("{} at 0x{:X}, {}/{} entries decoded ({:.1f}% confidence, {} candidate(s) considered)",
		                             TypeName,
		                             CandidateAddress,
		                             Best->SamplesValid,
		                             Best->SamplesTested,
		                             Best->Confidence * 100.0,
		                             Candidates.size());

		return Result;
	}

	FObjectsTestResult TestObjectsLayout(uintptr_t CandidateAddress, const IObjectsLayout* Layout, const FObjectsOptions& Options)
	{
		FObjectsTestResult Result;

		if (!Layout || !Layout->IsValid())
		{
			Result.Summary = "Layout is null or structurally incomplete";
			return Result;
		}

		if (!IsReadable(CandidateAddress))
		{
			Result.Summary = fmt::format("0x{:X} is not readable", CandidateAddress);
			return Result;
		}

		FItemLayout Item;
		FItemAddrFn AddrFn;
		int32 Num             = 0;
		int32 ChunkedCapIndex = -1;

		if (Layout->GetType() == EObjectsType::Array)
		{
			const FFixedUObjectArrayLayout& L = *static_cast<const FFixedUObjectArrayLayout*>(Layout);

			uintptr_t ItemsBase = 0;
			if (!SafeReadDecrypted(CandidateAddress + L.Objects, ItemsBase, MD7::Globals::GDecryptCallbacks.FixedObjects.Objects) || !IsReadable(ItemsBase))
			{
				Result.Summary = fmt::format("Objects@+0x{:X} did not yield a readable item array", L.Objects);
				return Result;
			}

			if (!SafeReadDecrypted(CandidateAddress + L.NumObjects, Num, MD7::Globals::GDecryptCallbacks.FixedObjects.NumObjects) || Num < kMinObjectCount || Num > kMaxObjectCount)
			{
				Result.Summary = fmt::format("NumObjects@+0x{:X} = {} is outside [{}, {}]", L.NumObjects, Num, kMinObjectCount, kMaxObjectCount);
				return Result;
			}

			Item.ObjectOffset  = L.FUObjectItem.Object;
			Item.ItemSize      = L.FUObjectItem.Size;
			Item.DecryptObject = MD7::Globals::GDecryptCallbacks.FixedObjects.FUObjectItem.Object;
			AddrFn             = [ItemsBase](int32 Index, int32 ItemSize) -> uintptr_t
			{ return GetFixedItemAddr(ItemsBase, ItemSize, Index); };

			Result.Details.push_back(fmt::format("Applied FFixedUObjectArray: Objects@+0x{:X} -> 0x{:X}, NumObjects@+0x{:X}={}, Item(+0x{:X}, stride 0x{:X})",
			                                     L.Objects,
			                                     ItemsBase,
			                                     L.NumObjects,
			                                     Num,
			                                     L.FUObjectItem.Object,
			                                     L.FUObjectItem.Size));
		}
		else
		{
			const FChunkedUObjectArrayLayout& L = *static_cast<const FChunkedUObjectArrayLayout*>(Layout);

			uintptr_t ChunksBase = 0;
			if (!SafeReadDecrypted(CandidateAddress + L.Objects, ChunksBase, MD7::Globals::GDecryptCallbacks.ChunkedObjects.Objects) || !IsReadable(ChunksBase))
			{
				Result.Summary = fmt::format("Objects@+0x{:X} did not yield a readable chunk table", L.Objects);
				return Result;
			}

			if (!SafeReadDecrypted(CandidateAddress + L.NumElements, Num, MD7::Globals::GDecryptCallbacks.ChunkedObjects.NumElements) || Num < kMinObjectCount || Num > kMaxObjectCount)
			{
				Result.Summary = fmt::format("NumElements@+0x{:X} = {} is outside [{}, {}]", L.NumElements, Num, kMinObjectCount, kMaxObjectCount);
				return Result;
			}

			if (L.ElementsPerChunk <= 0)
			{
				Result.Summary = fmt::format("ElementsPerChunk = {} is not positive", L.ElementsPerChunk);
				return Result;
			}

			const int32 ElementsPerChunk = L.ElementsPerChunk;
			Item.ObjectOffset            = L.FUObjectItem.Object;
			Item.ItemSize                = L.FUObjectItem.Size;
			Item.DecryptObject           = MD7::Globals::GDecryptCallbacks.ChunkedObjects.FUObjectItem.Object;
			AddrFn                       = [ChunksBase, ElementsPerChunk](int32 Index, int32 ItemSize) -> uintptr_t
			{ return GetChunkedItemAddr(ChunksBase, ElementsPerChunk, ItemSize, Index); };

			ChunkedCapIndex = CountReadableChunkPointers(ChunksBase, MD7::Globals::GDecryptCallbacks.ChunkedObjects.Chunk) * ElementsPerChunk;

			Result.Details.push_back(fmt::format("Applied FChunkedFixedUObjectArray: Objects@+0x{:X} -> 0x{:X}, NumElements@+0x{:X}={}, EPC=0x{:X}, Item(+0x{:X}, stride 0x{:X})",
			                                     L.Objects,
			                                     ChunksBase,
			                                     L.NumElements,
			                                     Num,
			                                     ElementsPerChunk,
			                                     L.FUObjectItem.Object,
			                                     L.FUObjectItem.Size));
		}

		// The supplied item Object offset must resolve to real UObjects, and the supplied
		// stride must keep them aligned. The InternalIndex offset is derived rather than
		// supplied, so it is located here purely to make the per-sample check meaningful.
		if (!VerifyItemLayout(AddrFn, Num, &Item))
		{
			Result.Summary = fmt::format("Item stride 0x{:X} with object at +0x{:X} did not hold across samples", Item.ItemSize, Item.ObjectOffset);
			return Result;
		}

		const int32 SampleBudget = std::min(Options.MaxSamples, kTestSampleCount);
		double Ratio             = ScoreObjectSamples(AddrFn, Item, Num, SampleBudget, &Result.SamplesTested, &Result.SamplesValid);

		// Same fallback as EnumerateChunkedCandidates, since this can be the exact layout
		// that just passed there. Use the bigger Options.MaxSamples budget here, not the
		// fast path's smaller SampleBudget - with too few samples on a sparse target, the
		// fallback can flip a real pass back into a fail.
		if (Ratio < kTestMinValidRatio && ChunkedCapIndex > 0)
		{
			int32 BoundaryTested       = 0;
			int32 BoundaryValid        = 0;
			const double BoundaryRatio = ScoreBoundaryDensity(AddrFn, Item, Num, kBoundaryWindowSize, Options.MaxSamples, &BoundaryTested, &BoundaryValid);

			if (BoundaryRatio >= kTestMinValidRatio)
			{
				Ratio                = BoundaryRatio;
				Result.SamplesTested = BoundaryTested;
				Result.SamplesValid  = BoundaryValid;
			}
			else
			{
				const int32 ObservedMaxValidIndex = FindObservedMaxValidIndex(AddrFn, Item, ChunkedCapIndex, Options.MaxSamples);
				const double Closeness            = ObservedMaxValidIndex >= 0 ? static_cast<double>(ObservedMaxValidIndex) / static_cast<double>(Num) : 0.0;

				if (Closeness >= kMinCloseCandidateRatio && Result.SamplesValid >= kMinValidSamplesForCloseAccept)
					Ratio = Closeness;
			}
		}

		Result.Confidence = Ratio;
		Result.bValid     = Ratio >= kTestMinValidRatio;

		Result.Summary = Result.bValid
		                     ? fmt::format("{}/{} sampled slots held a valid object ({:.1f}%)", Result.SamplesValid, Result.SamplesTested, Ratio * 100.0)
		                     : fmt::format("Only {}/{} sampled slots held a valid object ({:.1f}%, need {:.1f}%)",
		                                   Result.SamplesValid,
		                                   Result.SamplesTested,
		                                   Ratio * 100.0,
		                                   kTestMinValidRatio * 100.0);

		return Result;
	}

	FNamesTestResult TestNamesLayout(uintptr_t CandidateAddress, const INamesLayout* Layout, const FNamesOptions& Options)
	{
		((void)Options);

		FNamesTestResult Result;

		if (!Layout || !Layout->IsValid())
		{
			Result.Summary = "Layout is null or structurally incomplete";
			return Result;
		}

		if (!IsReadable(CandidateAddress))
		{
			Result.Summary = fmt::format("0x{:X} is not readable", CandidateAddress);
			return Result;
		}

		std::vector<std::string> Names;

		// Implausible optional fields do not stop the walk, but they do invalidate the layout,
		// so they are collected rather than returned on.
		std::vector<std::string> Problems;

		if (Layout->GetType() == ENamesType::Pool)
		{
			const FNamePoolLayout& L = *static_cast<const FNamePoolLayout*>(Layout);

			uintptr_t FirstBlock = 0;
			if (!SafeReadDecrypted(CandidateAddress + L.Blocks, FirstBlock, MD7::Globals::GDecryptCallbacks.NameStorage.Chunk))
			{
				Result.Summary = fmt::format("Blocks@+0x{:X} did not yield a readable block", L.Blocks);
				return Result;
			}

			if (!IsReadable(FirstBlock))
			{
				Result.Summary = fmt::format("Blocks@+0x{:X} did not yield a readable block", L.Blocks);
				return Result;
			}

			if (L.BlocksBit < kBlocksBitMin || L.BlocksBit > kBlocksBitMax)
				Problems.push_back(fmt::format("BlocksBit 0x{:X} is outside the plausible range [0x{:X}, 0x{:X}]", L.BlocksBit, kBlocksBitMin, kBlocksBitMax));

			if (L.MaxChunkIndex != -1)
			{
				int32 MaxChunkIndex = 0;
				if (!SafeReadDecrypted(CandidateAddress + L.MaxChunkIndex, MaxChunkIndex, MD7::Globals::GDecryptCallbacks.NamePool.MaxChunkIndex) || MaxChunkIndex < 0)
					Problems.push_back(fmt::format("MaxChunkIndex@+0x{:X} = {} is negative", L.MaxChunkIndex, MaxChunkIndex));
			}

			if (L.ByteCursor != -1)
			{
				int32 ByteCursor = 0;
				if (!SafeReadDecrypted(CandidateAddress + L.ByteCursor, ByteCursor, MD7::Globals::GDecryptCallbacks.NamePool.ByteCursor) || ByteCursor < 0 || ByteCursor > kMaxByteCursor)
					Problems.push_back(fmt::format("ByteCursor@+0x{:X} = {} is outside [0, 0x{:X}]", L.ByteCursor, ByteCursor, kMaxByteCursor));
			}

			Result.SamplesTested = kTestSampleCount;
			Result.SamplesValid  = std::min(WalkPoolEntries(FirstBlock, L, &Names), kTestSampleCount);

			Result.Details.push_back(fmt::format("Applied FNamePool: Blocks@+0x{:X} -> 0x{:X}, BlocksBit=0x{:X}, Entry(header +0x{:X}, string +0x{:X}, stride {})",
			                                     L.Blocks,
			                                     FirstBlock,
			                                     L.BlocksBit,
			                                     L.FNameEntry.Header,
			                                     L.FNameEntry.String,
			                                     L.FNameEntry.Stride));
		}
		else
		{
			const FNameArrayLayout& L = *static_cast<const FNameArrayLayout*>(Layout);

			uintptr_t FirstChunk = 0;
			if (!SafeReadDecrypted(CandidateAddress + L.Chunks, FirstChunk, MD7::Globals::GDecryptCallbacks.NameStorage.Chunk))
			{
				Result.Summary = fmt::format("Chunks@+0x{:X} did not yield a readable chunk", L.Chunks);
				return Result;
			}

			if (!IsReadable(FirstChunk))
			{
				Result.Summary = fmt::format("Chunks@+0x{:X} did not yield a readable chunk", L.Chunks);
				return Result;
			}

			if (L.ElementsPerChunk <= 0)
			{
				Result.Summary = fmt::format("ElementsPerChunk = {} is not positive", L.ElementsPerChunk);
				return Result;
			}

			std::string StopReason;
			const int32 Walked = WalkArrayEntries(FirstChunk, L, &Names, &StopReason);

			Result.SamplesTested = kTestSampleCount;
			Result.SamplesValid  = std::min(Walked, kTestSampleCount);

			Result.Details.push_back(fmt::format("Applied TNameEntryArray: Chunks@+0x{:X} -> 0x{:X}, EPC=0x{:X}, Entry(index +0x{:X}, string +0x{:X})",
			                                     L.Chunks,
			                                     FirstChunk,
			                                     L.ElementsPerChunk,
			                                     L.FNameEntry.Index,
			                                     L.FNameEntry.String));

			if (!StopReason.empty())
			{
				Result.Details.push_back(fmt::format("Walk stopped after {} entries: {}", Walked, StopReason));

				// The slots around the stop, plus the chunk table itself, distinguish a
				// genuinely short chunk from a wrong ElementsPerChunk or a wrong base.
				const int32 First = std::max(0, Walked - 2);
				for (int32 i = First; i < First + 8; i++)
				{
					uintptr_t EntryAddr      = 0;
					const uintptr_t SlotAddr = FirstChunk + static_cast<uintptr_t>(i) * kPtrSize;
					SafeRead(SlotAddr, EntryAddr);
					EntryAddr = MD7::Globals::GDecryptCallbacks.NameStorage.Entry({.Address = SlotAddr, .Index = i, .RawValue = EntryAddr});

					uint32 IndexField    = 0;
					const bool bHasIndex = SafeRead(EntryAddr + L.FNameEntry.Index, IndexField);

					Result.Details.push_back(fmt::format("  Slot[{}] 0x{:X} -> 0x{:X}{}", i, SlotAddr, EntryAddr, bHasIndex ? fmt::format(" index={}", IndexField >> 1) : std::string(" <unreadable>")));
				}

				for (int32 i = 0; i < 6; i++)
				{
					uintptr_t ChunkAddr       = 0;
					const uintptr_t ChunkSlot = CandidateAddress + L.Chunks + static_cast<uintptr_t>(i) * kPtrSize;
					SafeRead(ChunkSlot, ChunkAddr);
					ChunkAddr = MD7::Globals::GDecryptCallbacks.NameStorage.Chunk({.Address = ChunkSlot, .Index = i, .RawValue = ChunkAddr});
					Result.Details.push_back(fmt::format("  Chunk[{}] 0x{:X} -> 0x{:X}", i, ChunkSlot, ChunkAddr));
				}
			}
		}

		if (Names.empty() || Names[0] != "None")
		{
			Result.Summary = "Entry 0 did not decode to \"None\"";
			return Result;
		}

		const double Ratio = Result.SamplesTested > 0 ? static_cast<double>(Result.SamplesValid) / static_cast<double>(Result.SamplesTested) : 0.0;

		Result.Confidence = Ratio;
		Result.bValid     = Problems.empty() && Ratio >= kTestMinValidRatio;

		if (Ratio < kTestMinValidRatio)
			Problems.push_back(fmt::format("Only {}/{} entries decoded ({:.1f}%, need {:.1f}%)",
			                               Result.SamplesValid,
			                               Result.SamplesTested,
			                               Ratio * 100.0,
			                               kTestMinValidRatio * 100.0));

		// Problems is non-empty whenever bValid is false, by the definition above.
		Result.Summary = Result.bValid
		                     ? fmt::format("Entry 0 reads \"None\", {}/{} sampled names decoded, {} matched known engine names",
		                                   Result.SamplesValid,
		                                   Result.SamplesTested,
		                                   CountKnownNameHits(Names))
		                     : Problems.front();

		for (std::string& Problem : Problems)
			Result.Details.push_back(std::move(Problem));

		return Result;
	}

	// ============================================================================
	//  Diagnostics
	// ============================================================================

	void DumpCandidateMemory(uintptr_t CandidateAddress, const std::string& Tag)
	{
		if (!IsReadable(CandidateAddress))
		{
			MD7::Globals::GLogger.FmtWrite(ELogLevel::Debug, "DumpCandidateMemory: [{}] 0x{:X} is not readable\n", Tag, CandidateAddress);
			return;
		}

		std::vector<uint8_t> Header;
		const size_t HeaderSize = ReadBlockBestEffort(CandidateAddress, Header, static_cast<size_t>(kDumpHeaderSize));
		if (HeaderSize == 0)
		{
			MD7::Globals::GLogger.FmtWrite(ELogLevel::Debug, "DumpCandidateMemory: [{}] 0x{:X} could not be read\n", Tag, CandidateAddress);
			return;
		}

		// The rows below carry only the tag, not the function name: at hundreds of lines per
		// dump the prefix would outweigh the data it labels.
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Debug, "DumpCandidateMemory: [{}] Dump of 0x{:X}, 0x{:X} bytes readable\n", Tag, CandidateAddress, HeaderSize);
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Debug, "[{}]   off     qword             ptr  i32[lo]      i32[hi]      ascii\n", Tag);

		// One line per pointer-sized slot: the raw qword, whether it resolves, and both
		// halves as int32 - every field the detector reasons about, in one view.
		// An inline chunk table is mostly unused, so zero runs are collapsed rather than
		// printed; without that the counters after the table drown in blank lines.
		int32 ZeroRunStart    = -1;
		const int32 DumpLimit = static_cast<int32>(HeaderSize);
		for (int32 Offset = 0; Offset + kPtrSize <= DumpLimit; Offset += kPtrSize)
		{
			const uintptr_t Qword = PeekPtr(Header, static_cast<size_t>(Offset));

			if (Qword == 0)
			{
				if (ZeroRunStart == -1)
					ZeroRunStart = Offset;
				continue;
			}

			if (ZeroRunStart != -1)
			{
				MD7::Globals::GLogger.FmtWrite(ELogLevel::Debug, "[{}]   +0x{:03X}..+0x{:03X}  all zero\n", Tag, ZeroRunStart, Offset - kPtrSize);
				ZeroRunStart = -1;
			}

			const int32 Low  = PeekInt32(Header, static_cast<size_t>(Offset));
			const int32 High = PeekInt32(Header, static_cast<size_t>(Offset + sizeof(int32)));

			std::string Ascii;
			for (int32 i = 0; i < kPtrSize; i++)
			{
				const uint8 Ch = Header[static_cast<size_t>(Offset + i)];
				Ascii.push_back((Ch >= 0x20 && Ch <= 0x7E) ? static_cast<char>(Ch) : '.');
			}

			MD7::Globals::GLogger.FmtWrite(ELogLevel::Debug, "[{}]   +0x{:03X}  0x{:016X}  {}  {:<11} {:<11} {}\n", Tag, Offset, Qword, IsReadable(Qword) ? "R" : "-", Low, High, Ascii);
		}

		if (ZeroRunStart != -1)
			MD7::Globals::GLogger.FmtWrite(ELogLevel::Debug, "[{}]   +0x{:03X}..+0x{:03X}  all zero\n", Tag, ZeroRunStart, DumpLimit - kPtrSize);

		// Follow readable pointers: the item array, chunk table or name block that the
		// candidate leads to is where a failed hypothesis usually goes wrong.
		int32 Followed = 0;
		for (int32 Offset = 0; Offset + kPtrSize <= DumpLimit && Followed < kDumpFollowLimit; Offset += kPtrSize)
		{
			const uintptr_t Target = PeekPtr(Header, static_cast<size_t>(Offset));
			if (!IsReadable(Target))
				continue;

			std::vector<uint8_t> Block;
			if (!ReadBlock(Target, Block, static_cast<size_t>(kDumpFollowSize)))
				continue;

			Followed++;
			MD7::Globals::GLogger.FmtWrite(ELogLevel::Debug, "[{}]   follow +0x{:03X} -> 0x{:X}\n", Tag, Offset, Target);

			for (int32 Inner = 0; Inner + kPtrSize <= kDumpFollowSize; Inner += kPtrSize)
			{
				const uintptr_t InnerQword = PeekPtr(Block, static_cast<size_t>(Inner));

				std::string Ascii;
				for (int32 i = 0; i < kPtrSize; i++)
				{
					const uint8 Ch = Block[static_cast<size_t>(Inner + i)];
					Ascii.push_back((Ch >= 0x20 && Ch <= 0x7E) ? static_cast<char>(Ch) : '.');
				}

				MD7::Globals::GLogger.FmtWrite(ELogLevel::Debug, "[{}]     +0x{:03X}  0x{:016X}  {}  {:<11} {:<11} {}\n", Tag, Inner, InnerQword, IsReadable(InnerQword) ? "R" : "-", PeekInt32(Block, static_cast<size_t>(Inner)), PeekInt32(Block, static_cast<size_t>(Inner + sizeof(int32))), Ascii);
			}
		}

		MD7::Globals::GLogger.FmtWrite(ELogLevel::Debug, "DumpCandidateMemory: [{}] End of dump\n", Tag);
	}

} // namespace LayoutDetection